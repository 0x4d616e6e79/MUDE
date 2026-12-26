/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The game that comes with the server. Whatever a player types there must not end
 * in an error, whatever the player still has, and scripts that are made to do
 * damage must leave a server that works for everybody else.
 */
#include "game.h"

#include <stdlib.h>

#include "memory.h"
#include "platform_file.h"
#include "platform_time.h"
#include "script.h"
#include "script_int.h"

static const char OOPS[] = "Something went wrong";

/* The game itself, with the hostile scripts of tests/soak/siege when wanted. */
static struct { char from[200], to[600]; } copying;

static err copy_one(void *ctx, const char *name)
{
  char a[900], b[900];
  char *data;
  size_t n;
  err e;
  (void)ctx;
  (void)sprintf(a, "%s/%.200s", copying.from, name);
  (void)sprintf(b, "%s/%.200s", copying.to, name);
  e = file_read_all(a, 1000000, &data, &n);
  if (e != ERR_OK) return e;
  e = file_write_all(b, data, n);
  free(data);
  return e;
}

static void copy_lua(const char *from, const char *sub)
{
  char to[300];
  (void)sprintf(copying.from, "%.90s/%.90s", from, sub);
  (void)sprintf(to, "content/%.90s", sub);
  strcpy(copying.to, test_path(to));
  CHECK_OK(dir_make(copying.to));
  CHECK_OK(dir_each(copying.from, ".lua", copy_one, NULL));
}

static void real_game(game *g, int hostile)
{
  static const char *const subs[] = { ".", "commands", "lib", "maps", "objects" };
  size_t i;
  game_config(g);
  strcpy(g->cfg.base_dir, test_path("."));
  for (i = 0; i < ARRAY_LEN(subs); i++) copy_lua("content", subs[i]);
  if (hostile) { copy_lua("tests/soak/siege", "commands"); copy_lua("tests/soak/siege", "objects"); }
}

static int ends_with(const client *c, const char *z)
{
  size_t n = strlen(z);
  return c->in.len >= n && memcmp(c->in.data + c->in.len - n, z, n) == 0;
}

/* Types a line, and something at every question. Whoever left the game comes back. */
static void types(game *g, client *c, const char *line)
{
  static const char *const answers[] = { "1", "2", "3", "4", "5", "6", "yes", "no", "100", "", "all of it" };
  unsigned turn, asked = 0;
  client_read(c);
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  SEND(c, "\r\n");
  for (turn = 0; turn < 3000; turn++) {
    server_round(g->v, 1);
    client_read(c);
    if (ends_with(c, "> ") || client_saw(c, OOPS)) break;
    if (ends_with(c, ": ") || ends_with(c, "? ") || ends_with(c, "] ")) {
      const char *z = client_saw(c, "Sign out") ? "1" : answers[test_below(ARRAY_LEN(answers))];
      if (++asked > 100) break;
      buf_clear(&c->in);
      client_send(c, z, strlen(z));
      SEND(c, "\r\n");
      turn = 0;
    }
    if (c->eof) { fprintf(stderr, "  %s: cut off\n", line); CHECK(0); }
  }
  if (!ends_with(c, "> ") || client_saw(c, OOPS)) { fprintf(stderr, "  %s\n  %.*s\n", line, (int)c->in.len, c->in.data ? c->in.data : ""); CHECK(0); }
}

/* What may stand after a command. */
static const char *const after[] = {
  "", " ", "north", "n", "no", "southe", "x", "all", "all all", "sword", "man", "manny", "\"manny's sword\"", "goblin", "door", "on", "off", "me", "self", "1", "-1", "0", "2 swords", "99999999999999999999 swords", "1.5", "nan", "inf", "0x10",
  "{red}", "{{", "}", "{", "%s%n", "%", "[", "(", ".*", "^", "\\", "'", "\"", "\"\"", "nil", "true", "help", "@help", "get get get", "of the", "a", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "width", "width 0", "width 80", "width -5", "width 99999999999", "width x", "colors", "colors 256", "colors 7", "reader on", "reader maybe", "utf8 on", "utf8", "height 1e9", "north south", "up", "down", "here", "around", "at the old man", "hit_points", "mortal", "strength"
};

/* Every word for a command, and the short forms of it, with each of these. */
static void t_words(void)
{
  game g;
  client c;
  const file_set *files;
  size_t i, n;
  unsigned k;
  real_game(&g, 0);
  CHECK_OK(game_open(&g));
  join(&g, &c, "1", "anna");
  files = &server_admin(g.v)->scripts->files;
  for (i = 0; i < files->count; i++) {
    const script_file *f = files->v[i];
    if (f->kind != FILE_COMMAND) continue;
    for (k = 0; k <= f->cmd.alias_count; k++) {
      const str *word = k ? f->cmd.aliases[k - 1] : f->cmd.name;
      for (n = 1; n <= word->len; n++) {
        char line[300];
        (void)sprintf(line, "%.*s %.200s", (int)n, word->data, after[test_row()]);
        types(&g, &c, line);
      }
    }
  }
  client_close(&c);
  game_close(&g);
}

/* Every command, after something that a character has at the beginning is gone. */
static const char *const gone[] = { "hit_points", "mortal", "strength", "perception", "manny_sword", "" };

static void t_without(void)
{
  static const char *const lines[] = { "score", "inventory", "look", "look sword", "look me", "wield sword", "attack goblin", "attack man", "attack anna", "drop sword", "get sword", "get all", "drop all", "north", "south", "search", "map", "who", "say Hello.", "screen", "help", "prompt", "quit", "look" };
  const char *what = gone[test_row() % ARRAY_LEN(gone)];
  int fight = test_row() >= ARRAY_LEN(gone);
  char zap[400];
  size_t i;
  game g;
  client c;
  real_game(&g, 0);
  (void)sprintf(zap, "command {} function cmd_zap(pc) for r in pc:each() do if '%s' == '' or r.object == '%s' then r:delete() end end pc:tell('Gone.') end", what, what);
  write_file(&g, "commands/zap.lua", zap);
  write_file(&g, "commands/fight.lua", "command {} function cmd_fight(pc) pc.location:create('goblin') pc.location:create('poison') pc:create('poison') pc:act{ action = 'attack' }\n"
                                       "  pc:emit('death') for _, one in ipairs(pc.location:find{ tag = 'creature' }) do one.contents:emit('death') end pc:tell('Fought.') end");
  CHECK_OK(game_open(&g));
  join(&g, &c, "1", "anna");
  types(&g, &c, "zap");
  if (fight) types(&g, &c, "fight");
  for (i = 0; i < ARRAY_LEN(lines); i++) { types(&g, &c, lines[i]); if (fight) seconds(&g, 6); }
  client_close(&c);
  game_close(&g);
}

/* Three people start the hostile scripts again and again. Then somebody new comes. */
static const char *const hostile[] = { "bomb", "spin", "paint", "quiz", "shove", "mess", "later", "mix" };
#define SEEDS 12

static void t_hostile(void)
{
  const char *what = hostile[test_row() / SEEDS];
  game g;
  client c[3], calm;
  unsigned i, turn;
  real_game(&g, 1);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 50;
  g.cfg.v[CFG_SCRIPT_MEMORY_MB] = 16;
  g.cfg.v[CFG_WORLD_MEMORY_MB] = 8;
  g.cfg.v[CFG_WORLD_UNLOAD_SEC] = 2;
  g.cfg.v[CFG_DB_SAVE_MS] = 1000;
  CHECK_OK(game_open(&g));
  for (i = 0; i < 3; i++) { static const char *const names[] = { "anna", "bert", "carl" }; join(&g, &c[i], "1", names[i]); }
  for (turn = 0; turn < 60; turn++) {
    client *one = &c[test_below(3)];
    const char *line = strcmp(what, "mix") == 0 ? hostile[test_below(ARRAY_LEN(hostile) - 1)] : test_below(3) ? what : test_below(2) ? "" : "1";
    client_read(one);
    buf_clear(&one->in);
    if (one->eof) continue;                                  /* thrown out for all that */
    client_send(one, line, strlen(line));
    SEND(one, "\r\n");
    rounds(&g, 2);
    seconds(&g, (unsigned)test_below(3));
  }
  for (i = 0; i < 3; i++) client_close(&c[i]);
  rounds(&g, 3);
  seconds(&g, 70);
  sign_up(&g, &calm, "dora");
  expect(&g, &calm, "1", "Choose 1-3: ");
  expect(&g, &calm, "2", "your name? ");
  buf_clear(&calm.in);
  SEND(&calm, "dora\r\n");
  CHECK(wait_either(&g, &calm, "> ", "Choose 1-"));          /* the world may be full, but that is said */
  client_close(&calm);
  game_close(&g);
}

/* One player fills the world's memory as far as it goes, in different ways, and stays.
 * Everybody else goes on, comes in and signs up, and an admin can put an end to it. */
static const char *const fills[] = {
  "local r = pc.location:create('dagger') r.text = ('x'):rep(4000) .. n",
  "pc.location:create('goblin', nil, 5) pc:move_to(world.location(100 + n % 40, 40 + n // 40 % 40, 1 + n // 1600))",
  "local at = world.location(100 + n % 60, 40 + n // 60 % 60, 1 + n // 3600) at:set_terrain('water', { mark = n }) at:create('dagger', { mark = n })",
  "world.data['k' .. n % 30] = ('d'):rep(4000) .. n pc.location:create('dagger', { a = n, b = n, c = n, d = n, e = n, f = n })",
  "local r = pc.location:create('dagger', { mark = n }, 1000) for i = 1, 30 do r:split(1)['v' .. i] = i end",
  "pc.location:create('goblin', { mark = n, text = ('g'):rep(3000) .. n })",
  /* First many small things, which then only grow. */
  ("if n <= 2500 then world.location(100 + n % 50, 40 + n // 50 % 50, 1):create('dagger', { mark = n, text = '' }) return end "
  "local r = world.location(100 + n % 50, 40 + n // 50 % 50, 1):find_one{ object = 'dagger' } r.text = ('x'):rep(4000) .. n"),
  "local all = pc.location:find{ tag = 'item' } for i = 1, 20 do local r = pick(all) if r then r['t' .. i] = { ('t'):rep(1000) .. n, { { n } } } end end pc.location:create('dagger', { mark = n })"
};

/* The admin clears one chunk after the other. */
static void tidy(game *g, client *me)
{
  static const char *const things[] = { "dagger", "goblin" };
  int x, y, z, tries, waits = 0;
  size_t i;
  for (z = 0; z < 9; z++) for (y = 32; y <= 96; y += 32) for (x = 96; x <= 128; x += 32) for (i = 0; i < ARRAY_LEN(things); i++) {
    char line[80];
    (void)sprintf(line, "@object clear %s %d %d %d\r\n", things[i], x, y, z);
    for (tries = 0; tries < 300; tries++) {
      buf_clear(&me->in);
      client_send(me, line, strlen(line));
      if (!wait_either(g, me, "Type yes to do it: ", "There is no ")) {
        CHECK(client_saw(me, "That place cannot be loaded now: out of memory.") && ++waits < 50);
        seconds(g, 1);                                     /* what nobody needs is saved and unloaded */
        continue;
      }
      if (client_saw(me, "There is no ")) break;
      expect(g, me, "yes", " are deleted");
    }
    CHECK(tries < 300);
  }
}

static void t_crowded(void)
{
  static const char code[] = "command {} function cmd_fill(pc)\n  local wrong\n  for n = 1, 100000 do\n    local ok, why = pcall(function() %s end)\n    if not ok then wrong = why end\n"
                             "    if not ok and why:find('memory') then break end\n    if n %% 20 == 0 then wait(0) end\n  end\n  pc:tell('Full: ' .. tostring(wrong))\nend";
  char text[1500];
  game g;
  client me, anna, bert, calm;
  uint64_t limit;
  int i;
  real_game(&g, 0);
  g.cfg.v[CFG_WORLD_MEMORY_MB] = 6;
  g.cfg.v[CFG_OBJ_REFS_MAX] = 100000;
  g.cfg.v[CFG_OBJ_CHUNK_MAX] = 1000000;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 5000;
  g.cfg.v[CFG_SESSION_IDLE_SEC] = 100000000;
  (void)sprintf(text, code, fills[test_row()]);
  write_file(&g, "commands/fill.lua", text);
  CHECK_OK(game_open(&g));
  join(&g, &me, "1", "boss");
  hang_up(&g, &me);
  make_admin(&g, "boss");
  join(&g, &bert, "2", "bert");
  hang_up(&g, &bert);
  settle(&g);
  join(&g, &anna, "1", "anna");
  SEND(&anna, "fill\r\n");
  for (i = 0; i < 6000 && !client_saw(&anna, "Full: "); i++) { seconds(&g, 1); client_read(&anna); }
  if (!client_saw(&anna, "memory")) { fprintf(stderr, "  %.*s\n", (int)anna.in.len, anna.in.data); CHECK(0); }
  limit = mem_limit(MEM_WORLD);
  CHECK(mem_used(MEM_WORLD) > limit / 4 * 3 && mem_used(MEM_WORLD) < limit);
  /* Somebody new, somebody from before, and the staff. */
  sign_up(&g, &calm, "dora");
  expect(&g, &calm, "", "Choose 1-");
  sign_in(&g, &bert, "bert");
  expect(&g, &bert, "1", "> ");
  expect(&g, &bert, "say All is well.", "All is well.");
  expect(&g, &bert, "score", "Bert");
  expect(&g, &bert, "north", "> ");
  sign_in(&g, &me, "boss");
  expect(&g, &me, "1", "> ");
  expect(&g, &me, "@status", "Connected");
  expect(&g, &me, "@script reload all", "The new version is running");
  expect(&g, &me, "@account lock anna 1h", "Type yes");
  expect(&g, &me, "yes", "Done.");
  expect(&g, &me, "@goto 100 40 0", "> ");
  tidy(&g, &me);
  for (i = 0; i < 30 && mem_used(MEM_WORLD) >= limit / 2; i++) { settle(&g); seconds(&g, 12); }      /* less than three quarters full, idle parts stay for five minutes */
  if (mem_used(MEM_WORLD) >= limit / 2) { fprintf(stderr, "  %lu of %lu are still used\n", UL(mem_used(MEM_WORLD)), UL(limit)); CHECK(0); }
  client_close(&anna);
  client_close(&bert);
  client_close(&calm);
  client_close(&me);
  game_close(&g);
}

/* What there is to do in the game, and what somebody tries who wants more than that.
 * Lines after "!" must not be seen, "+" waits some seconds. Two play: "2:" is the second. */
static const char *const story[] = {
  "say hello", "The innkeeper says, \"Good day!", "say Where is the KEY?", "The goblins took it", "say {red}goblin{/} %s", "They come through the wall",
  "buy", "loaf of bread", "3", "You buy a leather bag for 6 coins.", "buy", "What would you like?", "2", "You do not have enough coins for that.",
  "buy", "What would you like?", "", "> ", "buy", "What would you like?", "99", "Choose 1-4", "1", "You buy a loaf of bread for 2 coins.",
  "sell sword", "Nobody wants to buy Manny's sword.", "sell coin", "Nobody wants to buy a silver coin.", "sell", "You have nothing like that.",
  "put bread in bag", "You put a loaf of bread into the leather bag.", "sell bag", "There is still something in it.", "eat bread", "You have nothing like that.",
  "put bag in bag", "You have nothing like that.", "get all from bag", "You take a loaf of bread.", "get all from bag", "There is nothing to take.",
  "put 99999999999999999999 coins in bag", "You have nothing like that.", "put -1 coins in bag", "You have nothing like that.", "put 0 coins in bag", "You have nothing like that.",
  "put all coins in the bag", "You put 4 silver coins into the leather bag.", "look in the bag", "Inside: 4 silver coins.", "get 9 coins from the bag", "You take 4 silver coins.",
  "sell bag", "You sell a leather bag for 3 coins.", "sell bag", "You have nothing like that.", "inventory", "7",
  "eat coin", "You cannot eat a silver coin.", "drink bread", "You cannot drink a loaf of bread.", "use sword", "You cannot use Manny's sword.", "eat", "You have nothing like that.",
  "give 2 coins to bert", "You give 2 silver coins to Bert.", "2:inventory", "14", "give coin to anna", "There is nobody like that here.", "give all coins to nobody", "There is nobody like that here.",
  "give 0 coins to bert", "You have nothing like that.", "give coin", "Give what to whom?", "2:give sword to anna", "You give Manny's sword to Anna.", "inventory", "2 | Manny's sword",
  "give sword to bert", "You give Manny's sword to Bert.",
  "tell bert {blink}Hi{/} there", "You tell Bert, \"{blink}Hi{/} there\"", "tell anna hello", "Nobody like that is playing now.", "tell", "Tell whom what?", "tell bert", "Tell whom what?",
  "emote waves {{red}.", "Anna waves {{red}.", "emote", "Do what?", "open bag", "Open what?", "open north", "There is no door that way.", "open chest", "Open what?", "close innkeeper", "Close what?",
  "northeast", "You see an innkeeper here.", "get innkeeper", "nothing like that to take", "attack innkeeper", "You see no such creature here.", "put coin in innkeeper", "Nothing fits into an innkeeper.",
  "give bread to innkeeper", "The innkeeper does not want that.", "down", "You cannot go that way.",
  "w", "The Rusty Anchor", "w", "a flight of stairs", "get stairs", "nothing like that to take", "wield sword", "You wield", "@goto 91 33 -1", "It is cold down here",
  "open chest", "It is locked.", "look in chest", "The sea chest is closed.", "put coin in chest", "The sea chest is closed.", "get all from chest", "The sea chest is closed.", "get chest", "nothing like that to take",
  "@goto 105 41 0", "> ", "get key", "You take an iron key.", "get key", "nothing like that to take", "+", "", "get key", "You take an iron key.", "drop key", "You drop an iron key.",
  "@goto 91 33 -1", "It is cold down here", "open chest", "Inside: 15 silver coins and a healing potion.", "open chest", "It is open.", "get coin from chest", "You take a silver coin.",
  "get all from chest", "You take 14 silver coins.", "look in chest", "Inside: nothing.", "put 3 coins in chest", "You put 3 silver coins into the sea chest.", "close chest", "You close the sea chest.",
  "get coin from chest", "The sea chest is closed.", "open chest", "Inside: 3 silver coins.", "@goto 100 40 0", "> ", "+", "", "+", "", "@goto 91 33 -1", "It is cold down here", "look in chest", "The sea chest is closed.", "open chest", "Inside: 3 silver coins.",
  "get all from chest", "You take 3 silver coins.", "@goto 100 40 0", "> ", "+", "", "+", "", "@goto 91 33 -1", "It is cold down here", "open chest", "Inside: 15 silver coins and a healing potion.",
  "drink potion", "Warmth runs through you.", "drink potion", "You have nothing like that.",
  "drop all", "You drop a loaf of bread.", "drop all", "You carry nothing.", "drop", "Drop what?", "get all", "You take an iron key.", "@goto 101 39 0", "> ",
  "buy potion", "You buy a healing potion for 10 coins.", "buy a sword", "Nobody sells that here.", "buy %", "Nobody sells that here.", "buy {{", "Nobody sells that here.", "buy READ", "Nobody sells that here.", "buy BAG", "You buy a leather bag for 6 coins.",
  "look anna", "This is Anna.", "look bert", "You see nothing like that.", "2:wield manny", "You wield Manny's sword.", "@goto 100 40 0", "> ", "look bert", "This is Bert, with Manny's sword in hand.", NULL
};

static void t_story(void)
{
  game g;
  client c[2];
  size_t i;
  real_game(&g, 0);
  CHECK_OK(game_open(&g));
  join(&g, &c[0], "1", "anna");
  CHECK(client_saw(&c[0], "Type help to see what you can do."));
  hang_up(&g, &c[0]);
  make_admin(&g, "anna");
  sign_in(&g, &c[0], "anna");
  expect(&g, &c[0], "1", "> ");
  join(&g, &c[1], "2", "bert");
  for (i = 0; story[i]; i += 2) {
    const char *line = story[i];
    int who = strncmp(line, "2:", 2) == 0;
    if (line[0] == '+') { seconds(&g, 310); expect(&g, &c[0], "", "> "); continue; }
    expect(&g, &c[who], line + (who ? 2 : 0), story[i + 1]);
    seconds(&g, 1);
    client_read(&c[who]);
    if (client_saw(&c[who], OOPS)) { fprintf(stderr, "  %s\n  %.*s\n", line, (int)c[who].in.len, c[who].in.data); CHECK(0); }
  }
  expect(&g, &c[0], "@script errors", "There were no errors.");
  client_close(&c[0]);
  client_close(&c[1]);
  game_close(&g);
}

/* Two people pass the same coins and bags to and fro, in every way and amount they
 * can think of. No coin may be lost or be there twice. */
static uint64_t coins_of(game *g)
{
  uint64_t n = 0;
  idnode *at = NULL;
  while ((at = idmap_next(&server_world(g->v)->refs, at)) != NULL) {
    const ref *r = (const ref *)(const void *)at;
    if (str_is(r->obj->name, "coin", 4)) n += r->count;
  }
  return n;
}

static void t_trade(void)
{
  static const char *const deeds[] = {
    "give %s coins to bert", "give %s coins to anna", "give %s coin to innkeeper", "put %s coins in bag", "put %s coins into the bag", "get %s coins from bag", "drop %s coins", "get %s coins", "get %s from bag", "drop %s", "get %s",
    "give bag to bert", "give bag to anna", "drop bag", "get bag", "put bag in bag", "put bags in bags", "give all bags to anna", "get all", "get all from bag", "drop all", "eat coin", "open bag", "close bag", "look in bag",
    "put %s coins in coin", "put %s coins in stairs", "quit", "ne", "sw", "w", "e", "attack anna", "wield coin", "sell coins", "get %s bags", "put %s bags in bag" };
  static const char *const amounts[] = { "1", "2", "3", "5", "all", "all", "0", "-1", "99", "1.5", "0x2", "1e1", "1e400", "nan", "9223372036854775807", "9223372036854775808", "", "all all", "2 2", "all the", "silver" };
  game g;
  client c[2];
  uint64_t all;
  unsigned i;
  real_game(&g, 0);
  g.cfg.v[CFG_WORLD_UNLOAD_SEC] = 100000;
  g.cfg.v[CFG_RATE_CMD_PER_SEC] = 1000;
  g.cfg.v[CFG_RATE_CMD_BURST] = 1000;
  CHECK_OK(game_open(&g));
  join(&g, &c[0], "1", "anna");
  join(&g, &c[1], "2", "bert");
  types(&g, &c[0], "buy bag");
  types(&g, &c[1], "buy bag");
  all = coins_of(&g);
  CHECK(all >= 12);
  for (i = 0; i < 500; i++) {
    client *k = &c[test_below(2)];
    char line[120], why[200];
    (void)sprintf(line, deeds[test_below(ARRAY_LEN(deeds))], amounts[test_below(ARRAY_LEN(amounts))]);
    if (strcmp(line, "quit") == 0) { expect(&g, k, "quit", "Choose 1-"); expect(&g, k, "1", "> "); }
    else types(&g, k, line);
    if (coins_of(&g) != all) { fprintf(stderr, "  %s: %lu coins, and before %lu\n", line, UL(coins_of(&g)), UL(all)); CHECK(0); }
    if (i % 50 == 0 && !world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  %s: %s\n", line, why); CHECK(0); }
  }
  client_close(&c[0]);
  client_close(&c[1]);
  game_close(&g);
}

/* A door that nobody has found looks like the wall around it, on any terminal and
 * to those who have the map read to them. */
static void t_secret(void)
{
  static const char *const keys[] = { "name", "glyph", "color", "blocks_move", "blocks_actions" };
  game g;
  size_t i;
  const object *wall, *door;
  real_game(&g, 0);
  CHECK_OK(game_open(&g));
  wall = object_find(server_world(g.v), "brick_wall", 10);
  door = object_find(server_world(g.v), "secret_door", 11);
  CHECK(wall && door && wall->def.tags == door->def.tags);
  for (i = 0; i < ARRAY_LEN(keys); i++) {
    const value *a = vtable_get(wall->def.base, keys[i], strlen(keys[i])), *b = vtable_get(door->def.base, keys[i], strlen(keys[i]));
    if (!a || !b || !val_equal(a, b)) { fprintf(stderr, "  %s\n", keys[i]); CHECK(0); }
  }
  game_close(&g);
}

/* BUILDING.md: the files that it shows, and what is typed there and answered. */
static void t_guide(void)
{
  game g;
  client c;
  char *text, *p, *line, *next, typed[200] = "";
  size_t len;
  int files = 0, lines = 0, answers = 0, in = 0;      /* 1 in a file, 2 in what is played */
  buffer file;
  char path[120] = "";
  real_game(&g, 0);
  buf_init(&file, MEM_GENERAL, 0);
  CHECK_OK(file_read_all("BUILDING.md", 1u << 20, &text, &len));
  p = realloc(text, len + 1);
  CHECK(p != NULL);
  text = p;
  text[len] = 0;
  CHECK_OK(game_open(&g));
  join(&g, &c, "1", "boss");
  hang_up(&g, &c);
  make_admin(&g, "boss");
  sign_in(&g, &c, "boss");
  expect(&g, &c, "1", "> ");
  for (line = text; *line; line = next) {
    next = strchr(line, '\n');
    CHECK(next != NULL);
    *next++ = 0;
    if (strncmp(line, "```", 3) == 0) {
      if (in == 1) {
        buf_add(&file, "", 1);
        CHECK_OK(buf_err(&file));
        CHECK(path[0] != 0);
        write_file(&g, path, file.data);
        files++;
      }
      in = in ? 0 : strcmp(line, "```lua") == 0 ? 1 : strcmp(line, "```text") == 0 ? 2 : 3;
      buf_clear(&file);
      path[0] = typed[0] = 0;
    } else if (in == 1) {
      static const char mark[] = "-- content/";
      if (!path[0]) { CHECK(strncmp(line, mark, sizeof mark - 1) == 0 && strlen(line) < sizeof path); strcpy(path, line + sizeof mark - 1); }
      buf_add(&file, line, strlen(line));
      buf_add(&file, "\n", 1);
    } else if (in == 2 && line[0] == '>') {
      CHECK(strlen(line) < sizeof typed);
      strcpy(typed, line + 2);
      client_read(&c);
      buf_clear(&c.in);
      client_send(&c, typed, strlen(typed));
      SEND(&c, "\r\n");
      CHECK(wait_either(&g, &c, "> ", ": "));
      CHECK(!client_saw(&c, OOPS));
      seconds(&g, 1);                                        /* or it is too much at once */
      lines++;
    } else if (in == 2 && typed[0]) {
      int turn;
      for (turn = 0; turn < 10 && !client_saw(&c, line); turn++) { seconds(&g, 1); client_read(&c); }
      if (!client_saw(&c, line)) { fprintf(stderr, "  after %s, no: %s\n  %.*s\n", typed, line, (int)c.in.len, c.in.data); CHECK(0); }
      answers++;
    }
  }
  CHECK_U(in, 0);
  CHECK(files >= 16 && lines >= 28 && answers >= 23);
  expect(&g, &c, "@script reload all", "The new version is running");
  expect(&g, &c, "almanac", "Around you");
  expect(&g, &c, "@script errors", "There were no errors.");
  buf_free(&file);
  free(text);
  client_close(&c);
  game_close(&g);
}

/* What people in the same place see of each other, and nobody else. */
static void t_company(void)
{
  static const char *const deeds[][3] = {                  /* what one types, what the other one sees, and what must not be seen */
    { "drop 2 coins", "Anna drops 2 silver coins.", "You drop" }, { "get coin", "Anna takes a silver coin.", "You take" }, { "get coins", "Anna takes a silver coin.", "You take" },
    { "drop SILVER COINS", "Anna drops 12 silver coins.", "You drop" }, { "take 99 coins", "Anna takes 12 silver coins.", "99" }, { "drop 1 coins", "Anna drops a silver coin.", "12" }, { "get all coins", "Anna takes a silver coin.", "12" },
    { "drop sword", "Anna drops Manny's sword.", "swords" }, { "get swords", "Anna takes Manny's sword.", "swords" }, { "drop s", "Anna drops", "12" }, { "get s", "Anna takes", "12" }, { "drop 0 coins", "", "Anna drops" }, { "drop nothing", "", "Anna drops" }, { "get dragon", "", "Anna takes" },
    { ":smiles.", "Anna smiles.", "You" }, { ": smiles.", "Anna smiles.", "  " }, { ":'s cat purrs.", "Anna's cat purrs.", "'s cat purrs. " }, { "me , a rat", "Anna, a rat", "You" }, { ":{red}{", "Anna {red}{", "You" },
    { "'Hello.", "Anna says, \"Hello.\"", "You say" }, { "''", "Anna says, \"'\"", "You say" }, { "\"Hello.\"", "Anna says, \"Hello.\"\"", "You say" }, { "'", "", "Anna" }, { ":", "", "Anna" }, { "\"", "", "Anna" },
    { "drop -1 coins", "", "Anna drops" }, { "drop {red}", "", "Anna" }, { "south", "", "Anna goes north" }, { "look", "", "Anna" }, { "inventory", "", "Anna" }
  };
  static const char *const helps[][2] = {
    { "help take", "Or type: " }, { "help kill", "attack" }, { "help n", "north" }, { "help ATTACK", "attack" }, { "help shut", "close" }, { "help commands", "help" }, { "help dragon", "There is no such command" },
    { "help %s%n", "There is no such command" }, { "help {red}", "There is no such command" }, { "help [", "There is no such command" }, { "help get drop", "There is no such command" }
  };
  static const char *const ways[] = { "north", "northeast", "east", "southeast", "south", "southwest", "west", "northwest" };
  game g;
  client a, b;
  size_t i;
  int moved = 0;
  real_game(&g, 0);
  CHECK_OK(game_open(&g));
  join(&g, &a, "1", "anna");
  join(&g, &b, "2", "bert");
  for (i = 0; i < ARRAY_LEN(helps); i++) { expect(&g, &a, helps[i][0], helps[i][1]); CHECK(!client_saw(&a, OOPS)); seconds(&g, 1); }
  for (i = 0; i < ARRAY_LEN(deeds); i++) {
    if (strcmp(deeds[i][0], "south") == 0) continue;
    client_read(&b);
    buf_clear(&b.in);
    types(&g, &a, deeds[i][0]);
    seconds(&g, 1);
    client_read(&b);
    if (!client_saw(&b, deeds[i][1]) || client_saw(&b, deeds[i][2])) { fprintf(stderr, "  %s: %.*s\n", deeds[i][0], (int)b.in.len, b.in.data); CHECK(0); }
  }
  /* There and back, whatever is in the way. */
  for (i = 0; i < ARRAY_LEN(ways); i++) {
    location from = player(&g, "anna")->at, to;
    char want[80];
    client_read(&b);
    buf_clear(&b.in);
    types(&g, &a, ways[i]);
    seconds(&g, 1);
    client_read(&b);
    to = player(&g, "anna")->at;
    (void)sprintf(want, "Anna goes %s.", ways[i]);
    if (from.x == to.x && from.y == to.y && from.z == to.z) { CHECK(!client_saw(&b, "Anna goes") && !client_saw(&b, "arrives")); continue; }
    CHECK(client_saw(&b, want) && !client_saw(&b, "Anna arrives."));
    buf_clear(&b.in);
    types(&g, &a, "drop 1 coin");
    seconds(&g, 1);
    client_read(&b);
    CHECK(!client_saw(&b, "Anna"));                        /* that is another place */
    types(&g, &a, "get coin");
    types(&g, &a, ways[(i + 4) % 8]);
    seconds(&g, 1);
    client_read(&b);
    CHECK(client_saw(&b, "Anna arrives."));
    moved++;
  }
  CHECK(moved > 0);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* A muted player tries to be heard in every way that the game has. */
static void t_silenced(void)
{
  static const char *const tries[] = {
    "say mumble", "'mumble", "SAY mumble", "sa mumble", "  say   mumble", "tell bert mumble", "tell Bert mumble", "whisper bert mumble", "TELL BERT mumble", "emote mumble", "me mumble", ":mumble", ": mumble", "emote {red}mumble",
    "say {bold}mumble", "say \303\244 mumble", "mumble", "mumble bert", "drop mumble", "give mumble to bert", "give coin to mumble", "get mumble", "put mumble in mumble", "attack mumble", "look mumble", "north mumble", "help mumble",
    "screen mumble", "wield mumble", "use mumble", "open mumble", "buy mumble", "sell mumble", "search mumble", "who mumble", "score mumble", "@account mute bert 1h mumble", "@say mumble", "say say mumble", "say\tmumble"
  };
  game g;
  client a, b, c;
  size_t i;
  real_game(&g, 0);
  CHECK_OK(game_open(&g));
  boss(&g, &c, "gunda");
  join(&g, &a, "1", "anna");
  join(&g, &b, "2", "bert");
  types(&g, &a, "say mumble");
  seconds(&g, 1);
  client_read(&b);
  CHECK(client_saw(&b, "mumble"));                         /* so the rest means something */
  expect(&g, &c, "@account mute anna 2h Too loud", "Done.");
  CHECK(wait_for(&g, &a, "Too loud"));
  buf_clear(&b.in);
  for (i = 0; i < ARRAY_LEN(tries); i++) {
    types(&g, &a, tries[i]);
    seconds(&g, 1);
    client_read(&b);
    if (client_saw(&b, "umble")) { fprintf(stderr, "  %s: %.*s\n", tries[i], (int)b.in.len, b.in.data); CHECK(0); }
    CHECK(!client_saw(&a, OOPS));
  }
  types(&g, &a, "say mumble");
  CHECK(client_saw(&a, "You cannot speak."));
  /* Coming back does not help, not even with another character of the account. */
  hang_up(&g, &a);
  sign_in(&g, &a, "anna");
  expect(&g, &a, "1", "20/20 > ");
  buf_clear(&b.in);
  types(&g, &a, "tell bert mumble");
  types(&g, &a, ":mumble");
  client_read(&b);
  if (!client_saw(&a, "You cannot") || client_saw(&b, "umble")) { fprintf(stderr, "  anna: %.*s\n  bert: %.*s\n", (int)a.in.len, a.in.data, (int)b.in.len, b.in.data); CHECK(0); }
  /* It ends by itself, and with a word from an admin. */
  if (test_row() == 0) player(&g, "anna")->muted_until = time_wall_sec();
  else expect(&g, &c, "@account unmute anna", "Done.");
  types(&g, &a, "tell bert mumble");
  seconds(&g, 1);
  client_read(&b);
  CHECK(client_saw(&b, "mumble"));
  expect(&g, &c, "@account mute anna forever", "Done.");
  buf_clear(&b.in);
  types(&g, &a, "say mumble");
  client_read(&b);
  CHECK(!client_saw(&b, "umble") && player(&g, "anna")->muted_until < 0);
  client_close(&a);
  client_close(&b);
  client_close(&c);
  game_close(&g);
}

const test_case suite_real[] = {
  { "company", t_company, T_PLAIN },
  { "story", t_story, T_PLAIN },
  { "trade", t_trade, T_ROWS(12) },
  { "secret", t_secret, T_PLAIN },
  { "silenced", t_silenced, T_ROWS(2) },
  { "guide", t_guide, T_PLAIN },
  { "crowded", t_crowded, T_ROWS(ARRAY_LEN(fills)) },
  { "words", t_words, T_ROWS(ARRAY_LEN(after)) },
  { "without", t_without, T_ROWS(ARRAY_LEN(gone) * 2) },
  { "hostile", t_hostile, T_ROWS(ARRAY_LEN(hostile) * SEEDS) },
  { NULL, NULL, 0 }
};
