/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The database: opening it safely, reading on the main thread, writing on the
 * writer thread, and slow reading on the loader thread. It knows rows and
 * bytes, nothing about the game. DESIGN.md section 14.
 *
 * A job is a list of statements with their values. It is written as one
 * transaction, and its outcome comes back to the main thread.
 */
#ifndef MUD_DB_H
#define MUD_DB_H

#include "buffer.h"
#include "platform_net.h"

typedef struct db db;
typedef struct db_conn db_conn;                /* one connection, for one thread at a time */

enum {
#define READ(id, sql) READ_##id,
#include "db_sql.h"
  DB_READS
};
enum {
#define WRITE(id, must, sql) WRITE_##id,
#include "db_sql.h"
  DB_WRITES
};

/* Takes the lock, opens the file or makes it, checks it, brings it up to
 * date after a backup, and starts the threads. wake is signalled when an
 * outcome waits. */
err db_open(db **out, const char *var_dir, wake_pipe *wake, buffer *why);
/* Writes what was sent, then closes. Outcomes that still wait are dropped. */
void db_close(db *d);

/* Reading ------------------------------------------------------------------ */

typedef struct db_rows { db_conn *c; void *stmt; int params; err failed; } db_rows;

db_conn *db_main(db *d);
void db_ask(db_rows *q, db_conn *c, int read);         /* then the parameters in order */
void db_ask_int(db_rows *q, int64_t v);
void db_ask_text(db_rows *q, const char *p, size_t n);
/* ERR_OK for a row, ERR_NOT_FOUND after the last one. */
err db_next(db_rows *q);
int64_t db_int(const db_rows *q, int column);
const char *db_text(const db_rows *q, int column, size_t *n);    /* until the next call; never NULL */
void db_end(db_rows *q);
/* Copies the whole database into a new file, opens that and checks it. The
 * writer goes on meanwhile. For the loader thread. */
err db_backup(db_conn *c, const char *path, buffer *why);
/* Everything SQLite can check about the file itself. */
err db_examine(db_conn *c, buffer *report);
/* Everything read in between belongs to one moment. */
err db_snapshot(db_conn *c, int begin);

/* What a check of the rows finds, one line each. where begins the line. */
typedef struct findings { buffer *report; unsigned wrong; char where[64]; } findings;
void found_wrong(findings *f, const char *what, uint64_t number);
/* The outcome of the check: e, or ERR_CORRUPT if something was found. */
err findings_end(findings *f, err e);

/* Jobs --------------------------------------------------------------------- */

typedef struct db_job {
  buffer ops;
  uint32_t count;                              /* statements */
  /* On the main thread, once the job is over. Returns 1 to keep the job. */
  int (*done)(void *ctx, struct db_job *j);
  void *ctx;
  uint64_t tag;                                /* the owner's, such as a session */
  /* For the loader: what to do instead. It must not touch the world. */
  err (*work)(struct db_job *j, db_conn *c);
  buffer report;
  err result;
  int64_t row_id;                              /* of the last new row */
  char why[160];                               /* what the database said */
} db_job;

db_job *db_job_new(int (*done)(void *ctx, db_job *j), void *ctx, uint64_t tag);
void db_job_free(db_job *j);
void db_put(db_job *j, int write);                     /* then its values in order */
void db_put_int(db_job *j, int64_t v);
void db_put_null(db_job *j);
void db_put_text(db_job *j, const char *p, size_t n);
void db_put_blob(db_job *j, const char *p, size_t n);

/* Hands the job over. On an error it is still the caller's: ERR_BUSY when too
 * many are waiting, ERR_NOMEM when it could not be put together. */
err db_send(db *d, db_job *j);
/* Hands work to the loader thread. */
err db_send_loader(db *d, db_job *j);
/* Asks the loader to read a row early, so that it is in memory when it is
 * needed. Best effort: nothing depends on it. */
void db_warm(db *d, int read, int64_t a, int64_t b, int64_t c);
/* Calls done for what has come back; returns how many. */
unsigned db_results(db *d);
/* Waits until nothing is on its way, at most ms. 1 when that is so. */
int db_wait_idle(db *d, unsigned ms);
size_t db_on_its_way(const db *d);

#ifdef BUILD_DEBUG
/* For tests: another step after the last schema version, NULL for none. */
extern const char *const *db_test_step;
/* At most this many pages from now on, as if the disk were full; 0 for no limit. */
err db_test_max_pages(db *d, int pages);
/* A number from the connection that writes, which must be idle. */
int64_t db_test_ask(db *d, const char *sql);
#endif

#endif
