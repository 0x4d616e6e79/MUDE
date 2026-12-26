/* SPDX-License-Identifier: GPL-2.0-only */
#include "game.h"

#include "sqlite3.h"

#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "store.h"

void game_config(game *g)
{
  memset(g, 0, sizeof *g);
  config_defaults(&g->cfg);
  g->cfg.v[CFG_NET_PORT] = g->cfg.v[CFG_NET_PROXY_PORT] = 0;
  g->cfg.v[CFG_RATE_CONN_PER_IP_MIN] = 100000;
  g->cfg.v[CFG_RATE_SESSIONS_PER_IP] = 4000;
  g->cfg.v[CFG_RATE_SIGNUPS_PER_IP_HOUR] = 100000;
  g->cfg.v[CFG_RATE_CMD_BURST] = g->cfg.v[CFG_RATE_CMD_PER_SEC] = 1000;
  g->cfg.v[CFG_AUTH_MEMORY_KB] = 64;
  g->cfg.v[CFG_BUDGET_CPU_MS] = 600000;                    /* this build is slow; tests about the budget set their own */
  g->cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;                  /* the same */
  g->cfg.v[CFG_AUTH_PASSES] = 1;
  strcpy(g->cfg.var_dir, test_path("var"));
  buf_init(&g->why, MEM_GENERAL, 0);
}

void small_content(game *g)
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

err game_open(game *g)
{
  err e = process_init();
  buf_clear(&g->why);
  if (e == ERR_OK) e = server_open(&g->v, &g->cfg, &g->why);
  if (e != ERR_OK && !test_sweeping()) fprintf(stderr, "%.*s", (int)g->why.len, g->why.data ? g->why.data : "");
  return e;
}

static void check_stored(game *g)
{
  buffer report;
  db *d;
  err e;
  buf_init(&report, MEM_GENERAL, 0);
  e = db_open(&d, g->cfg.var_dir, NULL, &report);
  if (e == ERR_OK) { e = admin_check(db_main(d), &report); db_close(d); }
  if (e != ERR_OK) { fprintf(stderr, "  stored: %s\n%.*s", err_text(e), (int)report.len, report.data ? report.data : ""); CHECK(0); }
  buf_free(&report);
}

void game_close(game *g)
{
  char why[200];
  int was_open = g->v != NULL;
  if (g->v && !world_check(server_world(g->v), why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
  server_close(g->v);
  g->v = NULL;
  if (was_open && !test_sweeping()) check_stored(g);
  buf_free(&g->why);
  log_close();
}

int wait_for(game *g, client *c, const char *z)
{
  int i;
  for (i = 0; i < 1500; i++) {
    client_read(c);
    if (client_saw(c, z)) return 1;
    if (c->eof || (test_sweeping() && i == 150)) return 0;
    server_round(g->v, 2);
  }
  return 0;
}

void expect(game *g, client *c, const char *line, const char *z)
{
  int k;
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  client_send(c, "\r\n", 2);
  if (wait_for(g, c, z)) return;
  fprintf(stderr, "  typed: %s\n  seen: %.*s\n  not seen: %s\n", line, (int)c->in.len, c->in.data ? c->in.data : "", z);
  for (k = 0; k < LOG_KINDS; k++) {                        /* the reason is often here */
    buffer b;
    buf_init(&b, MEM_GENERAL, 0);
    log_recent(k ? LOG_SCRIPT : LOG_SERVER, 8, "", 0, &b);
    if (b.len) fprintf(stderr, "%s\n%.*s", k ? "  scripts:" : "  server:", (int)b.len, b.data);
    buf_free(&b);
  }
  CHECK(0);
}

void hang_up(game *g, client *c)
{
  size_t before = server_net(g->v)->count;
  int i;
  client_close(c);
  for (i = 0; server_net(g->v)->count >= before; i++) {
    if (test_sweeping() && i == 150) return;
    CHECK(i < 1500);
    server_round(g->v, 2);
  }
}

void both_here(const session *a, const session *b)
{
  net_poll_item it[2];
  int i;
  memset(it, 0, sizeof it);
  it[0].fd = a->fd;
  it[1].fd = b->fd;
  it[0].want = it[1].want = NET_IN;
  for (i = 0; i < 2000 && !(net_poll(it, 2, 0) == 2 && (it[0].got & it[1].got & NET_IN)); i++) time_sleep_ms(1);
  CHECK(i < 2000);
}

void rounds(game *g, unsigned n) { while (n--) server_round(g->v, 1); }

void seconds(game *g, unsigned n)
{
  while (n--) { time_test_advance_ms(1000); server_round(g->v, 0); server_round(g->v, 0); }
}

void arrive(game *g, client *c)
{
  CHECK_OK(client_open(c, server_port(g->v)));
  c->plain = 1;
  SETTLE(c);
  rounds(g, 2);
  time_test_advance_ms(100);                              /* the greeting comes with the next tick */
  if (wait_for(g, c, "Account name, or new: ")) return;
  fprintf(stderr, "  no greeting for connection %lu, end %d, seen: %.*s\n", UL(server_net(g->v)->count), c->eof, (int)c->in.len, c->in.data ? c->in.data : "");
  CHECK(0);
}

void sign_up(game *g, client *c, const char *name)
{
  arrive(g, c);
  expect(g, c, "new", "Name for your account");
  expect(g, c, name, "New password: ");
  expect(g, c, PASS, "The same password again: ");
  expect(g, c, PASS, "Choose 1-4: ");
}

void sign_in(game *g, client *c, const char *name)
{
  int i;
  arrive(g, c);
  /* That somebody was here before is stored on its own, and may still be on its way. */
  for (i = 0; i < 2000 && db_on_its_way(server_admin(g->v)->d); i++) server_round(g->v, 2);
  expect(g, c, name, "Password: ");
  expect(g, c, PASS, "Welcome back, ");
}

void join(game *g, client *c, const char *people, const char *name)
{
  sign_up(g, c, name);
  expect(g, c, "1", "Choose 1-3: ");
  expect(g, c, people, "What is your name? ");
  expect(g, c, name, "20/20 > ");
}

pc *player(game *g, const char *name) { return world_find_pc(server_world(g->v), name, strlen(name)); }

/* A connection of its own, so that it sees what is stored and nothing else. */
int64_t ask_db(game *g, const char *sql)
{
  sqlite3 *h;
  sqlite3_stmt *st;
  char path[PATH_TEXT_MAX];
  int64_t v;
  (void)snprintf(path, sizeof path, "%s/mud.db", g->cfg.var_dir);
  CHECK(sqlite3_open(path, &h) == SQLITE_OK);
  (void)sqlite3_busy_timeout(h, 5000);
  if (sqlite3_prepare_v2(h, sql, -1, &st, NULL) != SQLITE_OK) { fprintf(stderr, "  %s\n", sqlite3_errmsg(h)); CHECK(0); }
  v = sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int64(st, 0) : -1;
  (void)sqlite3_finalize(st);
  (void)sqlite3_close(h);
  return v;
}

int64_t ask_until(game *g, const char *sql, int64_t want)
{
  int64_t v = ask_db(g, sql);
  int i;
  for (i = 0; i < 2000 && v != want; i++) { server_round(g->v, 5); v = ask_db(g, sql); }
  return v;
}

int64_t count_rows(game *g, const char *table)
{
  char sql[80];
  (void)snprintf(sql, sizeof sql, "SELECT count(*) FROM %s", table);
  return ask_db(g, sql);
}

/* A small world with things to carry, where characters choose their names. */
void write_file(const game *g, const char *name, const char *text)
{
  char full[700], *slash;
  (void)snprintf(full, sizeof full, "%s/content/%s", g->cfg.base_dir, name);
  slash = strrchr(full, '/');
  *slash = 0;
  (void)dir_make(full);
  *slash = '/';
  if (test_sweeping() && file_write_all(full, text, strlen(text)) == ERR_OK) return;
  CHECK_OK(file_write_all(full, text, strlen(text)));
}

void bag_content(game *g)
{
  game_config(g);
  small_content(g);
  write_file(g, "objects/coin.lua", "object { id = 'coin' }");
  write_file(g, "objects/purse.lua", "object { id = 'purse', value = 0 }");
  write_file(g, "objects/bag.lua", "object { id = 'bag', holds = { { 'coin', count = 7 }, 'purse' } }");
  write_file(g, "commands/more.lua", "command {} function cmd_more(pc) pc:create('coin', {}, 5) pc:tell('Now ' .. pc:add('purse', 1)) end");
  write_file(g, "commands/count.lua", "command {} function cmd_count(pc) pc:tell('coins ' .. pc:count{ object = 'coin' } .. ' purse ' .. pc:get('purse') .. ' bag ' .. "
                                      "pc:find_one{ object = 'bag' }.contents:count{ object = 'coin' } .. '.') end");
  write_file(g, "commands/quit.lua", "command {} function cmd_quit(pc) pc:leave_game() end");
  write_file(g, "commands/away.lua", "command {} function cmd_away(pc) pc:move_to(world.location(1, 0, 0)) pc:tell('Moved.') end");
  write_file(g, "commands/where.lua", "command {} function cmd_where(pc) pc:tell('At ' .. pc.location.x .. '.') end");
  write_file(g, "chargen.lua", CHARGEN);
}

void enter_new(game *g, client *c, const char *name)
{
  expect(g, c, "delete", "Please type one of the numbers");
  CHECK(visitor_of(server_net(g->v)->sessions[server_net(g->v)->count - 1]) != NULL);
  expect(g, c, "1", "Your name? ");
  expect(g, c, name, "Here you are.\r\n> ");
}

uint64_t total_of(const game *g, const char *object)
{
  const struct object *o = object_find(server_world(g->v), object, strlen(object));
  return o ? o->ref_total : 0;
}

int wait_either(game *g, client *c, const char *a, const char *b)
{
  int i;
  for (i = 0; i < 1500; i++) {
    client_read(c);
    if (client_saw(c, a) || client_saw(c, b)) return 1;
    if (c->eof) return 0;
    server_round(g->v, 2);
  }
  return 0;
}

void make_admin(game *g, const char *name)
{
  char sql[120];
  (void)snprintf(sql, sizeof sql, "UPDATE accounts SET level = 100 WHERE name = '%s' COLLATE NOCASE", name);
  (void)ask_db(g, sql);
}

/* An admin at the account menu. */
void boss(game *g, client *c, const char *name)
{
  sign_up(g, c, name);
  hang_up(g, c);
  make_admin(g, name);
  sign_in(g, c, name);
  CHECK(wait_for(g, c, "Choose 1-5: "));
}

/* The same in the world, with the character of the same name. */
void boss_plays(game *g, client *c, const char *name)
{
  boss(g, c, name);
  enter_new(g, c, name);
}

void plays(game *g, client *c, const char *name)
{
  sign_up(g, c, name);
  enter_new(g, c, name);
}

/* Until what was changed is stored and nobody rests in memory any more. */
void settle(game *g)
{
  store *s = server_store(g->v);
  int i;
  for (i = 0; i < 2000 && (store_is_dirty(s) || s->in_flight || s->failed); i++) {
    if (!s->in_flight) { store_hurry(s); time_test_advance_ms(100); }
    server_round(g->v, 2);
  }
  if (i == 2000) fprintf(stderr, "  dirty %d, in flight %d, failed %d\n", store_is_dirty(s), s->in_flight, s->failed != NULL);
  CHECK(i < 2000);
  seconds(g, 1);
  settle_log(g);
}

/* Entries of the audit log go their own way, and so does the time of the last visit. */
void settle_log(game *g)
{
  int i;
  for (i = 0; i < 2000 && (server_admin(g->v)->log->next || server_admin(g->v)->log->in_flight); i++) server_round(g->v, 2);
}

session *newest(const game *g) { const network *n = server_net(g->v); return n->count ? n->sessions[n->count - 1] : NULL; }
