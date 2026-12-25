/* SPDX-License-Identifier: GPL-2.0-only */
/* The database by itself: opening good and bad files, jobs, and trouble. */
#include "test.h"

#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "sqlite3.h"

#include "db.h"
#include "fault.h"
#include "log.h"
#include "platform_time.h"

typedef struct fixture { db *d; buffer why; char dir[600]; char file[700]; } fixture;

static void begin(fixture *f)
{
  memset(f, 0, sizeof *f);
  buf_init(&f->why, MEM_GENERAL, 0);
  (void)snprintf(f->dir, sizeof f->dir, "%s", test_path("var"));
  (void)snprintf(f->file, sizeof f->file, "%s/mud.db", f->dir);
}

static err reopen(fixture *f)
{
  db_close(f->d);
  f->d = NULL;
  buf_clear(&f->why);
  return db_open(&f->d, f->dir, NULL, &f->why);
}

static void end(fixture *f) { db_close(f->d); buf_free(&f->why); log_close(); }

static int said(const fixture *f, const char *z)
{
  size_t i, n = strlen(z);
  for (i = 0; i + n <= f->why.len; i++) if (memcmp(f->why.data + i, z, n) == 0) return 1;
  fprintf(stderr, "  said: %.*s\n", (int)f->why.len, f->why.data ? f->why.data : "");
  return 0;
}

/* What somebody with the sqlite3 program could do to the file. */
static void outside(const fixture *f, const char *sql)
{
  sqlite3 *h;
  char *msg = NULL;
  CHECK(sqlite3_open(f->file, &h) == SQLITE_OK);
  if (sqlite3_exec(h, sql, NULL, NULL, &msg) != SQLITE_OK) { fprintf(stderr, "  %s\n", msg); CHECK(0); }
  CHECK(sqlite3_close(h) == SQLITE_OK);
}

typedef struct seen { unsigned count, failed; err last; int64_t row; uint64_t order[400]; } seen;

static int on_done(void *ctx, db_job *j)
{
  seen *s = ctx;
  if (s->count < 400) s->order[s->count] = j->tag;
  s->count++;
  if (j->result != ERR_OK) s->failed++;
  s->last = j->result;
  s->row = j->row_id;
  return 0;
}

static db_job *account(seen *s, const char *name)
{
  db_job *j = db_job_new(on_done, s, 0);
  if (!j) return NULL;
  db_put(j, WRITE_ACCOUNT_ADD);
  db_put_text(j, name, strlen(name));
  db_put_text(j, "h", 1);
  db_put_int(j, 5);
  return j;
}

static err run(fixture *f, seen *s, db_job *j)
{
  err e = j ? db_send(f->d, j) : ERR_NOMEM;
  if (e != ERR_OK) { db_job_free(j); return e; }
  CHECK(db_wait_idle(f->d, 30000));
  return s->last;
}

static void put_meta(db_job *j, const char *key, int64_t v)
{
  db_put(j, WRITE_META_PUT);
  db_put_text(j, key, strlen(key));
  db_put_int(j, v);
}

static int64_t meta(fixture *f, const char *key)
{
  db_rows q;
  int64_t v = -1;
  err e;
  db_ask(&q, db_main(f->d), READ_META);
  while ((e = db_next(&q)) == ERR_OK) {
    size_t n;
    const char *p = db_text(&q, 0, &n);
    if (n == strlen(key) && memcmp(p, key, n) == 0) v = db_int(&q, 1);
  }
  db_end(&q);
  CHECK(e == ERR_NOT_FOUND || test_sweeping());
  return v;
}

/* Opening ------------------------------------------------------------------ */

static void t_open(void)
{
  fixture f;
  seen s;
  db_job *j;
  memset(&s, 0, sizeof s);
  begin(&f);
  TRY(reopen(&f), out);
  TRY(run(&f, &s, account(&s, "Ann")), out);
  CHECK(s.row > 0);
  TRY(reopen(&f), out);
  if (!test_sweeping()) CHECK(run(&f, &s, account(&s, "aNN")) == ERR_EXISTS);
  j = db_job_new(on_done, &s, 0);
  if (!j) goto out;
  put_meta(j, "next_id", 77);
  TRY(run(&f, &s, j), out);
  CHECK(meta(&f, "next_id") == 77 || test_sweeping());
  CHECK(meta(&f, "schema_version") == 1 || test_sweeping());
out:
  end(&f);
}

static void t_second(void)
{
  fixture f;
  pid_t pid;
  int up[2], status;
  char c;
  begin(&f);
  CHECK(pipe(up) == 0);
  pid = fork();
  CHECK(pid >= 0);
  if (pid == 0) {
    err e = reopen(&f);
    (void)!write(up[1], e == ERR_OK ? "y" : "n", 1);
    for (;;) (void)sleep(100);
  }
  CHECK(read(up[0], &c, 1) == 1 && c == 'y');
  CHECK(reopen(&f) == ERR_BUSY && said(&f, "another server is using"));
  CHECK(!f.d);
  CHECK(kill(pid, SIGKILL) == 0 && waitpid(pid, &status, 0) == pid);
  CHECK_OK(reopen(&f));                                    /* the lock dies with its owner */
  end(&f);
}

static void t_foreign(void)
{
  fixture f;
  FILE *out;
  begin(&f);
  CHECK_OK(reopen(&f));
  end(&f);
  begin(&f);
  outside(&f, "UPDATE meta SET value = 99 WHERE key = 'schema_version'");
  CHECK(reopen(&f) == ERR_DB && said(&f, "use a newer program"));
  outside(&f, "UPDATE meta SET value = 0 WHERE key = 'schema_version'");
  CHECK(reopen(&f) == ERR_CORRUPT);
  outside(&f, "DELETE FROM meta");
  CHECK(reopen(&f) == ERR_CORRUPT);
  outside(&f, "DROP TABLE meta");
  CHECK(reopen(&f) == ERR_CORRUPT);
  outside(&f, "PRAGMA application_id = 5");
  CHECK(reopen(&f) == ERR_DB && said(&f, "not a database of this server"));
  CHECK(unlink(f.file) == 0);
  out = fopen(f.file, "wb");
  CHECK(out && fputs("This is my shopping list, not a database. Eggs, milk, bread, and a great deal of butter for the cake.", out) >= 0);
  CHECK(fclose(out) == 0);
  CHECK(reopen(&f) == ERR_CORRUPT);
  CHECK(unlink(f.file) == 0 && mkdir(f.file, 0700) == 0);  /* a directory in its place */
  CHECK(reopen(&f) != ERR_OK && f.why.len > 0);
  CHECK(rmdir(f.file) == 0);
  CHECK_OK(reopen(&f));
  end(&f);
}

/* Cut off, or with bytes changed: an answer every time, never a crash. */
static void t_damage(void)
{
  fixture f;
  seen s;
  char *good, *bad;
  long size = 0;
  FILE *file;
  int i, refused = 0;
  memset(&s, 0, sizeof s);
  begin(&f);
  CHECK_OK(reopen(&f));
  for (i = 0; i < 60; i++) {
    char name[20];
    (void)snprintf(name, sizeof name, "person%d", i);
    CHECK_OK(run(&f, &s, account(&s, name)));
  }
  end(&f);
  begin(&f);
  file = fopen(f.file, "rb");
  CHECK(file && fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) > 40000 && fseek(file, 0, SEEK_SET) == 0);
  good = malloc((size_t)size);
  bad = malloc((size_t)size);
  CHECK(good && bad && fread(good, 1, (size_t)size, file) == (size_t)size);
  (void)fclose(file);
  for (i = 0; i < 150; i++) {
    size_t n = i % 3 == 0 ? (size_t)test_below((uint64_t)size) : (size_t)size, k = 1 + (size_t)test_below(40);
    char side[720];
    memcpy(bad, good, (size_t)size);
    if (i % 3) while (k--) bad[test_below((uint64_t)size)] = (char)test_below(256);
    (void)snprintf(side, sizeof side, "%s-wal", f.file);
    (void)unlink(side);
    (void)snprintf(side, sizeof side, "%s-shm", f.file);
    (void)unlink(side);
    file = fopen(f.file, "wb");
    CHECK(file && fwrite(bad, 1, n, file) == n && fclose(file) == 0);
    if (reopen(&f) != ERR_OK) { refused++; CHECK(f.why.len > 0); continue; }
    (void)meta(&f, "next_id");
  }
  CHECK(refused > 50);
  free(good);
  free(bad);
  end(&f);
}

static void t_migrate(void)
{
  static const char *const wrong[] = { "CREATE TABLE extra (x INTEGER)", "INSERT INTO nowhere VALUES(1)", NULL };
  static const char *const right[] = { "CREATE TABLE extra (x INTEGER)", "INSERT INTO extra VALUES(7)", NULL };
  fixture f;
  seen s;
  char kept[760];
  struct stat st;
  sqlite3 *h;
  memset(&s, 0, sizeof s);
  begin(&f);
  CHECK_OK(reopen(&f));
  CHECK_OK(run(&f, &s, account(&s, "Ann")));
  (void)snprintf(kept, sizeof kept, "%s.before-version-2", f.file);
  db_test_step = wrong;
  CHECK(reopen(&f) == ERR_DB && said(&f, "cannot bring the database up to date"));
  db_test_step = NULL;
  CHECK_OK(reopen(&f));                                    /* nothing of it has stayed */
  CHECK(meta(&f, "schema_version") == 1);
  db_test_step = right;
  CHECK_OK(reopen(&f));
  CHECK(meta(&f, "schema_version") == 2);
  CHECK_OK(reopen(&f));                                    /* and only once */
  CHECK(run(&f, &s, account(&s, "Ann")) == ERR_EXISTS);
  db_test_step = NULL;
  CHECK(reopen(&f) == ERR_DB && said(&f, "use a newer program"));
  CHECK(stat(kept, &st) == 0 && st.st_size > 0);
  CHECK(sqlite3_open(kept, &h) == SQLITE_OK);
  CHECK(sqlite3_exec(h, "SELECT * FROM accounts", NULL, NULL, NULL) == SQLITE_OK);
  CHECK(sqlite3_exec(h, "SELECT * FROM extra", NULL, NULL, NULL) != SQLITE_OK);
  CHECK(sqlite3_close(h) == SQLITE_OK);
  end(&f);
}

/* Whatever fails on the way, the database has the old version or the new one. */
static void t_migrate_sweep(void)
{
  static const char *const step[] = { "CREATE TABLE extra (x INTEGER)", "INSERT INTO extra VALUES(7)", NULL };
  fixture f;
  seen s;
  int64_t v;
  memset(&s, 0, sizeof s);
  begin(&f);
  if (reopen(&f) == ERR_OK) (void)run(&f, &s, account(&s, "Ann"));
  db_test_step = step;
  if (reopen(&f) != ERR_OK) CHECK(f.why.len > 0 && !f.d);
  fault_stop();
  CHECK_OK(reopen(&f));
  v = meta(&f, "schema_version");
  CHECK_U(v, 2);
  db_test_step = NULL;
  CHECK(reopen(&f) == ERR_DB);
  outside(&f, "UPDATE extra SET x = 8");                   /* it is there */
  end(&f);
}

/* Jobs --------------------------------------------------------------------- */

static void t_atomic(void)
{
  fixture f;
  seen s;
  db_job *j;
  memset(&s, 0, sizeof s);
  begin(&f);
  CHECK_OK(reopen(&f));
  j = db_job_new(on_done, &s, 0);
  put_meta(j, "next_id", 1);
  CHECK_OK(run(&f, &s, j));
  /* The last statement breaks a rule: a character needs an account. */
  j = db_job_new(on_done, &s, 0);
  put_meta(j, "next_id", 2);
  db_put(j, WRITE_CHARACTER_PUT);
  db_put_int(j, 5);
  db_put_int(j, 12345);
  db_put_text(j, "Bob", 3);
  db_put_int(j, 0); db_put_int(j, 0); db_put_int(j, 0); db_put_int(j, 0); db_put_null(j);
  CHECK(run(&f, &s, j) == ERR_DB);
  CHECK(meta(&f, "next_id") == 1);
  /* One that must change something and does not. */
  j = db_job_new(on_done, &s, 0);
  put_meta(j, "next_id", 3);
  db_put(j, WRITE_CHARACTER_AT);
  db_put_int(j, 999); db_put_int(j, 0); db_put_int(j, 0); db_put_int(j, 0); db_put_int(j, 0); db_put_text(j, "x", 1); db_put_int(j, 0);
  CHECK(run(&f, &s, j) == ERR_NOT_FOUND);
  CHECK(meta(&f, "next_id") == 1);
  /* A null where none may be. */
  j = db_job_new(on_done, &s, 0);
  put_meta(j, "next_id", 4);
  db_put(j, WRITE_ACCOUNT_ADD);
  db_put_text(j, "x", 1); db_put_null(j); db_put_int(j, 0);
  CHECK(run(&f, &s, j) == ERR_DB);
  CHECK(meta(&f, "next_id") == 1);
  /* An empty job is nothing, and works. */
  CHECK_OK(run(&f, &s, db_job_new(on_done, &s, 0)));
  /* Text is data, whatever it says. */
  CHECK_OK(run(&f, &s, account(&s, "x'); DROP TABLE accounts; --")));
  CHECK_OK(run(&f, &s, account(&s, "Ann")));
  end(&f);
}

static void t_order(void)
{
  fixture f;
  seen s;
  unsigned sent = 0, i, refused = 0;
  memset(&s, 0, sizeof s);
  begin(&f);
  CHECK_OK(reopen(&f));
  while (sent < 300) {
    db_job *j = db_job_new(on_done, &s, sent);
    err e;
    CHECK(j != NULL);
    put_meta(j, "next_id", (int64_t)sent);
    e = db_send(f.d, j);
    if (e == ERR_OK) { sent++; continue; }
    CHECK(e == ERR_BUSY);
    refused++;
    db_job_free(j);
    if (!db_results(f.d)) time_sleep_ms(1);
  }
  CHECK(refused > 0);                                      /* it says so instead of waiting */
  CHECK(db_wait_idle(f.d, 30000));
  CHECK_U(s.count, 300);
  CHECK_U(s.failed, 0);
  for (i = 0; i < 300; i++) CHECK(s.order[i] == i);
  CHECK(meta(&f, "next_id") == 299);
  /* What was handed over is written before the file is closed. */
  for (i = 0; i < 20; i++) {
    db_job *j = db_job_new(on_done, &s, 0);
    put_meta(j, "next_id", 1000 + (int64_t)i);
    CHECK_OK(db_send(f.d, j));
  }
  CHECK_OK(reopen(&f));
  CHECK(meta(&f, "next_id") == 1019);
  end(&f);
}

static void t_full(void)
{
  static char big[200000];
  fixture f;
  seen s;
  db_job *j;
  int i;
  memset(&s, 0, sizeof s);
  memset(big, 'x', sizeof big);
  begin(&f);
  CHECK_OK(reopen(&f));
  CHECK_OK(db_test_max_pages(f.d, 40));
  for (i = 0; i < 3; i++) {
    j = db_job_new(on_done, &s, 0);
    put_meta(j, "next_id", 5);
    db_put(j, WRITE_CHUNK_PUT);
    db_put_int(j, i); db_put_int(j, 0); db_put_int(j, 0); db_put_blob(j, big, sizeof big);
    CHECK(run(&f, &s, j) == ERR_FULL);
    CHECK(meta(&f, "next_id") == -1);                      /* not a part of it */
  }
  CHECK_OK(db_test_max_pages(f.d, 0));
  j = db_job_new(on_done, &s, 0);
  db_put(j, WRITE_CHUNK_PUT);
  db_put_int(j, 0); db_put_int(j, 0); db_put_int(j, 0); db_put_blob(j, big, sizeof big);
  CHECK_OK(run(&f, &s, j));
  CHECK_OK(reopen(&f));
  end(&f);
}

static void t_busy(void)
{
  fixture f;
  seen s;
  sqlite3 *h;
  uint64_t t0;
  memset(&s, 0, sizeof s);
  begin(&f);
  CHECK_OK(reopen(&f));
  CHECK(sqlite3_open(f.file, &h) == SQLITE_OK);
  CHECK(sqlite3_exec(h, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK);
  CHECK(run(&f, &s, account(&s, "Ann")) == ERR_BUSY);
  t0 = time_mono_ms();
  CHECK(meta(&f, "schema_version") == 1);                  /* reading does not wait for it */
  CHECK(time_mono_ms() - t0 < 500);
  CHECK(sqlite3_exec(h, "COMMIT", NULL, NULL, NULL) == SQLITE_OK);
  CHECK_OK(run(&f, &s, account(&s, "Ann")));
  CHECK(sqlite3_close(h) == SQLITE_OK);
  end(&f);
}

static err count_accounts(db_job *j, db_conn *c)
{
  db_rows q;
  err e;
  db_ask(&q, c, READ_CHARACTER_NAMED);
  db_ask_text(&q, "Nobody", 6);
  e = db_next(&q);
  db_end(&q);
  buf_add_z(&j->report, "looked");
  return e;
}

static int on_loaded(void *ctx, db_job *j)
{
  seen *s = ctx;
  s->count++;
  s->last = j->result;
  CHECK(j->report.len == 6 || test_sweeping());
  return 0;
}

static void t_loader(void)
{
  fixture f;
  seen s;
  db_job *j;
  int i;
  memset(&s, 0, sizeof s);
  begin(&f);
  TRY(reopen(&f), out);
  for (i = 0; i < 1000; i++) db_warm(f.d, READ_CHUNK, i, -i, 0);     /* far too many: some are dropped */
  j = db_job_new(on_loaded, &s, 0);
  if (!j) goto out;
  j->work = count_accounts;
  if (db_send_loader(f.d, j) != ERR_OK) { CHECK(test_sweeping()); db_job_free(j); goto out; }
  CHECK(db_wait_idle(f.d, 30000));
  CHECK(s.count == 1 && (s.last == ERR_NOT_FOUND || test_sweeping()));
  /* Closing does not wait for all that is still to be read. */
  for (i = 0; i < 1000; i++) db_warm(f.d, READ_CHUNK, i, -i, 0);
out:
  end(&f);
}

/* What keeps the file whole when the power fails, which no test here can try. */
static void t_power(void)
{
  fixture f;
  begin(&f);
  CHECK_OK(reopen(&f));
  CHECK_U(db_test_ask(f.d, "PRAGMA synchronous"), 1);
  CHECK_U(db_test_ask(f.d, "PRAGMA fullfsync"), 1);
  end(&f);
}

const test_case suite_db[] = {
  { "open", t_open, T_SWEEP },
  { "power", t_power, 0 },
  { "second", t_second, 0 },
  { "foreign", t_foreign, 0 },
  { "damage", t_damage, 0 },
  { "migrate", t_migrate, 0 },
  { "migrate_sweep", t_migrate_sweep, T_SWEEP },
  { "atomic", t_atomic, 0 },
  { "order", t_order, 0 },
  { "full", t_full, 0 },
  { "busy", t_busy, 0 },
  { "loader", t_loader, T_SWEEP },
  { NULL, NULL, 0 }
};
