/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Administration: every @ command, the one place that decides whether it may
 * run, and what the server does by itself for its admins: backups and the
 * countdown to a stop. DESIGN.md section 12.
 */
#ifndef MUD_ADMIN_H
#define MUD_ADMIN_H

#include "audit.h"
#include "character.h"
#include "script.h"
#include "signin.h"
#include "store.h"

#define SLOW_KEPT 10u
#define RESTART_CODE 75                /* the exit code that asks the supervisor for a new start */

typedef struct slow_line { char what[24], who[PLAYER_NAME_MAX + 1]; uint64_t us; int64_t at; } slow_line;

typedef struct admin {
  /* What it works on; set by the layer above before admin_open. */
  config *cfg;
  world *w;
  db *d;
  store *st;
  characters *cs;
  audit *log;
  auth *hasher;
  signin *sn;
  script *scripts;
  network *net;
  void *ctx;
  /* Takes a character out of the world. Returns the session that played it, or NULL; what follows there is up to the caller. */
  session *(*send_away)(void *ctx, character *c);
  void (*stop)(void *ctx, int exit_code);

  link ops;                            /* commands that are not over yet */
  uint64_t started_ms;
  /* The countdown */
  int stopping, stop_code;
  uint64_t stop_ms;
  unsigned long told_sec;              /* the last warning said this many seconds */
  char stop_why[200];
  /* Backups */
  int backing_up;
  struct op *backup_op;                /* who asked for it, or NULL */
  int64_t backup_at, backup_tried;     /* wall time of the last good one, and of the last try */
  char backup_failed[200];             /* why the last one did not work, or empty */
  /* Time */
  uint64_t minute_ms, rounds, round_us, round_max, last_rounds, last_us, last_max;
  slow_line slow[SLOW_KEPT];
  uint64_t tracer;                     /* the session that sees the trace */
  int in_trouble;                      /* the store told so */
} admin;

void admin_init(admin *a);
/* Reads the bans, the message of the day and the state of maintenance. */
err admin_open(admin *a, buffer *why);
/* Reads everything in the database and reports what the server would refuse,
 * now or once it needs it, one line each. ERR_CORRUPT when there is something.
 * Needs no admin and no world, so it may run on the loader thread. */
err admin_check(db_conn *c, buffer *report);
/* After the database is closed: nothing may come back any more. */
void admin_free(admin *a);

/* A line that begins with @. Everybody who is not an admin gets the answer
 * that any unknown command gets. */
void admin_line(admin *a, session *s, const char *p, size_t n);
void admin_closed(admin *a, session *s);        /* the session is about to go */
void admin_tick(admin *a, uint64_t now_ms);
/* For @stats time. */
void admin_round(admin *a, uint64_t us);
void admin_ran(admin *a, const char *line, size_t n, const char *who, uint64_t us);
/* For store.trouble. */
void admin_trouble(void *ctx, const char *text);

#endif
