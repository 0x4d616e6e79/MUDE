/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * A database that somebody or something has damaged: every column with every
 * kind of wrong value, rows and tables that are gone, and files that are not
 * what they should be. The server says why it does not start, or it runs, and
 * whoever is not touched by the damage plays on. It never gets worse.
 */
#include "game.h"

#include <stdlib.h>

#include "sqlite3.h"

#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "admin.h"

/* A row of each table that is not Berta's: she is the one who must play on. */
static const struct { const char *table, *column, *where; } columns[] = {
#define ANNA "name = 'anna'"
#define BODY "container_id = (SELECT container_id FROM characters WHERE " ANNA ")"
  { "meta", "key", "key = 'next_id'" }, { "meta", "value", "key = 'next_id'" }, { "meta", "value", "key = 'schema_version'" },
  { "meta", "key", "key = 'schema_version'" }, { "meta", "value", "key NOT IN ('next_id', 'schema_version')" },
  { "settings", "key", "1" }, { "settings", "value", "1" },
  { "accounts", "account_id", ANNA }, { "accounts", "name", ANNA }, { "accounts", "pass_hash", ANNA }, { "accounts", "must_change", ANNA }, { "accounts", "level", ANNA },
  { "accounts", "locked_until", ANNA }, { "accounts", "lock_reason", ANNA }, { "accounts", "muted_until", ANNA }, { "accounts", "created_at", ANNA },
  { "accounts", "last_seen_at", ANNA },
  { "account_notes", "note_id", "1" }, { "account_notes", "account_id", "1" }, { "account_notes", "author", "1" }, { "account_notes", "at", "1" }, { "account_notes", "body", "1" },
  { "bans", "range", "1" }, { "bans", "until", "1" }, { "bans", "reason", "1" }, { "bans", "created_by", "1" }, { "bans", "created_at", "1" },
  { "objects", "obj_id", "name = 'coin'" }, { "objects", "name", "name = 'coin'" }, { "objects", "ref_total", "name = 'coin'" },
  { "containers", "container_id", BODY }, { "containers", "kind", BODY }, { "containers", "owner_ref", BODY }, { "containers", "version", BODY }, { "containers", "data", BODY },
  { "containers", "data", "owner_ref <> 0" }, { "containers", "owner_ref", "owner_ref <> 0" }, { "containers", "kind", "owner_ref <> 0" },
  { "characters", "char_id", ANNA }, { "characters", "account_id", ANNA }, { "characters", "name", ANNA }, { "characters", "container_id", ANNA },
  { "characters", "x", ANNA }, { "characters", "y", ANNA }, { "characters", "z", ANNA }, { "characters", "created_at", ANNA }, { "characters", "last_played_at", ANNA },
  { "chunks", "cx", "cx = 0" }, { "chunks", "cy", "cx = 0" }, { "chunks", "cz", "cx = 0" }, { "chunks", "data", "cx = 0" },
  { "map_placements", "map", "1" }, { "map_placements", "object", "1" }, { "map_placements", "x", "1" }, { "map_placements", "y", "1" }, { "map_placements", "z", "1" },
  { "audit", "at", "1" }, { "audit", "account", "1" }, { "audit", "address", "1" }, { "audit", "action", "1" }, { "audit", "target", "1" }, { "audit", "outcome", "1" }
};

/* C stands for the column itself. */
static const char *const values[] = {
  "NULL", "-1", "0", "9223372036854775807", "-9223372036854775808", "1e300", "'anna; DROP TABLE accounts'", "''", "x'00'", "x'1b5b33316d0d0a07ff00c328'",
  "CAST(x'1b5b33316d0d0a07ff00c328' AS TEXT)", "randomblob(60)", "zeroblob(3000000)", "CAST(hex(zeroblob(1000000)) AS TEXT)", "substr(C, 1, length(C) / 2)", "C || x'00'"
};

static sqlite3 *open_file(const game *g)
{
  sqlite3 *h;
  char path[PATH_TEXT_MAX];
  (void)snprintf(path, sizeof path, "%s/mud.db", g->cfg.var_dir);
  CHECK(sqlite3_open(path, &h) == SQLITE_OK);
  return h;
}

/* As a broken disk would: without asking the rules of the table. */
static int damage(const game *g, const char *sql, int against_rules)
{
  sqlite3 *h = open_file(g);
  int rc = SQLITE_OK, changed;
  if (against_rules) {
    (void)sqlite3_db_config(h, SQLITE_DBCONFIG_DEFENSIVE, 0, NULL);
    CHECK(sqlite3_exec(h, "PRAGMA writable_schema=ON; CREATE TABLE was AS SELECT name, sql FROM sqlite_schema WHERE type = 'table'; "
                          "UPDATE sqlite_schema SET sql = replace(sql, ' NOT NULL', '') WHERE type = 'table' AND sql NOT LIKE '%WITHOUT ROWID'", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(sqlite3_close(h) == SQLITE_OK);
    h = open_file(g);
  }
  rc = sqlite3_exec(h, sql, NULL, NULL, NULL);
  changed = sqlite3_changes(h);
  if (rc != SQLITE_OK) fprintf(stderr, "  SQLite does not let it happen: %s\n", sqlite3_errmsg(h));
  if (against_rules)
    CHECK(sqlite3_exec(h, "PRAGMA writable_schema=ON; UPDATE sqlite_schema SET sql = (SELECT was.sql FROM was WHERE was.name = sqlite_schema.name) "
                          "WHERE type = 'table' AND name IN (SELECT name FROM was); DROP TABLE was", NULL, NULL, NULL) == SQLITE_OK);
  CHECK(sqlite3_close(h) == SQLITE_OK);
  return rc == SQLITE_OK && changed > 0;
}

/* How many problems the check of everything finds; 1,000,000 when it cannot even look. */
static unsigned long problems(const game *g, buffer *report)
{
  db *d;
  unsigned long n = 0;
  size_t i;
  buf_clear(report);
  if (db_open(&d, g->cfg.var_dir, NULL, report) != ERR_OK) return 1000000;
  n = admin_check(db_main(d), report) != ERR_OK;
  db_close(d);
  for (i = 0; i < report->len; i++) n += report->data[i] == '\n';
  return n;
}

/* Two accounts with a character each, and something in every table. */
static void prepare(game *g)
{
  client a, b;
  bag_content(g);
  g->cfg.v[CFG_WORLD_TICK_MS] = 10;                        /* nobody has to wait for the next one */
  write_file(g, "maps/two.lua", "map { origin = { x = 50, y = 50 }, legend = { ['.'] = 'floor', ['c'] = { 'floor', 'coin' } }, rows = { '.c' } }");
  write_file(g, "commands/drop.lua", "command {} function cmd_drop(pc) pc:find_one{ object = 'coin' }:move_to(pc.location) pc:tell('Dropped.') end");
  CHECK_OK(game_open(g));
  sign_up(g, &a, "anna");
  enter_new(g, &a, "anna");
  expect(g, &a, "drop", "Dropped.");
  sign_up(g, &b, "berta");
  hang_up(g, &b);
  settle(g);
  (void)ask_db(g, "UPDATE accounts SET level = 100 WHERE name = 'berta'");
  sign_in(g, &b, "berta");
  enter_new(g, &b, "berta");
  expect(g, &b, "@goto 50 50 0", "> ");                    /* away from what will be damaged */
  expect(g, &b, "@motd set Hello", "Hello");
  expect(g, &b, "@account note anna Likes coins.", "> ");
  expect(g, &b, "@account mute anna 1h noise", "> ");
  settle(g);
  (void)ask_db(g, "INSERT INTO bans VALUES('192.0.2.0/24', 4000000000, 'spam', 'berta', 1000)");
  client_close(&a);
  client_close(&b);
  seconds(g, 5);
  settle(g);
  game_close(g);
}

static FILE *messages;

static int all_done(const game *g)
{
  const network *n = server_net(g->v);
  size_t i;
  for (i = 0; i < n->count; i++) if (n->sessions[i]->pending_lines || n->sessions[i]->busy) return 0;
  return 1;
}

/* Types a line; everything has to be over after at most ten seconds of the
 * server's time. */
static void say_line(game *g, client *c, const char *line)
{
  int quiet, i;
  const uint64_t from = time_mono_us();
  buf_clear(&c->in);
  if (c->eof) return;
  client_send(c, line, strlen(line));
  SEND(c, "\r\n");
  for (quiet = i = 0; quiet < 4 && (i < 400 || time_mono_us() - from < 40000000u); i++) {
    if (i % 4 == 3 && i < 400) time_test_advance_ms(100);
    server_round(g->v, i > 8);
    client_read(c);
    quiet = c->in.len > 0 && all_done(g) ? quiet + 1 : 0;
    if (c->eof) break;
  }
  if (c->in.len == 0 && !c->eof) { fprintf(stderr, "  no answer to: %s\n", line); CHECK(0); }
  if (messages) fprintf(messages, "--- %s\n%.*s\n", line, (int)(c->in.len < 1500 ? c->in.len : 1500), c->in.data ? c->in.data : "");
}

/* What was typed is answered with text and nothing else. */
static void is_clean(const client *c, const char *line)
{
  size_t i;
  for (i = 0; i < c->in.len; i++) {
    unsigned char b = (unsigned char)c->in.data[i];
    if (b == 255) { i += 2; continue; }                    /* it hides a password */
    if ((b < 32 && b != '\r' && b != '\n') || b == 127) { fprintf(stderr, "  %s: byte %d at %lu\n", line, b, UL(i)); CHECK(0); }
  }
}

/* Whether Berta can play as if nothing had happened, and Anna too if the check found nothing. */
static void live_with(game *g, int berta_plays, int anna_plays)
{
  static const char *const looks[] = {
    "look", "count", "more", "@status", "@stats", "@config list", "@motd show", "@account list", "@account list admin", "@account list locked", "@account list unseen 1h",
    "@account show anna", "@account note anna", "@account show berta", "@char list", "@char show anna", "@char show berta", "@who", "@ban list", "@look here", "@object list",
    "@object show coin", "@object find coin", "@chunk list", "@chunk show", "@map list", "@map check two", "@audit", "@audit anna", "@log server", "@db check", "@save",
    "@char move anna 0 0 0", "@account unlock anna", "@account unmute anna", "@char rename anna anne", "yes", "@account rename anna anne", "yes", "@account lock anne 1h", "yes",
    "@ban remove 192.0.2.0/24", "yes", "@motd clear", "@map import two", "yes", "@backup now", "@save", "look"
  };
  static const char *const tries[] = { "anna", PASS, PASS, PASS, "1", "1", "carla", "look", "count", "more", "drop", "away", "quit", "1" };
  client a, b;
  char why[200];
  size_t i;
  if (berta_plays) {
    sign_in(g, &b, "berta");
    expect(g, &b, "1", "> ");
  } else {
    CHECK_OK(client_open(&b, server_port(g->v)));
    b.plain = 1;
    SETTLE(&b);
    say_line(g, &b, "berta");
    say_line(g, &b, PASS);
    say_line(g, &b, "1");
  }
  CHECK_OK(client_open(&a, server_port(g->v)));
  a.plain = 1;
  SETTLE(&a);
  for (i = 0; i < ARRAY_LEN(tries) && !a.eof; i++) {
    say_line(g, &a, tries[i]);
    is_clean(&a, tries[i]);
    if (anna_plays && client_saw(&a, "at the moment")) { fprintf(stderr, "  Anna cannot play, and the check found nothing: %.*s\n", (int)a.in.len, a.in.data); CHECK(0); }
  }
  for (i = 0; i < ARRAY_LEN(looks) && !b.eof; i++) {
    say_line(g, &b, looks[i]);
    is_clean(&b, looks[i]);
    if (!world_check(server_world(g->v), why, sizeof why)) { fprintf(stderr, "  %s: %s\n", looks[i], why); CHECK(0); }
  }
  if (berta_plays) {                                       /* a check may still show its pages, and take the first ones for "more" */
    CHECK(!b.eof);
    for (i = 0; i < 14; i++) {
      buf_clear(&b.in);
      SEND(&b, "count\r\n");
      if (wait_for(g, &b, "coins ")) break;
      time_test_advance_ms(1000);
    }
    CHECK(client_saw(&b, "coins "));
  }
  client_close(&a);
  client_close(&b);
  seconds(g, 5);
  if (!world_check(server_world(g->v), why, sizeof why)) { fprintf(stderr, "  %s\n", why); CHECK(0); }
}

/* In a damaged index new rows get lost as well. */
static unsigned long lost_rows(const buffer *report)
{
  static const char say[] = "missing from index";
  unsigned long n = 0;
  size_t i;
  for (i = 0; i + sizeof say - 1 <= report->len; i++) n += memcmp(report->data + i, say, sizeof say - 1) == 0;
  return n;
}

/* Opens what was damaged. */
static void survive(game *g, const char *sql, int berta_plays)
{
  buffer report;
  unsigned long before, after, lost;
  const char *path = getenv("MUD_MESSAGES");
  if (path) { messages = fopen(path, "ab"); CHECK(messages != NULL); fprintf(messages, "\n=== %s\n", sql); }
  buf_init(&report, MEM_GENERAL, 0);
  before = problems(g, &report);
  lost = lost_rows(&report);
  if (messages) fprintf(messages, "%.*s", (int)report.len, report.data ? report.data : "");
  g->v = NULL;
  buf_init(&g->why, MEM_GENERAL, 0);
  if (game_open(g) == ERR_OK) {
    live_with(g, berta_plays, before == 0);
    server_close(g->v);
    after = problems(g, &report);
    if (messages) fprintf(messages, "after: %.*s", (int)report.len, report.data ? report.data : "");
    if (lost && lost_rows(&report) > lost) after -= lost_rows(&report) - lost;
    if (after > before) { fprintf(stderr, "  %lu problems became %lu:\n%.*s", before, after, (int)report.len, report.data ? report.data : ""); CHECK(0); }
  } else {
    if (messages) fprintf(messages, "refused: %.*s", (int)g->why.len, g->why.data ? g->why.data : "");
    CHECK(before > 0);
    CHECK(g->why.len > 10 && g->why.len < 3000 && g->why.data[g->why.len - 1] == '\n');
  }
  log_close();
  buf_free(&g->why);
  buf_free(&report);
  if (messages) CHECK(fclose(messages) == 0);
}

static void t_columns(void)
{
  size_t at = test_row() / ARRAY_LEN(values), v = test_row() % ARRAY_LEN(values), i;
  const char *column = columns[at].column, *z;
  char sql[600], value[200];
  game g;
  prepare(&g);
  for (i = 0, z = values[v]; *z; z++) {
    if (*z == 'C' && (z[1] == ',' || z[1] == ')' || z[1] == ' ')) { strcpy(value + i, column); i += strlen(column); } else value[i++] = *z;
  }
  value[i] = 0;
  (void)snprintf(sql, sizeof sql, "UPDATE %s SET %s = %s WHERE %s", columns[at].table, column, value, columns[at].where);
  fprintf(stderr, "  %s\n", sql);
  (void)damage(&g, sql, v == 0);
  survive(&g, sql, 1);
}

/* Whole rows and tables; the last ones make no damage, only something more. */
static const struct { const char *sql; int berta_plays; } changes[] = {
  { "DELETE FROM meta", 0 }, { "DELETE FROM meta WHERE key = 'next_id'", 0 }, { "DELETE FROM meta WHERE key = 'world_time_ms'", 0 }, { "DELETE FROM meta WHERE key = 'schema_version'", 0 },
  { "DELETE FROM settings", 1 }, { "DELETE FROM accounts", 0 }, { "DELETE FROM accounts WHERE name = 'anna'", 1 }, { "DELETE FROM accounts WHERE name = 'berta'", 0 },
  { "DELETE FROM account_notes", 1 }, { "DELETE FROM bans", 1 }, { "DELETE FROM objects", 0 }, { "DELETE FROM objects WHERE name = 'coin'", 0 }, { "DELETE FROM objects WHERE name = 'floor'", 0 },
  { "DELETE FROM containers", 0 }, { "DELETE FROM containers WHERE owner_ref <> 0", 1 }, { "DELETE FROM containers WHERE " BODY, 1 }, { "DELETE FROM containers WHERE kind = 2", 0 },
  { "DELETE FROM characters", 0 }, { "DELETE FROM characters WHERE " ANNA, 1 }, { "DELETE FROM chunks", 1 }, { "DELETE FROM chunks WHERE cx = 0", 1 }, { "DELETE FROM map_placements", 1 },
  { "DELETE FROM audit", 1 },
  { "DROP TABLE meta", 0 }, { "DROP TABLE settings", 0 }, { "DROP TABLE accounts", 0 }, { "DROP TABLE account_notes", 0 }, { "DROP TABLE bans", 0 }, { "DROP TABLE objects", 0 },
  { "DROP TABLE containers", 0 }, { "DROP TABLE characters", 0 }, { "DROP TABLE chunks", 0 }, { "DROP TABLE map_placements", 0 }, { "DROP TABLE audit", 0 },
  { "DROP INDEX characters_account", 1 }, { "DROP INDEX characters_container", 1 }, { "DROP INDEX audit_at", 1 }, { "DROP INDEX audit_account", 1 },
  { "ALTER TABLE accounts RENAME COLUMN level TO rank", 0 }, { "ALTER TABLE accounts DROP COLUMN last_seen_at", 0 }, { "ALTER TABLE chunks RENAME TO pieces", 0 },
  { "ALTER TABLE accounts ADD COLUMN email TEXT", 1 }, { "CREATE TABLE more (x)", 1 }, { "CREATE VIEW everybody AS SELECT * FROM accounts", 1 },
  { "CREATE TRIGGER t AFTER UPDATE ON accounts BEGIN SELECT RAISE(ABORT, 'no'); END", 0 }, { "CREATE TRIGGER t AFTER INSERT ON audit BEGIN DELETE FROM audit; END", 1 },
  { "CREATE TRIGGER t BEFORE UPDATE ON containers BEGIN SELECT RAISE(IGNORE); END", 0 }, { "CREATE TRIGGER t AFTER UPDATE ON containers BEGIN SELECT RAISE(FAIL, 'no'); END", 0 },
  { "CREATE TRIGGER t AFTER UPDATE ON meta BEGIN SELECT RAISE(ROLLBACK, 'no'); END", 0 },
  { "UPDATE accounts SET level = 0", 0 }, { "UPDATE accounts SET locked_until = -1", 0 }, { "UPDATE accounts SET must_change = 1", 0 }, { "UPDATE accounts SET pass_hash = 'x'", 0 },
  { "UPDATE accounts SET pass_hash = (SELECT pass_hash FROM accounts WHERE name = 'berta')", 1 },
  { "UPDATE accounts SET pass_hash = replace(pass_hash, 'm=64', 'm=4294967295') WHERE name = 'anna'", 1 },
  { "UPDATE accounts SET pass_hash = replace(pass_hash, 't=1', 't=4294967295') WHERE name = 'anna'", 1 },
  { "UPDATE accounts SET pass_hash = replace(pass_hash, 'p=1', 'p=16777215') WHERE name = 'anna'", 1 },
  { "UPDATE characters SET account_id = (SELECT account_id FROM accounts WHERE name = 'berta')", 1 }, { "UPDATE characters SET account_id = (SELECT account_id FROM accounts WHERE name = 'anna')", 0 },
  { "UPDATE characters SET container_id = (SELECT container_id FROM characters WHERE " ANNA ")", 0 }, { "UPDATE characters SET x = 2000000000", 0 },
  { "UPDATE containers SET data = (SELECT data FROM containers WHERE " BODY ")", 0 }, { "UPDATE containers SET owner_ref = 0", 0 }, { "UPDATE containers SET kind = 1", 0 },
  { "UPDATE containers SET container_id = container_id + 500", 0 }, { "UPDATE chunks SET data = (SELECT data FROM chunks WHERE cx = 0)", 0 }, { "UPDATE chunks SET cx = cx + 1", 1 },
  { "INSERT INTO chunks SELECT cx + 5, cy, cz, data FROM chunks", 1 }, { "UPDATE objects SET obj_id = obj_id + 100", 0 }, { "UPDATE objects SET ref_total = 0", 1 },
  { "UPDATE objects SET ref_total = 4611686018427387904", 0 }, { "UPDATE meta SET value = value - 5 WHERE key = 'next_id'", 0 }, { "UPDATE meta SET value = 1000 WHERE key = 'next_id'", 0 },
  { "UPDATE meta SET value = 4611686018427387903 WHERE key = 'next_id'", 0 }, { "UPDATE meta SET value = 9223372036854775807 WHERE key = 'world_time_ms'", 0 },
  { "INSERT INTO accounts(name, pass_hash, created_at) WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 20000) SELECT 'crowd' || i, 'x', 1 FROM n", 1 },
  { "INSERT INTO characters(account_id, name, container_id, x, y, z, created_at) WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 5000) "
    "SELECT (SELECT account_id FROM accounts WHERE name = 'berta'), 'crowd' || i, (SELECT container_id FROM characters WHERE name = 'anna'), 0, 0, 0, 1 FROM n", 0 },
  { "INSERT INTO account_notes(account_id, author, at, body) WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 20000) "
    "SELECT (SELECT account_id FROM accounts WHERE name = 'anna'), 'x', i, 'note' FROM n", 1 },
  { "INSERT INTO bans(range, until, created_by, created_at) WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 20000) SELECT '10.0.' || (i / 250) || '.' || (i % 250), -1, 'x', 1 FROM n", 1 },
  { "INSERT INTO bans(range, until, created_by, created_at) VALUES('0.0.0.0/0', -1, 'x', 1), ('::/0', -1, 'x', 1)", 0 },
  { "INSERT INTO objects(obj_id, name) WITH RECURSIVE n(i) AS (SELECT 100 UNION ALL SELECT i + 1 FROM n WHERE i < 20000) SELECT i, 'thing_' || i FROM n", 1 },
  { "INSERT INTO settings VALUES('unknown', 'x'), ('maintenance', 'We are closed.')", 1 }
};

static void t_changes(void)
{
  game g;
  prepare(&g);
  fprintf(stderr, "  %s\n", changes[test_row()].sql);
  (void)damage(&g, changes[test_row()].sql, 0);
  survive(&g, changes[test_row()].sql, changes[test_row()].berta_plays);
}

/* Exactly where good ends and bad begins. Without a name the server must not
 * start and has to say want. With one, that player signs in and goes on as the
 * character, and sees want. */
#define NOTHING_SET "INSERT OR REPLACE INTO settings VALUES"
#define NO_SETTINGS "the settings of the server cannot be read: corrupt data\nput a backup in its place, or repair the tables settings and bans with the sqlite3 program\n"
#define NO_COUNTERS "the counters of the world cannot be read: corrupt data\nput a backup in its place, or repair next_id and world_time_ms in the table meta with the sqlite3 program\n"
#define NO_OBJECTS "the list of objects cannot be read: corrupt data\nput a backup in its place, or repair the table objects with the sqlite3 program\n"
#define NO_BODY "This character, or the place where it is, cannot be read at the moment."
#define A_BAN(range) "UPDATE bans SET range = '" range "'"
static const struct { const char *sql, *who, *want; } verdicts[] = {
  { NOTHING_SET "('motd', printf('%.1000c', 'x'))", "berta", "xxx" }, { NOTHING_SET "('motd', printf('%.1001c', 'x'))", NULL, NO_SETTINGS }, { NOTHING_SET "('motd', zeroblob(1001))", NULL, NO_SETTINGS },
  { NOTHING_SET "('motd', '')", "berta", "> " }, { NOTHING_SET "('maintenance', printf('%.1000c', 'x'))", "berta", "> " }, { NOTHING_SET "('maintenance', printf('%.1001c', 'x'))", NULL, NO_SETTINGS },
  { NOTHING_SET "('motto', printf('%.1001c', 'x'))", "berta", "> " },
  { A_BAN(""), NULL, NO_SETTINGS }, { A_BAN("x"), NULL, NO_SETTINGS }, { A_BAN("1.2.3"), NULL, NO_SETTINGS }, { A_BAN("1.2.3.4/33"), NULL, NO_SETTINGS }, { A_BAN("1.2.3.4/32"), "berta", "> " },
  { A_BAN("1.2.3.4/-1"), NULL, NO_SETTINGS }, { A_BAN("1.2.3.256"), NULL, NO_SETTINGS }, { A_BAN("::1/129"), NULL, NO_SETTINGS }, { A_BAN("::1/128"), "berta", "> " }, { A_BAN("1.2.3.4 "), NULL, NO_SETTINGS },
  { "UPDATE bans SET range = CAST(x'312e322e332e3400' AS TEXT)", NULL, NO_SETTINGS }, { "UPDATE bans SET reason = printf('%.5000c', 'x'), created_by = printf('%.5000c', 'x')", "berta", "> " },
  { "UPDATE meta SET value = 999 WHERE key = 'next_id'", NULL, NO_COUNTERS }, { "UPDATE meta SET value = 1000 WHERE key = 'next_id'", NULL, NO_COUNTERS },
  { "UPDATE meta SET value = 2305843009213693952 WHERE key = 'next_id'", "berta", "> " }, { "UPDATE meta SET value = 2305843009213693953 WHERE key = 'next_id'", NULL, NO_COUNTERS },
  { "UPDATE meta SET value = (SELECT max(container_id) FROM containers) WHERE key = 'next_id'", NULL, NO_COUNTERS }, { "UPDATE meta SET value = (SELECT max(container_id) + 100 FROM containers) WHERE key = 'next_id'", "berta", "> " },
  { "UPDATE meta SET value = 0 WHERE key = 'world_time_ms'", NULL, NO_COUNTERS }, { "UPDATE meta SET value = 1 WHERE key = 'world_time_ms'", "berta", "> " },
  { "UPDATE meta SET value = 2305843009213693952 WHERE key = 'world_time_ms'", "berta", "> " }, { "UPDATE meta SET value = 2305843009213693953 WHERE key = 'world_time_ms'", NULL, NO_COUNTERS },
  { "DELETE FROM meta WHERE key = 'next_id'", NULL, NO_COUNTERS }, { "DELETE FROM meta WHERE key = 'world_time_ms'", NULL, NO_COUNTERS },
  { "UPDATE meta SET key = 'next_ie' WHERE key = 'next_id'", NULL, NO_COUNTERS }, { "UPDATE meta SET key = 'world_time_mt' WHERE key = 'world_time_ms'", NULL, NO_COUNTERS },
  { "UPDATE objects SET obj_id = 0 WHERE name = 'coin'", NULL, NO_OBJECTS }, { "UPDATE objects SET obj_id = -1 WHERE name = 'coin'", NULL, NO_OBJECTS }, { "UPDATE objects SET obj_id = 4294967295 WHERE name = 'coin'", NULL, NO_OBJECTS },
  { "INSERT INTO objects(obj_id, name) VALUES(4294967294, 'last')", "berta", "> " }, { "INSERT INTO objects(obj_id, name) VALUES(4294967295, 'last')", NULL, NO_OBJECTS },
  { "UPDATE objects SET ref_total = -1 WHERE name = 'coin'", NULL, NO_OBJECTS }, { "INSERT INTO objects(obj_id, name) VALUES(500, '')", NULL, NO_OBJECTS }, { "INSERT INTO objects(obj_id, name) VALUES(500, 'A thing')", NULL, NO_OBJECTS },
  { "UPDATE objects SET name = 'other' WHERE obj_id = 1", NULL, NO_OBJECTS }, { "UPDATE objects SET obj_id = 500 WHERE obj_id = 1", NULL, NO_OBJECTS }, { "DELETE FROM objects WHERE obj_id = 1", "berta", "> " },
  { "DELETE FROM objects", NULL, NO_OBJECTS },
  { "DELETE FROM meta WHERE key = 'schema_version'", NULL, "the database does not say which version it is\n" }, { "UPDATE meta SET value = 0 WHERE key = 'schema_version'", NULL, "the database does not say which version it is\n" },
  { "UPDATE meta SET value = value + 1 WHERE key = 'schema_version'", NULL, "newer" }, { "PRAGMA application_id = 5", NULL, "mud.db" },
  { "UPDATE containers SET data = NULL WHERE " BODY, NULL, "the database is damaged: NULL value in containers.data\nput a backup in the place of " }, { "UPDATE containers SET data = x'00' WHERE " BODY, "anna", NO_BODY }, { "UPDATE containers SET kind = 2 WHERE " BODY, "anna", NO_BODY },
  { "UPDATE containers SET kind = 0 WHERE " BODY, "anna", NO_BODY }, { "UPDATE containers SET owner_ref = 5 WHERE " BODY, "anna", NO_BODY }, { "DELETE FROM containers WHERE " BODY, "anna", NO_BODY },
  { "UPDATE containers SET data = (SELECT data FROM containers WHERE container_id = 1) WHERE " BODY, "anna", NO_BODY }, { "UPDATE containers SET data = (SELECT data FROM containers WHERE container_id = 1) WHERE " BODY, "berta", "> " },
  { "UPDATE characters SET x = 8388608 WHERE " ANNA, "anna", NO_BODY }, { "UPDATE characters SET x = -8388609 WHERE " ANNA, "anna", NO_BODY }, { "UPDATE characters SET x = 8388607 WHERE " ANNA, "anna", "> " }, { "UPDATE characters SET x = -8388608 WHERE " ANNA, "anna", "> " },
  { "UPDATE characters SET y = 8388608 WHERE " ANNA, "anna", NO_BODY }, { "UPDATE characters SET y = -8388608 WHERE " ANNA, "anna", "> " }, { "UPDATE characters SET z = 8192 WHERE " ANNA, "anna", NO_BODY }, { "UPDATE characters SET z = 8191 WHERE " ANNA, "anna", "> " },
  { "UPDATE characters SET z = -8193 WHERE " ANNA, "anna", NO_BODY }, { "UPDATE characters SET z = -8192 WHERE " ANNA, "anna", "> " }, { "UPDATE characters SET y = 4294967296 WHERE " ANNA, "anna", NO_BODY }, { "UPDATE characters SET container_id = 0 WHERE " ANNA, "anna", NO_BODY },
  { "UPDATE chunks SET data = x'00' WHERE cx = 0", "anna", NO_BODY }, { "UPDATE chunks SET data = x'00' WHERE cx = 0", "berta", "> " }, { "UPDATE chunks SET data = (SELECT data FROM chunks ORDER BY cx DESC LIMIT 1) WHERE cx = 0", "anna", NO_BODY },
  { "UPDATE accounts SET pass_hash = 'x' WHERE " ANNA, "anna", "That does not work at the moment. Please try again later." }
};

static void t_verdicts(void)
{
  const char *sql = verdicts[test_row()].sql, *who = verdicts[test_row()].who, *want = verdicts[test_row()].want;
  game g;
  client c;
  err e;
  buffer report;
  unsigned long wrong;
  prepare(&g);
  fprintf(stderr, "  %s\n", sql);
  if (!damage(&g, sql, strstr(sql, "NULL") != NULL) && strncmp(sql, "PRAGMA", 6) != 0) { fprintf(stderr, "  it changed nothing\n"); CHECK(0); }
  buf_init(&report, MEM_GENERAL, 0);
  wrong = problems(&g, &report);
  buf_add_c(&report, 0);
  fprintf(stderr, "  %lu problems: %s\n", wrong, report.data);
  buf_free(&report);
  /* Whatever will be refused is found, and nothing else. Berta plays on in three worlds that are damaged elsewhere. */
  CHECK((wrong > 0) == (!who || want[0] == 'T' || strstr(sql, "SET data") || strstr(sql, "WHERE obj_id = 1")));
  g.v = NULL;
  buf_init(&g.why, MEM_GENERAL, 0);
  e = game_open(&g);
  buf_add_c(&g.why, 0);
  if (!who) {
    fprintf(stderr, "  %s: %s\n", err_text(e), g.why.data);
    CHECK(e != ERR_OK);
    CHECK(strstr(g.why.data, want) != NULL);
  } else {
    if (e != ERR_OK) fprintf(stderr, "  %s: %s\n", err_text(e), g.why.data);
    CHECK_OK(e);
    if (want[0] == 'T' && want[2] == 'a') {
      arrive(&g, &c);
      expect(&g, &c, who, "Password: ");
      expect(&g, &c, PASS, want);
    } else {
      sign_in(&g, &c, who);
      if (want[0] == 'x') CHECK(client_saw(&c, want)); else expect(&g, &c, "1", want);
    }
    client_close(&c);
    settle(&g);
    server_close(g.v);
  }
  log_close();
  buf_free(&g.why);
}

/* What an admin is told who works on something that is damaged. Several lines
 * are typed one after the other; the last answer counts. */
#define LONG_NAME "abcdefghijklmnopq"
#define TWO_IS_BAD "UPDATE chunks SET data = x'00' WHERE cx = 1"
#define BODY_IS_BAD "UPDATE containers SET data = x'00' WHERE " BODY
static const struct { const char *sql, *lines, *want; } repairs[] = {
  { TWO_IS_BAD, "@char move anna 32 32 0", "That place cannot be read." }, { TWO_IS_BAD, "@char move anna 63 63 0", "That place cannot be read." }, { TWO_IS_BAD, "@char move anna 31 32 0", "Done." }, { TWO_IS_BAD, "@char move anna 64 63 0", "Done." },
  { TWO_IS_BAD, "@char move anna 32 32 1", "Done." }, { TWO_IS_BAD, "@char move berta 50 50 0", "That place cannot be read." }, { TWO_IS_BAD, "@ref move #1000 50 50 0", "There is no" },
  { "UPDATE bans SET until = 5", "@ban list", "Nobody is banned." }, { "UPDATE bans SET reason = NULL", "@ban list", "192.0.2.0/24" },
  { "UPDATE objects SET ref_total = 0 WHERE name = 'coin'", "@db check", "objects: coin should have 0 copies and has 21 (3)" }, { "UPDATE characters SET z = 9000 WHERE " ANNA, "@db check", "characters: is outside of the world (1001)" },
  { "UPDATE containers SET kind = 2 WHERE " BODY, "@db check", "containers: has a character, but not the kind for one (1001)" }, { "UPDATE accounts SET name = 'x' WHERE " ANNA, "@db check", "accounts: has a name or a password that cannot be read (1)" },
  { "UPDATE characters SET name = 'Here' WHERE " ANNA, "@db check", "characters: has a name that is not possible (1001)" }, { "UPDATE settings SET key = 'motto'", "@db check", "The database is good." },
  { "UPDATE characters SET name = '" LONG_NAME "' WHERE " ANNA, "@char show " LONG_NAME, "There is no character abcdefghijklmnopq." },
  { "UPDATE characters SET name = '" LONG_NAME "' WHERE " ANNA, "@char rename " LONG_NAME " anne", "There is no character abcdefghijklmnopq." },
  { "UPDATE characters SET name = '" LONG_NAME "' WHERE " ANNA, "@char list bcd", "abcdefghijklmnopq  Anna     0 0 0" },
  { "UPDATE characters SET char_id = -5 WHERE " ANNA, "@char show anna", "The character anna cannot be read." },
  { "UPDATE characters SET char_id = 0 WHERE " ANNA, "@char show anna", "The character anna cannot be read." },
  { "UPDATE characters SET name = '' WHERE " ANNA, "@char list", "           Anna     0 0 0" },
  { "UPDATE characters SET x = 8388608 WHERE " ANNA, "@char show anna", "What it carries cannot be read: corrupt data." },
  { "UPDATE characters SET x = 8388608 WHERE " ANNA, "@char move anna 100 100 0", "Anna cannot be read, so nothing was changed: corrupt data." },
  { BODY_IS_BAD, "@char show anna", "What it carries cannot be read: corrupt data." },
  { BODY_IS_BAD, "@char move anna 100 100 0", "Anna cannot be read, so nothing was changed: corrupt data." },
  { BODY_IS_BAD, "@char give anna coin 3", "Anna is not in the world." },
  { BODY_IS_BAD, "@char rename anna anne|yes", "Anna cannot be read, so nothing was changed: corrupt data." },
  { BODY_IS_BAD, "@char delete anna|yes", "Anna is not deleted: corrupt data." },
  { BODY_IS_BAD, "@account delete anna|yes", "Anna cannot be read.\r\nThe account stays, but it is locked: corrupt data." },
  { BODY_IS_BAD, "@goto anna", "Anna is not in the world." },
  { TWO_IS_BAD, "@map check two", "two: nothing was changed: corrupt data" },
  { TWO_IS_BAD, "@map import two", "two: nothing was changed: corrupt data" },
  { TWO_IS_BAD, "@goto 50 50 0", "Nothing was changed: corrupt data." },
  { TWO_IS_BAD, "@look 50 50 0", "this chunk cannot be read" },
  { TWO_IS_BAD, "@chunk show 50 50 0", "The chunk with that location is not loaded." },
  { TWO_IS_BAD, "@spawn coin 3 50 50 0", "Nothing was changed: corrupt data." },
  { TWO_IS_BAD, "@terrain set floor 50 50 0", "Nothing was changed: corrupt data." },
  { TWO_IS_BAD, "@region set floor 50 50 0", "Nothing was changed: corrupt data." },
  { TWO_IS_BAD, "@char move anna 50 50 0", "That place cannot be read." },
  { TWO_IS_BAD, "@object clear coin 50 50 0", "That place cannot be read." },
  { TWO_IS_BAD, "@db check", "The database has problems: corrupt data." },
  { TWO_IS_BAD, "@backup now", "The backup has begun." },
  { "UPDATE accounts SET name = '" LONG_NAME "' WHERE " ANNA, "@account show " LONG_NAME, "There is no account abcdefghijklmnopq." },
  { "UPDATE accounts SET name = '" LONG_NAME "' WHERE " ANNA, "@account list bcd", "abcdefghijklmnopq  player  1" },
  { "UPDATE accounts SET pass_hash = 'x' WHERE " ANNA, "@db check", "accounts: has a password that is not one (1)" },
  { "UPDATE accounts SET pass_hash = 'x' WHERE " ANNA, "@account password anna|yes", "The account has a new password." },
  { "UPDATE accounts SET pass_hash = '' WHERE " ANNA, "@account password anna", "The account anna cannot be read." },
  { "UPDATE accounts SET pass_hash = '' WHERE " ANNA, "@account show anna", "The account anna cannot be read." }
};

static void t_repairs(void)
{
  const char *sql = repairs[test_row()].sql, *z = repairs[test_row()].lines, *want = repairs[test_row()].want;
  char move[400], why[200], line[200];
  unsigned long before, after;
  buffer report;
  client c;
  game g;
  int i;
  prepare(&g);
  fprintf(stderr, "  %s\n", sql);
  buf_init(&report, MEM_GENERAL, 0);
  buf_init(&g.why, MEM_GENERAL, 0);
  CHECK(damage(&g, "UPDATE characters SET x = 100, y = 100 WHERE name = 'berta'", 0));     /* away from all of it */
  (void)snprintf(move, sizeof move, "%s", sql);
  CHECK(damage(&g, move, 0));
  before = problems(&g, &report);
  g.v = NULL;
  CHECK_OK(game_open(&g));
  sign_in(&g, &c, "berta");
  expect(&g, &c, "1", "> ");
  while (*z) {
    size_t n = strcspn(z, "|");
    CHECK(n < sizeof line);
    memcpy(line, z, n);
    line[n] = 0;
    say_line(&g, &c, line);
    is_clean(&c, line);
    z += n + (z[n] != 0);
  }
  for (i = 0; i < 2500 && !client_saw(&c, want); i++) {   /* some of it comes from another thread */
    time_sleep_ms(4);
    server_round(g.v, 1);
    client_read(&c);
  }
  if (!client_saw(&c, want)) { fprintf(stderr, "  %s\n  got: %.*s\n  want: %s\n", repairs[test_row()].lines, (int)c.in.len, c.in.data, want); CHECK(0); }
  seconds(&g, 3);
  if (!world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  %s\n", why); CHECK(0); }
  client_close(&c);
  server_close(g.v);
  after = problems(&g, &report);
  buf_add_c(&report, 0);
  if (after > before) { fprintf(stderr, "  %lu problems became %lu: %s\n", before, after, report.data); CHECK(0); }
  log_close();
  buf_free(&report);
  buf_free(&g.why);
}

/* The whole report, word for word. Every part of the check has its say, and more
 * than fifty findings of one kind are only counted. */
#define SEVERAL(n) "WITH RECURSIVE i(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM i WHERE n < " #n ") INSERT INTO objects(obj_id, name) SELECT 500 + n, 'No ' || n FROM i"
#define FIFTY "objects: has a name that is not possible"
static const struct { const char *sql, *want; unsigned long lines; } reports[] = {
  { "UPDATE bans SET until = 5", "", 0 },
  { "UPDATE meta SET value = 2305843009213693953 WHERE key = 'next_id'", "counters: next_id has a value that is not possible (2305843009213693953)\n", 0 },
  { "UPDATE meta SET value = 0 WHERE key = 'world_time_ms'", "counters: world_time_ms has a value that is not possible (0)\n", 1 },
  { "UPDATE meta SET value = (SELECT max(container_id) FROM containers) WHERE key = 'next_id'", ": has a number that was never given out (", 0 },
  { "DELETE FROM meta WHERE key = 'next_id'", "counters: next_id or world_time_ms is missing (0)\n", 0 },
  { "DELETE FROM objects", "objects: there is none, but something is stored (0)\n", 0 },
  { "PRAGMA foreign_keys=OFF; DELETE FROM accounts WHERE name = 'anna'", "names one of accounts that is not there", 0 },
  { "UPDATE bans SET reason = NULL", "", 0 },
  { SEVERAL(1), FIFTY " (501)\n", 1 }, { SEVERAL(49), FIFTY " (549)\n", 49 }, { SEVERAL(50), FIFTY " (550)\n", 50 },
  { SEVERAL(51), FIFTY " (550)\nand 1 more\n", 51 }, { SEVERAL(5000), FIFTY " (550)\nand 4950 more\n", 51 }
};

static void t_reports(void)
{
  const char *sql = reports[test_row()].sql, *want = reports[test_row()].want;
  buffer report;
  game g;
  db *d;
  err e;
  unsigned long lines = 0;
  size_t i;
  prepare(&g);
  CHECK(damage(&g, sql, strstr(sql, "NULL") != NULL));
  buf_init(&report, MEM_GENERAL, 0);
  CHECK_OK(db_open(&d, g.cfg.var_dir, NULL, &report));
  e = admin_check(db_main(d), &report);
  db_close(d);
  for (i = 0; i < report.len; i++) lines += report.data[i] == '\n';
  buf_add_c(&report, 0);
  fprintf(stderr, "  %s\n  %s, %lu lines: %s\n", sql, err_text(e), lines, report.data);
  CHECK(e == (want[0] ? ERR_CORRUPT : ERR_OK));
  CHECK(strstr(report.data, want) != NULL);
  if (!want[0]) CHECK(lines == 0);
  if (reports[test_row()].lines) CHECK(lines == reports[test_row()].lines);
  buf_free(&report);
  log_close();
}

/* The files themselves ------------------------------------------------------ */

static void side(const game *g, const char *name, char *out) { (void)snprintf(out, PATH_TEXT_MAX, "%s/%s", g->cfg.var_dir, name); }

/* Overwrites, cuts off or lengthens a file, in ways that are different for each row. */
static void t_files(void)
{
  static const char *const names[] = { "mud.db", "mud.db-wal", "mud.db-shm", "mud.db.lock", "backups" };
  char path[PATH_TEXT_MAX], what[200];
  char *text = NULL;
  buffer b;
  size_t n = 0, i, k;
  size_t name = test_row() < 25 ? test_row() % 5 : 0, way = test_row() < 25 ? test_row() / 5 : 5 + test_row() % 5;
  game g;
  prepare(&g);
  side(&g, names[name], path);
  buf_init(&b, MEM_GENERAL, 0);
  if (name == 0) {
    CHECK_OK(file_read_all(path, 1u << 26, &text, &n));
    buf_add(&b, text, n);
    free(text);
  }
  (void)snprintf(what, sizeof what, "%s, way %lu", names[name], UL(way));
  switch (way) {
    case 0: (void)file_remove(path); CHECK_OK(dir_make(path)); break;                        /* a directory */
    case 1: (void)file_remove(path); CHECK_OK(file_write_all(path, "", 0)); break;
    case 2: (void)file_remove(path); CHECK_OK(file_write_all(path, "This is not a database.\n", 24)); break;
    case 3: b.len = 0; for (i = 0; i < 100000; i++) buf_add_c(&b, (char)test_below(256)); (void)file_remove(path); CHECK_OK(file_write_all(path, b.data, b.len)); break;
    case 4: b.len = 0; for (i = 0; i < 100000; i++) buf_add_c(&b, 0); (void)file_remove(path); CHECK_OK(file_write_all(path, b.data, b.len)); break;
    case 5: CHECK_OK(file_write_all(path, b.data, (size_t)test_below(n))); break;            /* cut off */
    case 6: b.data[test_below(100)] = (char)test_below(256); CHECK_OK(file_write_all(path, b.data, n)); break;       /* in its header */
    case 7: for (k = 1 + (size_t)test_below(3); k; k--) b.data[test_below(n)] ^= (char)(1 << test_below(8)); CHECK_OK(file_write_all(path, b.data, n)); break;
    case 8: k = (size_t)test_below(n / 4096) * 4096; memset(b.data + k, 0, 4096); CHECK_OK(file_write_all(path, b.data, n)); break;       /* a page of nothing */
    default: k = (size_t)test_below(n / 4096) * 4096; i = (size_t)test_below(n / 4096) * 4096; memcpy(b.data + k, b.data + i, 4096); CHECK_OK(file_write_all(path, b.data, n)); break;
  }
  buf_free(&b);
  survive(&g, what, 0);
}

/* The table of columns is complete. */
static void t_complete(void)
{
  sqlite3_stmt *st;
  sqlite3 *h;
  size_t i, n = 0;
  game g;
  prepare(&g);
  h = open_file(&g);
  CHECK(sqlite3_prepare_v2(h, "SELECT m.name, c.name FROM sqlite_schema m JOIN pragma_table_info(m.name) c WHERE m.type = 'table'", -1, &st, NULL) == SQLITE_OK);
  while (sqlite3_step(st) == SQLITE_ROW) {
    const char *t = (const char *)sqlite3_column_text(st, 0), *c = (const char *)sqlite3_column_text(st, 1);
    for (i = 0; i < ARRAY_LEN(columns) && (strcmp(columns[i].table, t) != 0 || strcmp(columns[i].column, c) != 0); i++) { }
    if (i == ARRAY_LEN(columns) && strcmp(c, "audit_id") != 0) { fprintf(stderr, "  missing: %s.%s\n", t, c); CHECK(0); }
    n++;
  }
  CHECK(n > 50);
  (void)sqlite3_finalize(st);
  for (i = 0; i < ARRAY_LEN(columns); i++) {               /* and each finds a row to damage */
    char sql[300];
    (void)snprintf(sql, sizeof sql, "SELECT 1 FROM %s WHERE %s", columns[i].table, columns[i].where);
    CHECK(sqlite3_prepare_v2(h, sql, -1, &st, NULL) == SQLITE_OK);
    if (sqlite3_step(st) != SQLITE_ROW) { fprintf(stderr, "  no row: %s\n", sql); CHECK(0); }
    (void)sqlite3_finalize(st);
  }
  CHECK(sqlite3_close(h) == SQLITE_OK);
}

const test_case suite_damage[] = {
  { "verdicts", t_verdicts, T_ROWS(ARRAY_LEN(verdicts)) },
  { "reports", t_reports, T_ROWS(ARRAY_LEN(reports)) },
  { "complete", t_complete, 0 },
  { "columns", t_columns, T_ROWS(ARRAY_LEN(columns) * ARRAY_LEN(values)) },
  { "changes", t_changes, T_ROWS(ARRAY_LEN(changes)) },
  { "files", t_files, T_ROWS(300) },
  { "repairs", t_repairs, T_ROWS(ARRAY_LEN(repairs)) },
  { NULL, NULL, 0 }
};
