/* SPDX-License-Identifier: GPL-2.0-only */
/* The whole server with the real content, played over real connections. */
#include "game.h"

#include <stdlib.h>

#include "platform_file.h"
#include "platform_time.h"

/* What README.md shows works just like that. */
static void t_readme(void)
{
  static const char mark[] = "```lua\n-- content/";
  game g;
  client a, b;
  char *text, *p, path[80];
  size_t len;
  int blocks = 0;
  bag_content(&g);
  write_file(&g, "objects/rat.lua", "object { id = 'rat', name = 'rat', tags = { 'creature' }, carries = {} }");
  CHECK_OK(file_read_all("README.md", 1u << 20, &text, &len));
  p = realloc(text, len + 1);
  CHECK(p != NULL);
  text = p;
  text[len] = 0;
  while ((p = strstr(p, mark)) != NULL) {
    char *line = strchr(p + sizeof mark - 1, '\n'), *end = strstr(p, "\n```\n");
    CHECK(line && end && line < end && (size_t)(line - p) < sizeof path);
    *line = *end = 0;
    strcpy(path, p + sizeof mark - 1);
    write_file(&g, path, line + 1);
    p = end + 1;
    blocks++;
  }
  free(text);
  CHECK_U(blocks, 2);
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "boss");
  visitor_of(newest(&g))->acc->level = LEVEL_ADMIN;
  enter_new(&g, &a, "boss");
  sign_up(&g, &b, "anna");
  enter_new(&g, &b, "anna");
  expect(&g, &a, "hug rat", "There is nobody like that here.");
  expect(&g, &a, "@spawn rat", "Done.");
  expect(&g, &a, "@spawn lantern", "Done.");
  buf_clear(&b.in);
  expect(&g, &a, "hug rat", "You hug the rat.");
  CHECK(!client_saw(&a, "Boss hugs") && wait_for(&g, &b, "Boss hugs the rat."));
  expect(&g, &a, "hug ANNA", "You hug Anna.");
  CHECK(wait_for(&g, &b, "Boss hugs Anna."));
  expect(&g, &a, "hug boss", "There is nobody like that here.");
  expect(&g, &a, "hug", "There is nobody like that here.");
  expect(&g, &a, "hug {red}", "There is nobody like that here.");
  buf_clear(&b.in);
  seconds(&g, 61);
  CHECK(wait_for(&g, &b, "The lantern flickers."));
  buf_clear(&b.in);
  seconds(&g, 61);
  CHECK(wait_for(&g, &b, "The lantern flickers."));
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* The story of DESIGN.md section 19, step 6. */
static void t_harbor(void)
{
  game g;
  client c;
  pc *p;
  int i;
  game_config(&g);
  CHECK_OK(game_open(&g));
  join(&g, &c, "3", "zARA");
  CHECK(client_saw(&c, "Smoke, spilled beer") && client_saw(&c, "The Rusty Anchor"));
  CHECK((p = player(&g, "Zara")) != NULL);
  expect(&g, &c, "e", "@ #");
  expect(&g, &c, "e", "You cannot go that way.");
  expect(&g, &c, "search", "Part of the wall swings inward.");
  expect(&g, &c, "wield manny", "You wield Manny's sword.");
  for (i = 0; i < 3; i++) expect(&g, &c, "go east", "> ");
  CHECK(p->at.x == 104 && p->at.y == 40);
  expect(&g, &c, "l", "goblin");
  for (i = 0; i < 40; i++) {                              /* a hit takes 1 to 6 of 8 */
    expect(&g, &c, "attack goblin", "You hit the goblin for ");
    expect(&g, &c, "l", "20 > ");
    if (client_saw(&c, "rusty dagger")) break;
    CHECK(p->at.x == 104);                                /* she has not died */
  }
  CHECK(i < 40);
  expect(&g, &c, "get dagger", "You take a rusty dagger.");
  expect(&g, &c, "i", "rusty dagger");
  /* The den fills up again. */
  seconds(&g, 61);
  expect(&g, &c, "score", "Health");
  if (p->at.x == 104) expect(&g, &c, "l", "goblin");
  client_close(&c);
  game_close(&g);
}

typedef struct giving { world *w; pc *p; const char *what; unsigned times; int64_t hp; } giving;

static err give(void *ctx)
{
  giving *v = ctx;
  object *o = object_find(v->w, v->what, strlen(v->what));
  ref *r;
  err e;
  str *key = str_new("value", 5);
  value n;
  n.kind = VAL_INT;
  n.as.i = v->hp;
  for (r = v->p->body->first; r && !str_is(r->obj->name, "hit_points", 10); r = r->next) {}
  CHECK(key && r);
  e = ref_set(v->w, &r, key, &n);
  str_unref(key);
  while (v->times-- && e == ERR_OK) e = ref_create(v->w, v->p->body, o, NULL, 1, &r);
  return e;
}

static void t_poison(void)
{
  game g;
  client c;
  giving v;
  game_config(&g);
  CHECK_OK(game_open(&g));
  join(&g, &c, "1", "zara");
  expect(&g, &c, "s", "> ");
  expect(&g, &c, "s", "You push the door open.");
  v.w = server_world(g.v);
  v.p = player(&g, "Zara");
  v.what = "poison";
  v.times = 1;
  v.hp = 3;
  CHECK_OK(world_command(v.w, 0, 0, give, &v));
  expect(&g, &c, "score", "You suffer from poison.");
  expect(&g, &c, "s", "The Docks");
  CHECK(v.p->at.y != 40);
  buf_clear(&c.in);
  seconds(&g, 11);
  CHECK(!client_saw(&c, "You have died."));
  expect(&g, &c, "score", "1/20");
  seconds(&g, 5);
  CHECK(wait_for(&g, &c, "You have died."));
  CHECK(v.p->at.x == 100 && v.p->at.y == 40);
  seconds(&g, 2);
  expect(&g, &c, "score", "1/20");
  CHECK(!client_saw(&c, "suffer"));                       /* death is the end of that, too */
  seconds(&g, 25);
  expect(&g, &c, "score", "4/20");                        /* and wounds heal */
  client_close(&c);
  game_close(&g);
}

static void t_two_players(void)
{
  game g;
  client a, b;
  game_config(&g);
  CHECK_OK(game_open(&g));
  join(&g, &a, "1", "alice");
  sign_up(&g, &b, "bobby");
  expect(&g, &b, "1", "Choose 1-3: ");
  expect(&g, &b, "9", "Choose 1-3: ");
  expect(&g, &b, "2", "What is your name? ");
  expect(&g, &b, "ALICE", "That name is taken.");
  expect(&g, &b, "x", "A name has 3 to 16 letters");
  expect(&g, &b, "@shutdown", "A name has 3 to 16 letters");
  expect(&g, &b, "bob", "You see Alice here.");
  buf_clear(&a.in);
  expect(&g, &b, "say {red}\\{bold} 100%n", "You say, \"{red}\\{bold} 100%n\"");
  CHECK(wait_for(&g, &a, "says, \"{red}\\{bold} 100%n\""));
  expect(&g, &a, "@ban bob", "Unknown command.");
  expect(&g, &a, "xyzzy", "Unknown command.");
  expect(&g, &a, "s", "> ");
  expect(&g, &a, "s", "You push the door open.");
  expect(&g, &a, "who", "Bob");
  expect(&g, &a, "screen", "Choose 1-7: ");
  expect(&g, &a, "5", "Do you use a screen reader?");
  CHECK(!client_saw(&a, "20/20"));                        /* no prompt of the game in between */
  expect(&g, &a, "y", "> ");
  expect(&g, &a, "l", "Ways: ");
  expect(&g, &a, "quit", "1  Play Alice");
  CHECK(!player(&g, "Alice") && player(&g, "Bob"));
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* Those of characters. Locations have one only while something lies there, and rats walk. */
static size_t bodies_of(game *g)
{
  size_t n = 0;
  idnode *at = NULL;
  while ((at = idmap_next(&server_world(g->v)->containers, at)) != NULL) if (((const container *)(const void *)at)->kind == CONT_CHARACTER) n++;
  return n;
}

/* Every way to leave gives everything back. */
static void t_leaving(void)
{
  game g;
  client c[5];
  size_t refs, bodies;
  int i;
  game_config(&g);
  CHECK_OK(game_open(&g));
  seconds(&g, 2);
  refs = server_world(g.v)->refs.count;
  bodies = bodies_of(&g);
  for (i = 0; i < 3; i++) {
    char name[] = "adama";
    name[4] = (char)('a' + i);
    join(&g, &c[i], "2", name);
  }
  CHECK_U(server_world(g.v)->all_pcs.next != &server_world(g.v)->all_pcs, 1);
  sign_up(&g, &c[3], "third");                             /* gone while choosing */
  expect(&g, &c[3], "1", "Choose 1-3: ");
  hang_up(&g, &c[3]);
  sign_up(&g, &c[4], "fourth");                            /* gone while naming, with input waiting */
  expect(&g, &c[4], "1", "Choose 1-3: ");
  SEND(&c[4], "1\r\nnobody\r\nlook\r\nlook\r\n");
  hang_up(&g, &c[4]);
  SEND(&c[0], "quit\r\nlook\r\nlook\r\n");
  hang_up(&g, &c[1]);                                      /* the line breaks */
  expect(&g, &c[2], "screen", "Choose 1-7: ");             /* in the middle of a question */
  for (i = 0; i < 1500 && player(&g, "Adama"); i++) server_round(g.v, 2);
  CHECK(!player(&g, "Adama") && player(&g, "Adamb") && player(&g, "Adamc"));
  hang_up(&g, &c[2]);
  hang_up(&g, &c[0]);
  seconds(&g, 58);
  CHECK(player(&g, "Adamb") != NULL);                      /* it stays for a minute */
  seconds(&g, 5);
  seconds(&g, 6);
  rounds(&g, 100);                                         /* until all of it is stored */
  CHECK(!player(&g, "Adamb") && !player(&g, "Adamc") && !player(&g, "Nobody"));
  seconds(&g, 1);
  CHECK_U(server_world(g.v)->refs.count, refs);
  CHECK_U(bodies_of(&g), bodies);
  CHECK_U(server_net(g.v)->count, 0);
  /* Doing nothing for half an hour ends a session. */
  join(&g, &c[0], "1", "sleepy");
  buf_clear(&c[0].in);
  seconds(&g, (unsigned)g.cfg.v[CFG_SESSION_IDLE_SEC] + 3);
  CHECK(!player(&g, "Sleepy"));
  CHECK(wait_for(&g, &c[0], "You have been idle for too long."));
  client_close(&c[0]);
  game_close(&g);
}

/* What a sensible person would type next, or NULL. */
static const char *sensible(const client *k)
{
  static const char *const names[] = { "ann", "bob", "zoe", "eve", "new", "new" };
  static const char *const digits[] = { "1", "1", "1", "2", "3", "4", "5", "6" };
  static const struct { const char *seen; int what; } prompts[] = {
    { "new: ", 0 }, { "names later): ", 1 }, { "assword: ", 2 }, { "again: ", 2 }, { "assword now: ", 2 }, { "your name? ", 1 }, { "keep them all: ", 1 }, { "go on: ", 3 }
  };
  size_t i;
  for (i = 0; i < ARRAY_LEN(prompts); i++) {
    size_t n = strlen(prompts[i].seen);
    if (k->in.len < n || memcmp(k->in.data + k->in.len - n, prompts[i].seen, n) != 0) continue;
    switch (prompts[i].what) {
      case 0: return names[test_below(6)];
      case 1: return names[test_below(4)];
      case 2: return PASS;
      default: return "yes";
    }
  }
  return client_saw(k, "Choose 1-") ? digits[test_below(ARRAY_LEN(digits))] : NULL;
}

/* Players who type anything at all, leave at any time and come back. */
static void t_mob(void)
{
  static const char *const lines[] = {
    "n", "s", "e", "w", "ne", "sw", "u", "d", "look", "l goblin", "l {", "search", "attack goblin", "kill goblin", "get all", "get", "drop sword",
    "drop dagger", "drop", "i", "wield sword", "wield", "close s", "close", "say hi", "say {clear}{bold", "say", "score", "who", "help", "help get",
    "map", "map off", "map on", "map 99999999999999999999", "screen", "buy", "buy", "sell bag", "sell dagger", "give coin to bob", "give all coins to zoe", "give bag to bag", "put bag in bag", "put coin in bag", "get all from bag", "eat bread", "drink potion", "use", "say key", "tell ann {", "emote %n", "1", "2", "3", "4", "5", "6", "y", "n", "quit", "", "   ", "@", "@save", "go", "go go go",
    "\001\002\377", "\377\373\037", "\377\372\030\000x", "%s%s%n", "....................................................................", "2",
    "new", "not the password", PASS, "delete", "yes", "zoe", "eve", "ann"
  };
  enum { MOB = 12 };
  game g;
  client c[MOB];
  unsigned step, i, visits = 0, playing[MOB];
  memset(c, 0, sizeof c);
  memset(playing, 0, sizeof playing);
  for (i = 0; i < MOB; i++) c[i].fd = -1;
  game_config(&g);
  g.cfg.v[CFG_INPUT_DROPPED_PER_MIN] = 100000;
  CHECK_OK(game_open(&g));
  /* On a busy computer passwords are checked slowly, and it takes more steps. */
  for (step = 0; step < 6000 || (visits <= 50 && step < 60000); step++) {
    unsigned who = (unsigned)test_below(MOB);
    client *k = &c[who];
    const char *z;
    if (k->fd < 0) { CHECK_OK(client_open(k, server_port(g.v))); k->plain = 1; if (test_below(4)) SETTLE(k); }
    client_read(k);
    if (client_saw(k, "20 > ") != (int)playing[who]) { playing[who] = !playing[who]; visits += playing[who]; }
    z = test_below(100) < 85 ? sensible(k) : NULL;
    if (test_below(80) == 0) { client_close(k); memset(k, 0, sizeof *k); k->fd = -1; playing[who] = 0; }
    else {
      if (!z) z = lines[test_below(ARRAY_LEN(lines))];
      client_send(k, z, strlen(z));
      if (test_below(20)) client_send(k, "\r\n", 2);
      buf_clear(&k->in);
    }
    for (i = 0; i < MOB; i++) {
      if (c[i].fd < 0) continue;
      client_read(&c[i]);
      if (c[i].in.len > 100000) buf_clear(&c[i].in);
      if (c[i].eof) { client_close(&c[i]); memset(&c[i], 0, sizeof c[i]); c[i].fd = -1; playing[i] = 0; }
    }
    if (test_below(5) == 0) time_test_advance_ms(test_below(3000));
    if (test_below(300) == 0) time_test_advance_ms(7200000);           /* or nobody could sign in any more */
    server_round(g.v, (int)test_below(2));
    if (step % 250 == 0) {
      char why[200];
      if (!world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
    }
  }
  CHECK(visits > 50);                                      /* or this test tests nothing */
  for (i = 0; i < MOB; i++) if (c[i].fd >= 0) client_close(&c[i]);
  game_close(&g);
}

/* A question is always visible, and no prompt of the game comes in between. */
static void t_prompts(void)
{
  game g;
  client c;
  int i;
  game_config(&g);
  small_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "evelyn");
  expect(&g, &c, "1", "Here you are.\r\n> ");
  buf_clear(&c.in);
  SEND(&c, "later\r\n");
  for (i = 0; i < 10; i++) { server_round(g.v, 2); client_read(&c); }
  seconds(&g, 3);
  if (!wait_for(&g, &c, "Who? ")) { fprintf(stderr, "  seen: %.*s\n", (int)c.in.len, c.in.data); CHECK(0); }
  CHECK_MEM(c.in.data, c.in.len, "> \r\nWho? ");
  buf_clear(&c.in);
  SEND(&c, "\r\n");
  CHECK(wait_for(&g, &c, "And? "));
  CHECK_MEM(c.in.data, c.in.len, "And? ");
  buf_clear(&c.in);
  SEND(&c, "you\r\n");
  CHECK(wait_for(&g, &c, "> "));
  CHECK_MEM(c.in.data, c.in.len, "Hi you\r\n> ");
  client_close(&c);
  game_close(&g);
}

/* A bar that fills on the screen of someone who does not sit still. */
static void t_digging(void)
{
  game g;
  client a, b;
  size_t i;
  int k;
  game_config(&g);
  bag_content(&g);
  write_file(&g, "commands/dig.lua", "command {} function cmd_dig(pc) pc:progress('Digging', 3, { width = 6 }) pc:tell('Gold!') end");
  write_file(&g, "commands/bore.lua", "command {} function cmd_bore(pc) pc:progress('Boring', 20, { width = 2, stop = function() return false end }) end");
  write_file(&g, "commands/shout.lua", "command {} function cmd_shout(pc) world.tell_all('Hey!') end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "anna");
  sign_up(&g, &b, "bert");
  enter_new(&g, &b, "bert");
  /* Nobody disturbs it: one line, and the prompt only behind it. */
  buf_clear(&a.in);
  SEND(&a, "dig\r\n");
  CHECK(wait_for(&g, &a, "Digging ["));
  for (k = 0; k < 40 && !client_saw(&a, "Gold!"); k++) { time_test_advance_ms(100); rounds(&g, 2); client_read(&a); }
  CHECK(wait_for(&g, &a, "> "));
  CHECK_MEM(a.in.data, a.in.len, "Digging [######]\r\nGold!\r\n> ");
  /* Another player is heard, and then a line of her own. */
  buf_clear(&a.in);
  SEND(&a, "dig\r\n");
  CHECK(wait_for(&g, &a, "Digging ["));
  time_test_advance_ms(1000);
  CHECK(wait_for(&g, &a, "##"));
  SEND(&b, "shout\r\n");
  CHECK(wait_for(&g, &a, "\r\nHey!\r\n"));
  time_test_advance_ms(700);
  CHECK(wait_for(&g, &a, "Digging [###"));
  SEND(&a, "count\r\n");
  CHECK(wait_for(&g, &a, "coins 3"));
  for (k = 0; k < 40 && !client_saw(&a, "Gold!"); k++) { time_test_advance_ms(100); rounds(&g, 2); client_read(&a); }
  CHECK(client_saw(&a, "\r\nDigging [######]\r\nGold!\r\n"));
  /* A line is whole or a new one begins; only her own Enter needs no line break from the server. */
  for (i = 0; i < a.in.len; i++) {
    if (a.in.data[i] != '[') continue;
    do i++; while (i < a.in.len && a.in.data[i] == '#');
    if (i == a.in.len || a.in.data[i] == ']' || a.in.data[i] == '\r' || (a.in.len - i > 7 && memcmp(a.in.data + i, "coins 3", 7) == 0)) continue;
    fprintf(stderr, "  seen: %.*s\n", (int)a.in.len, a.in.data);
    CHECK(0);
  }
  /* Slow, and asked all the time whether to go on: still no prompt in the middle of it. */
  buf_clear(&a.in);
  SEND(&a, "bore\r\n");
  CHECK(wait_for(&g, &a, "Boring ["));
  for (k = 0; k < 220 && !client_saw(&a, "]"); k++) { time_test_advance_ms(100); rounds(&g, 2); client_read(&a); }
  CHECK(wait_for(&g, &a, "> "));
  CHECK_MEM(a.in.data, a.in.len, "Boring [##]\r\n> ");
  /* Many at once, and then she is gone. */
  for (k = 0; k < 12; k++) SEND(&a, "dig\r\n");
  rounds(&g, 20);
  time_test_advance_ms(1000);
  rounds(&g, 5);
  hang_up(&g, &a);
  seconds(&g, 70);
  expect(&g, &b, "shout", "Hey!");
  client_close(&b);
  game_close(&g);
}

/* Everything at once on the screen of someone who only answers questions. Each
 * line that grows is whole, or it is left alone; no prompt is ever inside one. */
static void as_seen(buffer *out, const buffer *b)          /* without colors; where the screen is cleared, a line ends */
{
  size_t i;
  for (i = 0; i < b->len; i++) {
    if (b->data[i] != 27) { buf_add_c(out, b->data[i]); continue; }
    for (i++; i < b->len && !((b->data[i] | 32) >= 'a' && (b->data[i] | 32) <= 'z'); i++) { }
    if (i < b->len && b->data[i] == 'J') buf_add(out, "\r\n", 2);
  }
}

/* Apart from spaces and colors. */
static int ends_with(const buffer *b, const char *z)
{
  buffer seen, last;
  size_t n = strlen(z);
  int yes;
  buf_init(&seen, MEM_GENERAL, 0);
  last = *b;
  if (last.len > 200) { last.data += last.len - 200; last.len = 200; }
  as_seen(&seen, &last);
  while (seen.len && seen.data[seen.len - 1] == ' ') seen.len--;
  yes = seen.len >= n && memcmp(seen.data + seen.len - n, z, n) == 0;
  buf_free(&seen);
  return yes;
}

/* The finished bars, or -1. Behind a question the line only goes on when she
 * pressed Enter, which her own client shows: at most enters times. */
static int whole_lines(const buffer *b, unsigned enters)
{
  static const char *const asked[] = { "Well? ", "-- Enter for more, q to stop -- " };
  size_t i, k, from = 0, bars = 0;
  const char *p = b->data;
  for (i = 0; i < b->len; i++) {
    size_t at = i;
    if (p[i] == '\n') { from = i + 1; continue; }
    for (k = 0; i == from && k < ARRAY_LEN(asked); k++) {
      size_t n = strlen(asked[k]);
      if (b->len - i <= n || memcmp(p + i, asked[k], n) != 0 || p[i + n] == '\r') continue;
      if (enters-- == 0) { fprintf(stderr, "  something behind a question\n"); goto wrong; }
      from = i = at = i + n;
      k = (size_t)-1;                                      /* perhaps the next question */
    }
    if (p[i] == '>' && i + 1 < b->len && p[i + 1] == ' ' && i != from) { fprintf(stderr, "  a prompt in a line\n"); goto wrong; }
    if (p[i] != '[') continue;
    while (i + 1 < b->len && p[i + 1] == '#') i++;
    while (i + 1 < b->len && p[i + 1] == '.') i++;
    if (i + 1 < b->len && p[i + 1] == ']') { bars++; continue; }
    if (i + 1 < b->len && p[i + 1] != '\r') { fprintf(stderr, "  something in a bar\n"); goto wrong; }
    continue;
  wrong:
    at = at > 300 ? at - 300 : 0;
    fprintf(stderr, "  %.*s<<<\n", (int)(i + 40 < b->len ? i + 40 - at : b->len - at), p + at);
    return -1;
  }
  return (int)bars;
}

static void t_growing_storm(void)
{
  static const char *const pranks[] = {
    "dig", "dig", "dig", "bore", "shout", "shout", "whisper", "wipe", "small", "wide", "words", "ask", "read", "poke", "stop", "chart"
  };
  static const char *const deeds[] = {
    "function cmd_dig(pc) start(function() A():progress('D' .. random(9), random(1, 60) / 10, { width = random(1, 30), color = 'red' }) end) pc:tell('ok') end",
    "function cmd_bore(pc) local n = random(40) start(function() A():progress('', random(1, 20), { width = random(4), stop = function() n = n - 1 return n == 0 end }) end) pc:tell('ok') end",
    "function cmd_shout(pc) world.tell_all(('hey '):rep(random(30))) end",
    "function cmd_whisper(pc) A():write('psst') pc:tell('ok') end",
    "function cmd_wipe(pc) A():clear() pc:tell('ok') end",
    "function cmd_small(pc) A():set_screen{ width = random(20, 30) } pc:tell('ok') end",
    "function cmd_wide(pc) A():set_screen{ width = random(60, 200), reader = false } pc:tell('ok') end",
    "function cmd_words(pc) A():set_screen{ reader = true } pc:tell('ok') end",
    "function cmd_ask(pc) start(function() A():ask('Well? ') end) pc:tell('ok') end",
    "function cmd_read(pc) A():page(('line\\n'):rep(random(90))) pc:tell('ok') end",
    "function cmd_poke(pc) start(function() A():progress('oops', 3, { stop = function() error('no') end }) end) pc:tell('ok') end",
    "function cmd_stop(pc) start(function() A():progress('gone', 9, { stop = function() return true end }) end) pc:tell('ok') end",
    "function cmd_chart(pc) A():panels{ { A().text.bar(1, 2, { width = 4 }), title = 'x' }, 'b' } pc:tell('ok') end"
  };
  game g;
  client a, b;
  int step, k, bars;
  unsigned questions = 0;
  size_t was, answered = 0;
  buffer screen;
  game_config(&g);
  bag_content(&g);
  for (k = 0; k < (int)ARRAY_LEN(deeds); k++) {
    char file[30], code[400];
    const char *name = strchr(deeds[k], '_') + 1;
    (void)snprintf(file, sizeof file, "commands/%.*s.lua", (int)strcspn(name, "("), name);
    (void)snprintf(code, sizeof code, "local function A() return world.find_pc('Anna') end command {} %s", deeds[k]);
    write_file(&g, file, code);
  }
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "anna");
  sign_up(&g, &b, "bert");
  enter_new(&g, &b, "bert");
  a.plain = 0;
  buf_clear(&a.in);
  for (step = 0; step < 600; step++) {
    if (step < 400) {
      const char *prank = pranks[test_below(ARRAY_LEN(pranks))];
      client_send(&b, prank, strlen(prank));
      SEND(&b, "\r\n");
      if (test_below(3) == 0) time_test_advance_ms(test_below(900));
      if (test_below(40) == 0) time_test_advance_ms(5000);
    } else time_test_advance_ms(250);                      /* in the end, all of it is over */
    /* Until nothing seems to be on its way any more. */
    do {
      was = a.in.len;
      time_sleep_ms(1);
      rounds(&g, 3);
      client_read(&a);
      client_read(&b);
    } while (a.in.len > was);
    buf_clear(&b.in);
    if (a.in.len == answered || (!ends_with(&a.in, "Well?") && !ends_with(&a.in, "q to stop --"))) continue;
    SEND(&a, "\r\n");
    answered = a.in.len;
    questions++;
    rounds(&g, 3);
  }
  buf_init(&screen, MEM_GENERAL, 0);
  as_seen(&screen, &a.in);
  bars = whole_lines(&screen, questions);
  fprintf(stderr, "  %d bars, %u questions\n", bars, questions);
  CHECK(bars >= 10 && questions > 0);
  CHECK(screen.len > 2 && memcmp(screen.data + screen.len - 2, "> ", 2) == 0);
  buf_free(&screen);
  expect(&g, &a, "count", "coins 3");
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* A place that nobody is near is not in memory, but what lies there is not gone.
 * Each question is the first about its place since the start. */
static void t_far_away(void)
{
  static const char *const ways[][2] = {
    { "at:count{ object = 'coin' }", "7" }, { "#at:find{ object = 'coin' }", "1" }, { "at:find_one{ object = 'coin' }.count", "7" }, { "at:each{}().object", "coin" }, { "at.terrain.object", "floor" },
    { "at.region and at.region.object", "nil" }, { "#at:characters()", "0" }, { "#at:exits()", "0" }, { "at:neighbor('up'):neighbor('down'):count{}", "7" },
    { "tostring(at:set_terrain('floor') and at:count{ object = 'coin' })", "7" }, { "at:create('coin', nil, 2) and at:count{ object = 'coin' }", "9" }, { "pc:create('coin'):move_to(at) and at:count{ object = 'coin' }", "8" },
    { "pc:move_to(at) and pc.location:count{ object = 'coin' }", "7" }, { "at:find_one{}:move_to(pc) and pc:count{ object = 'coin' }", "10" }, { "at:emit('ring') and at:count{}", "7" }
  };
  game g;
  client c;
  char code[600], line[40], want[60];
  size_t i;
  bag_content(&g);
  write_file(&g, "commands/hide.lua", "command {} function cmd_hide(pc) for i = 1, 40 do local at = world.location(i * 1000, -i * 77, 0) at:set_terrain('floor') at:create('coin', nil, 7) end pc:tell('Hidden.') end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "alice");
  enter_new(&g, &c, "Alice");
  expect(&g, &c, "hide", "Hidden.");
  client_close(&c);
  game_close(&g);
  for (i = 0; i < ARRAY_LEN(ways); i++) {
    (void)sprintf(line, "commands/ask%c.lua", (char)('a' + i));
    (void)sprintf(code, "command {} function cmd_ask%c(pc) local at = world.location(%lu, -%lu, 0) pc:tell('It is ' .. tostring(%s) .. '.') end", (char)('a' + i), UL((i + 1) * 1000), UL((i + 1) * 77), ways[i][0]);
    write_file(&g, line, code);
  }
  CHECK_OK(game_open(&g));
  sign_in(&g, &c, "alice");
  expect(&g, &c, "1", "Here you are.");
  for (i = 0; i < ARRAY_LEN(ways); i++) {
    (void)sprintf(line, "ask%c", (char)('a' + i));
    (void)sprintf(want, "It is %s.", ways[i][1]);
    expect(&g, &c, line, want);
  }
  client_close(&c);
  game_close(&g);
}

/* Opening with small content; one failing call anywhere leaves nothing behind. */
static void t_sweep_open(void)
{
  game g;
  client c;
  game_config(&g);
  small_content(&g);
  TRY(game_open(&g), done);
  if (client_open(&c, server_port(g.v)) == ERR_OK) {
    SETTLE(&c);
    (void)wait_for(&g, &c, "Account name");
    SEND(&c, "new\r\nevelyn\r\n" PASS "\r\n" PASS "\r\n1\r\n");
    if (wait_for(&g, &c, "Here you are.")) CHECK(player(&g, "Eve") != NULL);
    else CHECK(test_sweeping());
  }
  client_close(&c);
done:
  game_close(&g);
}

/* Any number of different names of values in one chunk and one container. */
static void t_many_names(void)
{
  static const int counts[] = { 1, 2, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129, 200 };
  const int n = counts[test_row()];
  game g;
  client c;
  char want[80];
  bag_content(&g);
  write_file(&g, "commands/fill.lua", "command {} function cmd_fill(pc, args) local most = tonumber(args.text) for _, to in ipairs{ pc:create('bag'), pc.location:create('bag') } do for i = 1, most do to['k' .. i] = i end end pc:tell('Filled.') end");
  write_file(&g, "commands/sum.lua", "command {} function cmd_sum(pc) local s, n = 0, 0 for _, all in ipairs{ pc, pc.location } do for b in all:each{ object = 'bag' } do for k, v in pairs(b:values()) do\n"
             "  if k == 'k' .. tostring(v) then s = s + v n = n + 1 end end end end pc:tell(n .. ' values, sum ' .. s .. '.') end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  enter_new(&g, &c, "anna");
  (void)sprintf(want, "fill %d", n);
  /* One too many, and none of them stays. */
  expect(&g, &c, want, n <= g.cfg.v[CFG_OBJ_MODS_MAX] ? "Filled." : "Something went wrong");
  if (n > g.cfg.v[CFG_OBJ_MODS_MAX]) (void)strcpy(want, "0 values, sum 0.");
  else (void)sprintf(want, "%d values, sum %d.", 2 * n, n * (n + 1));
  expect(&g, &c, "sum", want);
  client_close(&c);
  game_close(&g);
  CHECK_OK(game_open(&g));
  sign_in(&g, &c, "anna");
  expect(&g, &c, "1", "Here you are.");
  expect(&g, &c, "sum", want);
  client_close(&c);
  game_close(&g);
}

/* A thing that goes on for ever when somebody leaves cannot keep them. */
static void t_trapped(void)
{
  static const char *const handlers[] = { "self:emit('again')", "while true do end", "error('stay')", "pc = nil world.location(0, 0, 0):create('coin', {}, 5) error('stay')", "local function f() return f() end f()", "for p in ipairs(world.pcs()) do end self:delete() self.x = 1" };
  game g;
  client a, b;
  char file[600];
  bag_content(&g);
  (void)sprintf(file, "object { id = 'trap' }\nfunction on(self, event) %s end\nlisten { activity = 'leave', scope = 'here', handler = 'on' }\nlisten { activity = 'again', handler = 'on' }", handlers[test_row()]);
  write_file(&g, "objects/trap.lua", file);
  write_file(&g, "commands/trap.lua", "command {} function cmd_trap(pc) pc.location:create('trap') pc:tell('Set.') end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "anna");
  sign_up(&g, &b, "bert");
  enter_new(&g, &b, "bert");
  expect(&g, &a, "trap", "Set.");
  expect(&g, &a, "quit", "Choose 1-");
  CHECK(!player(&g, "Anna"));
  hang_up(&g, &b);
  seconds(&g, 70);
  CHECK(!player(&g, "Bert"));
  expect(&g, &a, "1", "Here you are.");
  expect(&g, &a, "count", "coins 3 purse 1 bag 7.");
  expect(&g, &a, "quit", "Choose 1-");
  client_close(&a);
  game_close(&g);
}

const test_case suite_game[] = {
  { "many_names", t_many_names, T_ROWS(15) },
  { "trapped", t_trapped, T_ROWS(6) },
  { "readme", t_readme, T_PLAIN },
  { "harbor", t_harbor, T_PLAIN },
  { "poison", t_poison, T_PLAIN },
  { "two_players", t_two_players, T_PLAIN },
  { "leaving", t_leaving, T_PLAIN },
  { "prompts", t_prompts, T_PLAIN },
  { "digging", t_digging, T_PLAIN },
  { "growing_storm", t_growing_storm, T_ROWS(12) },
  { "mob", t_mob, T_LONG },
  { "far_away", t_far_away, T_PLAIN },
  { "open_sweep", t_sweep_open, T_SWEEP },
  { NULL, NULL, 0 }
};
