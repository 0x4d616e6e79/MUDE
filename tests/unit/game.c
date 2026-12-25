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
  err e = signals_install(NULL);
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
  if (e == ERR_OK) { e = store_check(db_main(d), &report); db_close(d); }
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
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  client_send(c, "\r\n", 2);
  if (wait_for(g, c, z)) return;
  fprintf(stderr, "  typed: %s\n  seen: %.*s\n  not seen: %s\n", line, (int)c->in.len, c->in.data ? c->in.data : "", z);
  CHECK(0);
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
  arrive(g, c);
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

int64_t count_rows(game *g, const char *table)
{
  char sql[80];
  (void)snprintf(sql, sizeof sql, "SELECT count(*) FROM %s", table);
  return ask_db(g, sql);
}
