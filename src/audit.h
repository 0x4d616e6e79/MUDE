/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The audit log: who did what, from where, and whether it worked. An entry
 * goes into the same job as the change it is about, or on its own when nothing
 * changes. DESIGN.md section 12.4.
 */
#ifndef MUD_AUDIT_H
#define MUD_AUDIT_H

#include "db.h"

typedef struct audit_entry {
  const char *account;                 /* NULL when nobody is signed in */
  const char *address;                 /* NULL for the host itself */
  const char *action;
  const char *target;                  /* NULL for none; may hold what somebody typed */
  size_t target_len;
  const char *outcome;                 /* succeeded, failed, refused */
} audit_entry;

typedef struct audit {
  db *d;
  db_job *next;                        /* gathers entries until the next round */
  db_job *failed;                      /* waits to be tried again */
  int in_flight;
  unsigned tries, lost;
  int hasty;                           /* the server is stopping: no long waits between tries */
  uint64_t retry_ms;
} audit;

void audit_init(audit *a, db *d);
void audit_free(audit *a);
/* As part of a change. */
void audit_put(db_job *j, const audit_entry *e);
/* On its own. If it cannot be written now it is kept and tried again. */
void audit_note(audit *a, const audit_entry *e);
/* A job that is sent soon, for small writes that belong to an entry. NULL when
 * there is no memory. */
db_job *audit_job(audit *a);
void audit_send(audit *a, uint64_t now_ms);
/* Writes what is waiting, taking at most ms. */
err audit_flush(audit *a, unsigned ms);

#endif
