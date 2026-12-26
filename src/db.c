/* SPDX-License-Identifier: GPL-2.0-only */
#include "db.h"

#include <stdio.h>
#include <string.h>

#include "sqlite3.h"

#include "fault.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "queue.h"

#define APPLICATION_ID 0x4d554453              /* MUDS */
#define JOBS_MAX 64u
#define WARM_MAX 256u

struct db_conn { sqlite3 *h; sqlite3_stmt *read[DB_READS]; sqlite3_stmt *write[DB_WRITES]; };

struct db {
  char path[PATH_TEXT_MAX];
  int lock_fd;
  db_conn main, writer, loader;
  queue jobs, reads, results;
  int has_queues;
  size_t on_its_way;                           /* sent and not yet back; main thread only */
  thread write_thread, load_thread;
  wake_pipe *wake;
#ifdef BUILD_DEBUG
  volatile int max_pages;
#endif
};

static const char *const read_sql[] = {
#define READ(id, sql) sql,
#include "db_sql.h"
  NULL
};
static const struct { int must; const char *sql; } write_sql[] = {
#define WRITE(id, must, sql) { must, sql },
#include "db_sql.h"
  { 0, NULL }
};

/* Errors ------------------------------------------------------------------- */

static int call(int rc) { return fault_hit(FAULT_DB) ? SQLITE_IOERR : rc; }
/* The call is not made at all when it is chosen to fail. */
#define CALL(x) (fault_hit(FAULT_DB) ? SQLITE_IOERR : (x))

static err err_of(int rc)
{
  switch (rc & 0xff) {
    case SQLITE_OK: case SQLITE_ROW: case SQLITE_DONE: return ERR_OK;
    case SQLITE_NOMEM: return ERR_NOMEM;
    case SQLITE_FULL: return ERR_FULL;
    case SQLITE_BUSY: case SQLITE_LOCKED: return ERR_BUSY;
    case SQLITE_CORRUPT: case SQLITE_NOTADB: return ERR_CORRUPT;
    case SQLITE_CONSTRAINT: return rc == SQLITE_CONSTRAINT_UNIQUE || rc == SQLITE_CONSTRAINT_PRIMARYKEY ? ERR_EXISTS : ERR_DB;
    case SQLITE_IOERR: case SQLITE_CANTOPEN: case SQLITE_READONLY: return ERR_IO;
    default: return ERR_DB;
  }
}

/* The schema --------------------------------------------------------------- */

static const char *const version_1[] = {
  "CREATE TABLE meta (key TEXT PRIMARY KEY, value INTEGER NOT NULL)",
  "CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL)",
  "CREATE TABLE accounts (account_id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE, pass_hash TEXT NOT NULL, "
  "must_change INTEGER NOT NULL DEFAULT 0, level INTEGER NOT NULL DEFAULT 0, locked_until INTEGER NOT NULL DEFAULT 0, "
  "lock_reason TEXT, muted_until INTEGER NOT NULL DEFAULT 0, created_at INTEGER NOT NULL, last_seen_at INTEGER)",
  "CREATE TABLE account_notes (note_id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL REFERENCES accounts(account_id) ON DELETE CASCADE, "
  "author TEXT NOT NULL, at INTEGER NOT NULL, body TEXT NOT NULL)",
  "CREATE TABLE bans (range TEXT PRIMARY KEY, until INTEGER NOT NULL, reason TEXT, created_by TEXT NOT NULL, created_at INTEGER NOT NULL)",
  "CREATE TABLE objects (obj_id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE, ref_total INTEGER NOT NULL DEFAULT 0)",
  "CREATE TABLE containers (container_id INTEGER PRIMARY KEY, kind INTEGER NOT NULL, owner_ref INTEGER NOT NULL DEFAULT 0, "
  "version INTEGER NOT NULL, data BLOB NOT NULL)",
  "CREATE TABLE characters (char_id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL REFERENCES accounts(account_id), "
  "name TEXT NOT NULL UNIQUE COLLATE NOCASE, container_id INTEGER NOT NULL REFERENCES containers(container_id), "
  "x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL, created_at INTEGER NOT NULL, last_played_at INTEGER)",
  "CREATE INDEX characters_account ON characters (account_id)",
  "CREATE INDEX characters_container ON characters (container_id)",
  "CREATE TABLE chunks (cx INTEGER NOT NULL, cy INTEGER NOT NULL, cz INTEGER NOT NULL, data BLOB NOT NULL, PRIMARY KEY (cx, cy, cz)) WITHOUT ROWID",
  "CREATE TABLE map_placements (map TEXT NOT NULL, object TEXT NOT NULL, x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL, "
  "PRIMARY KEY (map, x, y, z, object)) WITHOUT ROWID",
  "CREATE TABLE audit (audit_id INTEGER PRIMARY KEY, at INTEGER NOT NULL, account TEXT, address TEXT, action TEXT NOT NULL, "
  "target TEXT, outcome TEXT NOT NULL)",
  "CREATE INDEX audit_at ON audit (at)",
  "CREATE INDEX audit_account ON audit (account, at)",
  NULL
};

/* steps[n] leads from version n to n + 1. Never change one that was released. */
static const char *const *const steps[] = { version_1 };
#ifdef BUILD_DEBUG
const char *const *db_test_step;
static int newest(void) { return (int)ARRAY_LEN(steps) + (db_test_step != NULL); }
static const char *const *step_from(int version) { return version < (int)ARRAY_LEN(steps) ? steps[version] : db_test_step; }
#else
static int newest(void) { return (int)ARRAY_LEN(steps); }
static const char *const *step_from(int version) { return steps[version]; }
#endif

static int run_sql(sqlite3 *h, const char *sql) { return CALL(sqlite3_exec(h, sql, NULL, NULL, NULL)); }

/* One number, or -1. */
static int64_t ask_number(sqlite3 *h, const char *sql)
{
  sqlite3_stmt *st = NULL;
  int64_t v = -1;
  if (CALL(sqlite3_prepare_v2(h, sql, -1, &st, NULL)) == SQLITE_OK && call(sqlite3_step(st)) == SQLITE_ROW) v = sqlite3_column_int64(st, 0);
  (void)sqlite3_finalize(st);
  return v;
}

static err complain(buffer *why, const char *what, sqlite3 *h, int rc)
{
  buf_addf(why, "%s: %.400s\n", what, h ? sqlite3_errmsg(h) : sqlite3_errstr(rc));
  return err_of(rc) == ERR_OK ? ERR_DB : err_of(rc);
}

/* Connections -------------------------------------------------------------- */

/* On macOS a plain fsync may leave the data in the disk's own memory. Elsewhere this does nothing. */
#define REALLY_SYNC "PRAGMA fullfsync=ON"

/* This one keeps the index of the write-ahead log in the memory of the process.
 * Otherwise it is a file that is mapped, and the server dies when anybody cuts
 * that short. Only this process may use the database anyway. */
#define OURS_ALONE "unix-excl"

static err conn_open(db_conn *c, const char *path, int read_only, buffer *why)
{
  static const char *const pragmas[] = {
    "PRAGMA synchronous=NORMAL", REALLY_SYNC, "PRAGMA foreign_keys=ON", "PRAGMA trusted_schema=OFF", "PRAGMA cell_size_check=ON",
    "PRAGMA temp_store=MEMORY", "PRAGMA cache_size=-8000"
  };
  size_t i;
  int rc = CALL(sqlite3_open_v2(path, &c->h, SQLITE_OPEN_READWRITE | (read_only ? 0 : SQLITE_OPEN_CREATE) | SQLITE_OPEN_NOMUTEX, OURS_ALONE));
  if (rc != SQLITE_OK) return complain(why, "cannot open the database", c->h, rc);
  (void)sqlite3_extended_result_codes(c->h, 1);
  (void)sqlite3_busy_timeout(c->h, 1000);
  for (i = 0; i < ARRAY_LEN(pragmas) && rc == SQLITE_OK; i++) rc = run_sql(c->h, pragmas[i]);
  if (rc == SQLITE_OK && read_only) rc = run_sql(c->h, "PRAGMA query_only=ON");
  return rc == SQLITE_OK ? ERR_OK : complain(why, "cannot set up the database", c->h, rc);
}

static err conn_prepare(db_conn *c, int writing, buffer *why)
{
  int i, rc = SQLITE_OK;
  for (i = 0; i < DB_READS && rc == SQLITE_OK; i++) rc = CALL(sqlite3_prepare_v3(c->h, read_sql[i], -1, SQLITE_PREPARE_PERSISTENT, &c->read[i], NULL));
  for (i = 0; writing && i < DB_WRITES && rc == SQLITE_OK; i++)
    rc = CALL(sqlite3_prepare_v3(c->h, write_sql[i].sql, -1, SQLITE_PREPARE_PERSISTENT, &c->write[i], NULL));
  return rc == SQLITE_OK ? ERR_OK : complain(why, "cannot prepare the database", c->h, rc);
}

static void conn_close(db_conn *c)
{
  int i;
  for (i = 0; i < DB_READS; i++) (void)sqlite3_finalize(c->read[i]);
  for (i = 0; i < DB_WRITES; i++) (void)sqlite3_finalize(c->write[i]);
  (void)sqlite3_close_v2(c->h);
  memset(c, 0, sizeof *c);
}

/* Opening ------------------------------------------------------------------ */

/* The whole database into a new file. */
static err copy_to(sqlite3 *from, const char *path, buffer *why)
{
  sqlite3 *to = NULL;
  sqlite3_backup *b;
  int rc = CALL(sqlite3_open(path, &to));
  if (rc == SQLITE_OK) rc = run_sql(to, REALLY_SYNC);
  if (rc == SQLITE_OK) {
    b = sqlite3_backup_init(to, "main", from, "main");
    rc = b ? CALL(sqlite3_backup_step(b, -1)) : sqlite3_errcode(to);
    if (b) { int end = sqlite3_backup_finish(b); if (rc == SQLITE_DONE) rc = end; }
  }
  if (rc == SQLITE_OK) { (void)sqlite3_close(to); return ERR_OK; }
  (void)complain(why, "cannot write the backup", to, rc);
  (void)sqlite3_close(to);
  (void)file_remove(path);
  return err_of(rc) == ERR_OK ? ERR_DB : err_of(rc);
}

static err migrate(db *d, sqlite3 *h, buffer *why)
{
  char sql[120], path[PATH_TEXT_MAX + 64];
  const char *const *step;
  int rc;
  int64_t tables = ask_number(h, "SELECT count(*) FROM sqlite_schema"), version = 0;
  if (tables < 0) return complain(why, "cannot read the database", h, SQLITE_ERROR);
  if (tables > 0) {
    if (ask_number(h, "PRAGMA application_id") != APPLICATION_ID) { buf_addf(why, "%.600s is not a database of this server\n", d->path); return ERR_DB; }
    version = ask_number(h, "SELECT value FROM meta WHERE key = 'schema_version'");
    if (version < 1) { buf_add_z(why, "the database does not say which version it is\n"); return ERR_CORRUPT; }
  }
  if (version > newest()) {
    buf_addf(why, "the database has version %ld, and this program knows only %d: use a newer program\n", (long)version, newest());
    return ERR_DB;
  }
  if (version == newest()) return ERR_OK;
  if (version > 0) {
    err e;
    (void)snprintf(path, sizeof path, "%s.before-version-%d", d->path, newest());
    (void)file_remove(path);
    e = copy_to(h, path, why);
    if (e != ERR_OK) return e;
    log_info("the database goes from version %ld to %d; %s holds the old one", (long)version, newest(), path);
  }
  rc = run_sql(h, "BEGIN IMMEDIATE");
  for (; version < newest() && rc == SQLITE_OK; version++) for (step = step_from((int)version); *step && rc == SQLITE_OK; step++) rc = run_sql(h, *step);
  (void)snprintf(sql, sizeof sql, "INSERT INTO meta VALUES('schema_version', %d) ON CONFLICT DO UPDATE SET value = excluded.value", newest());
  if (rc == SQLITE_OK) rc = run_sql(h, sql);
  (void)snprintf(sql, sizeof sql, "PRAGMA application_id=%d", APPLICATION_ID);
  if (rc == SQLITE_OK) rc = run_sql(h, sql);
  if (rc == SQLITE_OK) rc = run_sql(h, "COMMIT");
  if (rc == SQLITE_OK) return ERR_OK;
  (void)complain(why, "cannot bring the database up to date", h, rc);
  if (!sqlite3_get_autocommit(h)) (void)sqlite3_exec(h, "ROLLBACK", NULL, NULL, NULL);
  return err_of(rc) == ERR_OK ? ERR_DB : err_of(rc);
}

static err examine(sqlite3 *h, const char *sql, buffer *why)
{
  sqlite3_stmt *st = NULL;
  int rc = CALL(sqlite3_prepare_v2(h, sql, -1, &st, NULL));
  int good = 0;
  while (rc == SQLITE_OK || rc == SQLITE_ROW) {
    const char *z;
    rc = CALL(sqlite3_step(st));
    if (rc != SQLITE_ROW) break;
    z = (const char *)sqlite3_column_text(st, 0);
    if (z && strcmp(z, "ok") == 0) good = 1; else buf_addf(why, "the database is damaged: %.400s\n", z ? z : "");
  }
  if (rc != SQLITE_DONE) (void)complain(why, "the database cannot be checked", h, rc);
  (void)sqlite3_finalize(st);
  if (rc == SQLITE_DONE) return good ? ERR_OK : ERR_CORRUPT;
  return err_of(rc) == ERR_OK ? ERR_DB : err_of(rc);
}

err db_examine(db_conn *c, buffer *report)
{
  err e = examine(c->h, "PRAGMA integrity_check(20)", report), f;
  size_t after = report->len;
  if (e != ERR_OK && e != ERR_CORRUPT) return e;
  /* Rows that name others which are not there: somebody has changed them by hand. */
  f = examine(c->h, "SELECT format('row %d of %s names one of %s that is not there', rowid, \"table\", parent) FROM pragma_foreign_key_check LIMIT 20", report);
  if (f == ERR_CORRUPT && report->len == after) f = ERR_OK;            /* it has no row that says ok */
  return e == ERR_OK ? f : e;
}

#define FINDINGS_MAX 50u

void found_wrong(findings *f, const char *what, uint64_t number)
{
  if (f->wrong++ < FINDINGS_MAX) buf_addf(f->report, "%s: %s (%lu)\n", f->where, what, UL(number));
}

err findings_end(findings *f, err e)
{
  if (f->wrong > FINDINGS_MAX) buf_addf(f->report, "and %u more\n", f->wrong - FINDINGS_MAX);
  if (e != ERR_OK && e != ERR_NOT_FOUND) return e;
  return f->wrong ? ERR_CORRUPT : ERR_OK;
}

err db_backup(db_conn *c, const char *path, buffer *why)
{
  char part[PATH_TEXT_MAX + 8];
  sqlite3 *h = NULL;
  err e;
  int rc;
  if (strlen(path) >= PATH_TEXT_MAX) return ERR_LIMIT;
  (void)snprintf(part, sizeof part, "%s.part", path);
  (void)file_remove(part);                                 /* of one that was interrupted */
  e = copy_to(c->h, part, why);
  if (e != ERR_OK) return e;
  rc = CALL(sqlite3_open_v2(part, &h, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, NULL));
  /* One file by itself, without the two that belong to a write-ahead log. */
  if (rc == SQLITE_OK) rc = run_sql(h, REALLY_SYNC);
  if (rc == SQLITE_OK) rc = run_sql(h, "PRAGMA journal_mode=DELETE");
  e = rc == SQLITE_OK ? examine(h, "PRAGMA integrity_check(3)", why) : complain(why, "the backup cannot be opened", h, rc);
  if (e == ERR_OK && ask_number(h, "PRAGMA application_id") != APPLICATION_ID) { buf_add_z(why, "the backup is not what it should be\n"); e = ERR_CORRUPT; }
  (void)sqlite3_close(h);
  if (e == ERR_OK) { e = file_rename(part, path); if (e != ERR_OK) buf_addf(why, "the backup cannot be given its name: %s\n", err_text(e)); }
  if (e != ERR_OK) (void)file_remove(part);
  return e;
}

/* Better known now than when the first players have done something. */
static err can_write(sqlite3 *h, buffer *why)
{
  int rc = run_sql(h, "BEGIN IMMEDIATE");
  err e;
  if (rc == SQLITE_OK) rc = run_sql(h, "UPDATE meta SET value = value WHERE key = 'schema_version'");
  if (rc == SQLITE_OK) rc = run_sql(h, "COMMIT");
  if (rc == SQLITE_OK) return ERR_OK;
  e = complain(why, "the database cannot be written", h, rc);
  if (!sqlite3_get_autocommit(h)) (void)sqlite3_exec(h, "ROLLBACK", NULL, NULL, NULL);
  return e;
}

static void write_loop(void *arg);
static void load_loop(void *arg);

err db_open(db **out, const char *var_dir, wake_pipe *wake, buffer *why)
{
  char path[PATH_TEXT_MAX + 16];
  db *d = mem_zalloc(MEM_DB, sizeof *d);
  err e;
  *out = NULL;
  if (!d) { buf_add_z(why, "out of memory\n"); return ERR_NOMEM; }
  d->lock_fd = -1;
  d->wake = wake;
  if (strlen(var_dir) > sizeof d->path - 32) { mem_free(d); buf_add_z(why, "the path of the database is too long\n"); return ERR_LIMIT; }
  (void)snprintf(d->path, sizeof d->path, "%s/mud.db", var_dir);
  (void)snprintf(path, sizeof path, "%s.lock", d->path);
  e = dir_make(var_dir);
  if (e == ERR_OK) e = file_lock(path, &d->lock_fd);
  if (e == ERR_BUSY) buf_addf(why, "another server is using %.700s\n", d->path);
  else if (e != ERR_OK) buf_addf(why, "cannot lock %.700s: %s\n", path, err_text(e));
  if (e == ERR_OK) e = conn_open(&d->main, d->path, 0, why);
  if (e == ERR_OK) {
    sqlite3_stmt *st = NULL;
    int rc = CALL(sqlite3_prepare_v2(d->main.h, "PRAGMA journal_mode=WAL", -1, &st, NULL));
    if (rc == SQLITE_OK) rc = CALL(sqlite3_step(st));
    if (rc != SQLITE_ROW) e = complain(why, "the database cannot be read", d->main.h, rc);
    else if (strcmp((const char *)sqlite3_column_text(st, 0), "wal") != 0) { buf_add_z(why, "the database cannot use a write-ahead log here\n"); e = ERR_DB; }
    (void)sqlite3_finalize(st);
  }
  if (e == ERR_OK) e = examine(d->main.h, "PRAGMA quick_check(3)", why);
  if (e == ERR_OK) e = migrate(d, d->main.h, why);
  if (e == ERR_OK && run_sql(d->main.h, "PRAGMA query_only=ON") != SQLITE_OK) e = complain(why, "cannot set up the database", d->main.h, SQLITE_ERROR);
  if (e == ERR_OK) e = conn_prepare(&d->main, 0, why);
  if (e == ERR_OK) e = conn_open(&d->writer, d->path, 0, why);
  if (e == ERR_OK) e = can_write(d->writer.h, why);
  if (e == ERR_OK) e = conn_prepare(&d->writer, 1, why);
  if (e == ERR_OK) e = conn_open(&d->loader, d->path, 1, why);
  if (e == ERR_OK) e = conn_prepare(&d->loader, 0, why);
  if (e == ERR_OK) {
    e = queue_init(&d->jobs, JOBS_MAX);
    if (e == ERR_OK) { e = queue_init(&d->reads, JOBS_MAX + WARM_MAX); if (e != ERR_OK) queue_free(&d->jobs); }
    if (e == ERR_OK) { e = queue_init(&d->results, 2 * JOBS_MAX); if (e != ERR_OK) { queue_free(&d->jobs); queue_free(&d->reads); } }
    if (e == ERR_OK) d->has_queues = 1;
    if (e == ERR_OK) e = thread_start(&d->write_thread, write_loop, d);
    if (e == ERR_OK) e = thread_start(&d->load_thread, load_loop, d);
    if (e != ERR_OK) buf_addf(why, "cannot start the threads of the database: %s\n", err_text(e));
  }
  if (e == ERR_CORRUPT) buf_addf(why, "put a backup in the place of %.700s, or repair it with the sqlite3 program\n", d->path);
  if (e != ERR_OK) { db_close(d); return e; }
  *out = d;
  return ERR_OK;
}

void db_close(db *d)
{
  db_job *j;
  if (!d) return;
  if (d->has_queues) {
    queue_close(&d->jobs);
    queue_close(&d->reads);
    thread_join(&d->write_thread);
    thread_join(&d->load_thread);
    while ((j = queue_try_pop(&d->jobs)) != NULL) db_job_free(j);
    while ((j = queue_try_pop(&d->reads)) != NULL) db_job_free(j);
    while ((j = queue_try_pop(&d->results)) != NULL) db_job_free(j);
    queue_free(&d->jobs);
    queue_free(&d->reads);
    queue_free(&d->results);
  }
  conn_close(&d->loader);
  conn_close(&d->writer);
  conn_close(&d->main);
  if (d->lock_fd >= 0) file_unlock(d->lock_fd);
  mem_free(d);
}


/* Reading ------------------------------------------------------------------ */

db_conn *db_main(db *d) { return &d->main; }

void db_ask(db_rows *q, db_conn *c, int read)
{
  q->c = c;
  q->stmt = c->read[read];
  q->params = 0;
  q->failed = ERR_OK;
}

static void bound(db_rows *q, int rc) { if (rc != SQLITE_OK && q->failed == ERR_OK) q->failed = err_of(rc) == ERR_OK ? ERR_DB : err_of(rc); }
void db_ask_int(db_rows *q, int64_t v) { bound(q, sqlite3_bind_int64(q->stmt, ++q->params, v)); }
void db_ask_text(db_rows *q, const char *p, size_t n) { bound(q, sqlite3_bind_text(q->stmt, ++q->params, p ? p : "", (int)n, SQLITE_TRANSIENT)); }

err db_next(db_rows *q)
{
  int rc;
  if (q->failed != ERR_OK) return q->failed;
  rc = CALL(sqlite3_step(q->stmt));
  if (rc == SQLITE_ROW) return ERR_OK;
  if (rc == SQLITE_DONE) return ERR_NOT_FOUND;
  q->failed = err_of(rc) == ERR_OK ? ERR_DB : err_of(rc);
  return q->failed;
}

int64_t db_int(const db_rows *q, int column) { return sqlite3_column_int64(q->stmt, column); }

const char *db_text(const db_rows *q, int column, size_t *n)
{
  const void *p = sqlite3_column_blob(q->stmt, column);
  *n = p ? (size_t)sqlite3_column_bytes(q->stmt, column) : 0;
  return p ? p : "";
}

void db_end(db_rows *q)
{
  (void)sqlite3_reset(q->stmt);
  (void)sqlite3_clear_bindings(q->stmt);
}

err db_snapshot(db_conn *c, int begin)
{
  int rc = run_sql(c->h, begin ? "BEGIN" : "COMMIT");
  if (rc != SQLITE_OK && !begin && !sqlite3_get_autocommit(c->h)) (void)sqlite3_exec(c->h, "ROLLBACK", NULL, NULL, NULL);
  return err_of(rc);
}

/* Jobs --------------------------------------------------------------------- */

enum { P_NULL, P_INT, P_TEXT, P_BLOB, P_WRITE = 0x80 };

db_job *db_job_new(int (*done)(void *ctx, db_job *j), void *ctx, uint64_t tag)
{
  db_job *j = mem_zalloc(MEM_DB, sizeof *j);
  if (!j) return NULL;
  buf_init(&j->ops, MEM_DB, 0);
  buf_init(&j->report, MEM_DB, 1048576);
  j->done = done;
  j->ctx = ctx;
  j->tag = tag;
  return j;
}

void db_job_free(db_job *j)
{
  if (!j) return;
  if (j->ops.data) sys_wipe(j->ops.data, j->ops.len);    /* it may hold a password's hash */
  buf_free(&j->ops);
  buf_free(&j->report);
  mem_free(j);
}

void db_put(db_job *j, int write) { buf_add_u8(&j->ops, P_WRITE); buf_add_u16(&j->ops, (unsigned)write); j->count++; }
void db_put_int(db_job *j, int64_t v) { buf_add_u8(&j->ops, P_INT); buf_add_u64(&j->ops, (uint64_t)v); }
void db_put_null(db_job *j) { buf_add_u8(&j->ops, P_NULL); }

static void put_bytes(db_job *j, unsigned tag, const char *p, size_t n)
{
  buf_add_u8(&j->ops, tag);
  buf_add_u64(&j->ops, n);
  buf_add(&j->ops, p, n);
}

void db_put_text(db_job *j, const char *p, size_t n) { put_bytes(j, P_TEXT, p, n); }
void db_put_blob(db_job *j, const char *p, size_t n) { put_bytes(j, P_BLOB, p, n); }

static uint64_t get_number(const unsigned char **p, unsigned bytes)
{
  uint64_t v = 0;
  unsigned i;
  for (i = 0; i < bytes; i++) v |= (uint64_t)(*p)[i] << (8 * i);
  *p += bytes;
  return v;
}

/* The ops were made by the functions above, in this process. */
static int run_ops(db_conn *c, db_job *j)
{
  const unsigned char *p = (const unsigned char *)j->ops.data, *end = p ? p + j->ops.len : p;
  int rc = SQLITE_OK;
  while (p < end && rc == SQLITE_OK) {
    int which, params = 0;
    sqlite3_stmt *st;
    ASSERT(*p == P_WRITE);
    p++;
    which = (int)get_number(&p, 2);
    st = c->write[which];
    while (p < end && *p != P_WRITE && rc == SQLITE_OK) {
      unsigned tag = *p++;
      params++;
      if (tag == P_NULL) rc = sqlite3_bind_null(st, params);
      else if (tag == P_INT) rc = sqlite3_bind_int64(st, params, (int64_t)get_number(&p, 8));
      else {
        size_t n = (size_t)get_number(&p, 8);
        rc = tag == P_TEXT ? sqlite3_bind_text(st, params, (const char *)p, (int)n, SQLITE_STATIC) : sqlite3_bind_blob(st, params, p, (int)n, SQLITE_STATIC);
        p += n;
      }
    }
    ASSERT(rc != SQLITE_OK || params == sqlite3_bind_parameter_count(st));
    if (rc == SQLITE_OK) rc = CALL(sqlite3_step(st));
    if (rc == SQLITE_ROW || rc == SQLITE_DONE) rc = SQLITE_OK;
    if (rc != SQLITE_OK) { j->result = err_of(rc); (void)snprintf(j->why, sizeof j->why, "%.150s", sqlite3_errmsg(c->h)); }
    else if (write_sql[which].must && sqlite3_changes(c->h) == 0) {
      j->result = ERR_NOT_FOUND;
      (void)snprintf(j->why, sizeof j->why, "statement %d changed nothing", which);
      rc = SQLITE_ERROR;
    }
    (void)sqlite3_reset(st);
    (void)sqlite3_clear_bindings(st);
  }
  j->row_id = sqlite3_last_insert_rowid(c->h);
  return rc;
}

static void write_job(db_conn *c, db_job *j)
{
  int rc;
  j->result = ERR_OK;
  j->why[0] = 0;
  rc = run_sql(c->h, "BEGIN IMMEDIATE");
  if (rc == SQLITE_OK) rc = run_ops(c, j);
  if (rc == SQLITE_OK) rc = run_sql(c->h, "COMMIT");
  if (rc == SQLITE_OK) return;
  if (j->result == ERR_OK) {
    j->result = err_of(rc) == ERR_OK ? ERR_DB : err_of(rc);
    (void)snprintf(j->why, sizeof j->why, "%.150s", sqlite3_errmsg(c->h));
  }
  if (!sqlite3_get_autocommit(c->h)) (void)sqlite3_exec(c->h, "ROLLBACK", NULL, NULL, NULL);
}

static void give_back(db *d, db_job *j)
{
  err e = queue_push(&d->results, j);
  ASSERT(e == ERR_OK);                         /* there is room for every job that can be on its way */
  (void)e;
  if (d->wake) wake_signal(d->wake);
}

static void write_loop(void *arg)
{
  db *d = arg;
  db_job *j;
  while ((j = queue_pop(&d->jobs, 0)) != NULL) {
#ifdef BUILD_DEBUG
    char sql[64];
    (void)snprintf(sql, sizeof sql, "PRAGMA max_page_count=%d", d->max_pages ? d->max_pages : 1073741823);
    (void)sqlite3_exec(d->writer.h, sql, NULL, NULL, NULL);
#endif
    write_job(&d->writer, j);
    give_back(d, j);
  }
}

static void load_loop(void *arg)
{
  db *d = arg;
  db_job *j;
  while ((j = queue_pop(&d->reads, 0)) != NULL) {
    if (j->work) {
      j->result = queue_closed(&d->reads) ? ERR_CLOSED : j->work(j, &d->loader);
      give_back(d, j);
    } else {
      /* Reading it once brings it into the system's cache. */
      const unsigned char *p = (const unsigned char *)j->ops.data;
      db_rows q;
      size_t n;
      int i;
      db_ask(&q, &d->loader, (int)get_number(&p, 2));
      for (i = 0; i < 3; i++) db_ask_int(&q, (int64_t)get_number(&p, 8));
      if (!queue_closed(&d->reads) && db_next(&q) == ERR_OK) (void)db_text(&q, 0, &n);
      db_end(&q);
      db_job_free(j);
    }
  }
}

static err send_to(db *d, queue *q, db_job *j)
{
  err e = buf_err(&j->ops);
  if (e != ERR_OK) return e;
  if (d->on_its_way >= JOBS_MAX) return ERR_BUSY;
  e = queue_push(q, j);
  if (e == ERR_FULL) return ERR_BUSY;
  if (e == ERR_OK) d->on_its_way++;
  return e;
}

err db_send(db *d, db_job *j) { return send_to(d, &d->jobs, j); }
err db_send_loader(db *d, db_job *j) { ASSERT(j->work); return send_to(d, &d->reads, j); }

void db_warm(db *d, int read, int64_t a, int64_t b, int64_t c)
{
  db_job *j;
  if (queue_count(&d->reads) >= WARM_MAX) return;
  j = db_job_new(NULL, NULL, 0);
  if (!j) return;
  buf_add_u16(&j->ops, (unsigned)read);
  buf_add_u64(&j->ops, (uint64_t)a);
  buf_add_u64(&j->ops, (uint64_t)b);
  buf_add_u64(&j->ops, (uint64_t)c);
  if (buf_err(&j->ops) != ERR_OK || queue_push(&d->reads, j) != ERR_OK) db_job_free(j);
}

static void over(db *d, db_job *j)
{
  d->on_its_way--;
  if (!j->done || !j->done(j->ctx, j)) db_job_free(j);
}

unsigned db_results(db *d)
{
  unsigned n = 0;
  db_job *j;
  while ((j = queue_try_pop(&d->results)) != NULL) { over(d, j); n++; }
  return n;
}

int db_wait_idle(db *d, unsigned ms)
{
  uint64_t end = time_mono_ms() + ms;
  while (d->on_its_way > 0) {
    uint64_t now = time_mono_ms();
    db_job *j = now < end ? queue_pop(&d->results, (unsigned)(end - now)) : NULL;
    if (!j) return 0;
    over(d, j);
  }
  return 1;
}

size_t db_on_its_way(const db *d) { return d->on_its_way; }

#ifdef BUILD_DEBUG
int64_t db_test_ask(db *d, const char *sql) { return ask_number(d->writer.h, sql); }
err db_test_max_pages(db *d, int pages) { d->max_pages = pages; return ERR_OK; }
#endif
