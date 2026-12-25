/* The whole server with the real content, played over real connections. */
#include "client.h"

#include <stdlib.h>

#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "server.h"

typedef struct game { config cfg; server *v; buffer why; } game;

static void game_config(game *g)
{
  memset(g, 0, sizeof *g);
  config_defaults(&g->cfg);
  g->cfg.v[CFG_NET_PORT] = g->cfg.v[CFG_NET_PROXY_PORT] = 0;
  g->cfg.v[CFG_RATE_CONN_PER_IP_MIN] = 100000;
  g->cfg.v[CFG_RATE_SESSIONS_PER_IP] = 4000;
  g->cfg.v[CFG_RATE_CMD_BURST] = g->cfg.v[CFG_RATE_CMD_PER_SEC] = 1000;
  buf_init(&g->why, MEM_GENERAL, 0);
}

static err game_open(game *g)
{
  err e = signals_install(NULL);
  if (e == ERR_OK) e = server_open(&g->v, &g->cfg, &g->why);
  if (e != ERR_OK && !test_sweeping()) fprintf(stderr, "%.*s", (int)g->why.len, g->why.data);
  return e;
}

static void game_close(game *g)
{
  char why[200];
  if (g->v && !world_check(server_world(g->v), why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
  server_close(g->v);
  buf_free(&g->why);
  log_close();
}

static int wait_for(game *g, client *c, const char *z)
{
  int i;
  for (i = 0; i < 600; i++) {
    client_read(c);
    if (client_saw(c, z)) return 1;
    if (c->eof || (test_sweeping() && i == 60)) return 0;
    server_round(g->v, 2);
  }
  return 0;
}

/* Types a line and waits for an answer that contains the text. */
static void expect(game *g, client *c, const char *line, const char *z)
{
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  client_send(c, "\r\n", 2);
  if (wait_for(g, c, z)) return;
  fprintf(stderr, "  typed: %s\n  seen: %.*s\n  not seen: %s\n", line, (int)c->in.len, c->in.data ? c->in.data : "", z);
  CHECK(0);
}

static void seconds(game *g, unsigned n)
{
  while (n--) { time_test_advance_ms(1000); server_round(g->v, 0); server_round(g->v, 0); }
}

static void join(game *g, client *c, const char *people, const char *name)
{
  CHECK_OK(client_open(c, server_port(g->v)));
  c->plain = 1;
  SETTLE(c);
  CHECK(wait_for(g, c, "Choose 1-3: "));
  expect(g, c, people, "What is your name? ");
  expect(g, c, name, "20/20 > ");
}

static pc *player(game *g, const char *name) { return world_find_pc(server_world(g->v), name, strlen(name)); }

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
  seconds(&g, 20);
  expect(&g, &c, "score", "1/20");
  CHECK(!client_saw(&c, "suffer"));                       /* six bites, then it is over */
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
  CHECK_OK(client_open(&b, server_port(g.v)));
  b.plain = 1;
  SETTLE(&b);
  CHECK(wait_for(&g, &b, "Choose 1-3: "));
  expect(&g, &b, "9", "Choose 1-3: ");
  expect(&g, &b, "2", "What is your name? ");
  expect(&g, &b, "ALICE", "That name is taken.");
  expect(&g, &b, "x", "A name has 3 to 16 letters");
  expect(&g, &b, "@shutdown", "Unknown command.");
  expect(&g, &b, "bob", "You see Alice here.");
  buf_clear(&a.in);
  expect(&g, &b, "say {red}\\{bold} 100%n", "You say, \"{red}\\{bold} 100%n\"");
  CHECK(wait_for(&g, &a, "says, \"{red}\\{bold} 100%n\""));
  expect(&g, &a, "@ban bob", "Unknown command.");
  expect(&g, &a, "xyzzy", "Unknown command.");
  expect(&g, &a, "s", "> ");
  expect(&g, &a, "s", "You push the door open.");
  expect(&g, &a, "who", "Bob");
  expect(&g, &a, "screen", "Choose 1-5: ");
  expect(&g, &a, "4", "Do you use a screen reader?");
  CHECK(!client_saw(&a, "20/20"));                        /* no prompt of the game in between */
  expect(&g, &a, "y", "> ");
  expect(&g, &a, "l", "Ways: ");
  buf_clear(&a.in);
  SEND(&a, "quit\r\n");
  CHECK(!wait_for(&g, &a, "never") && a.eof && client_saw(&a, "Goodbye."));
  CHECK(!player(&g, "Alice") && player(&g, "Bob"));
  client_close(&a);
  client_close(&b);
  game_close(&g);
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
  bodies = server_world(g.v)->containers.count;
  for (i = 0; i < 3; i++) {
    char name[] = "adama";
    name[4] = (char)('a' + i);
    join(&g, &c[i], "2", name);
  }
  CHECK_U(server_world(g.v)->all_pcs.next != &server_world(g.v)->all_pcs, 1);
  CHECK_OK(client_open(&c[3], server_port(g.v)));          /* gone while choosing */
  SETTLE(&c[3]);
  CHECK(wait_for(&g, &c[3], "Choose 1-3: "));
  client_close(&c[3]);
  CHECK_OK(client_open(&c[4], server_port(g.v)));          /* gone while naming, with input waiting */
  SETTLE(&c[4]);
  CHECK(wait_for(&g, &c[4], "Choose 1-3: "));
  SEND(&c[4], "1\r\nnobody\r\nlook\r\nlook\r\n");
  client_close(&c[4]);
  SEND(&c[0], "quit\r\nlook\r\nlook\r\n");
  client_close(&c[1]);                                     /* the line breaks */
  SEND(&c[2], "screen\r\n");                               /* in the middle of a question */
  for (i = 0; i < 20; i++) server_round(g.v, 2);
  CHECK(!player(&g, "Adama") && player(&g, "Adamb") && player(&g, "Adamc"));
  client_close(&c[2]);
  client_close(&c[0]);
  seconds(&g, 58);
  CHECK(player(&g, "Adamb") != NULL);                      /* it stays for a minute */
  seconds(&g, 5);
  CHECK(!player(&g, "Adamb") && !player(&g, "Adamc") && !player(&g, "Nobody"));
  seconds(&g, 1);
  CHECK_U(server_world(g.v)->refs.count, refs);
  CHECK_U(server_world(g.v)->containers.count, bodies);
  CHECK_U(server_net(g.v)->count, 0);
  /* Doing nothing for half an hour ends a session. */
  join(&g, &c[0], "1", "sleepy");
  buf_clear(&c[0].in);
  seconds(&g, (unsigned)g.cfg.v[CFG_SESSION_IDLE_SEC] + 3);
  CHECK(!player(&g, "Sleepy"));
  client_close(&c[0]);
  game_close(&g);
}

/* Players who type anything at all, leave at any time and come back. */
static void t_mob(void)
{
  static const char *const lines[] = {
    "n", "s", "e", "w", "ne", "sw", "u", "d", "look", "l goblin", "l {", "search", "attack goblin", "kill goblin", "get all", "get", "drop sword",
    "drop dagger", "drop", "i", "wield sword", "wield", "close s", "close", "say hi", "say {clear}{bold", "say", "score", "who", "help", "help get",
    "map", "map off", "map on", "map 99999999999999999999", "screen", "1", "2", "3", "4", "5", "6", "y", "n", "quit", "", "   ", "@", "@save", "go", "go go go",
    "\001\002\377", "\377\373\037", "\377\372\030\000x", "%s%s%n", "....................................................................", "2", "zoe", "eve", "ann"
  };
  enum { MOB = 12 };
  game g;
  client c[MOB];
  unsigned step, i;
  memset(c, 0, sizeof c);
  for (i = 0; i < MOB; i++) c[i].fd = -1;
  game_config(&g);
  g.cfg.v[CFG_INPUT_DROPPED_PER_MIN] = 100000;
  CHECK_OK(game_open(&g));
  for (step = 0; step < 2500; step++) {
    client *k = &c[test_below(MOB)];
    char name[8];
    if (k->fd < 0) { CHECK_OK(client_open(k, server_port(g.v))); if (test_below(4)) SETTLE(k); }
    if (test_below(60) == 0) { client_close(k); memset(k, 0, sizeof *k); k->fd = -1; }
    else if (test_below(12) == 0) {
      for (i = 0; i < 5; i++) name[i] = (char)('a' + test_below(26));
      name[5] = '\n';
      client_send(k, name, 6);
    } else {
      const char *z = lines[test_below(ARRAY_LEN(lines))];
      client_send(k, z, strlen(z));
      if (test_below(20)) client_send(k, "\r\n", 2);
    }
    for (i = 0; i < MOB; i++) {
      if (c[i].fd < 0) continue;
      client_read(&c[i]);
      buf_clear(&c[i].in);
      if (c[i].eof) { client_close(&c[i]); memset(&c[i], 0, sizeof c[i]); c[i].fd = -1; }
    }
    if (test_below(5) == 0) time_test_advance_ms(test_below(3000));
    server_round(g.v, 0);
    if (step % 250 == 0) {
      char why[200];
      if (!world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
    }
  }
  for (i = 0; i < MOB; i++) if (c[i].fd >= 0) client_close(&c[i]);
  game_close(&g);
}

static void small_content(game *g)
{
  static const char *const files[][2] = {
    { "objects/floor.lua", "object { id = 'floor', glyph = '.' }" },
    { "maps/m.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '..' } }" },
    { "commands/look.lua", "command {} function cmd_look(pc) pc:tell('Here you are.') end" },
    { "commands/later.lua", "command {} function cmd_later(pc) wait(2) pc:tell('Hi ' .. pc:ask('Who? ') .. pc:ask('And? ')) end" },
    { "chargen.lua", "function chargen(session) return { name = 'Eve', start = { x = 0, y = 0, z = 0 }, version = 1, carries = { 'floor' } } end" }
  };
  size_t i;
  char full[600];
  strcpy(g->cfg.base_dir, test_path("."));
  for (i = 0; i < ARRAY_LEN(files); i++) {
    char *slash;
    (void)snprintf(full, sizeof full, "%s/content/%s", g->cfg.base_dir, files[i][0]);
    slash = strrchr(full, '/');
    *slash = 0;
    (void)dir_make(full);
    *slash = '/';
    if (test_sweeping() && file_write_all(full, files[i][1], strlen(files[i][1])) == ERR_OK) continue;
    CHECK_OK(file_write_all(full, files[i][1], strlen(files[i][1])));
  }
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
  CHECK_OK(client_open(&c, server_port(g.v)));
  c.plain = 1;
  SETTLE(&c);
  CHECK(wait_for(&g, &c, "Here you are.\r\n> "));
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
    if (wait_for(&g, &c, "Here you are.")) CHECK(player(&g, "Eve") != NULL);
    else CHECK(test_sweeping());
  }
  client_close(&c);
done:
  game_close(&g);
}

const test_case suite_game[] = {
  { "harbor", t_harbor, T_PLAIN },
  { "poison", t_poison, T_PLAIN },
  { "two_players", t_two_players, T_PLAIN },
  { "leaving", t_leaving, T_PLAIN },
  { "prompts", t_prompts, T_PLAIN },
  { "mob", t_mob, T_LONG },
  { "open_sweep", t_sweep_open, T_SWEEP },
  { NULL, NULL, 0 }
};
