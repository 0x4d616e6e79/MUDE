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

const test_case suite_real[] = {
  { "crowded", t_crowded, T_ROWS(ARRAY_LEN(fills)) },
  { "words", t_words, T_ROWS(ARRAY_LEN(after)) },
  { "without", t_without, T_ROWS(ARRAY_LEN(gone) * 2) },
  { "hostile", t_hostile, T_ROWS(ARRAY_LEN(hostile) * SEEDS) },
  { NULL, NULL, 0 }
};
