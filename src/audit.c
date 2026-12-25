/* SPDX-License-Identifier: GPL-2.0-only */
#include "audit.h"

#include <string.h>

#include "log.h"
#include "platform_time.h"

#define WAITING_MAX 20000u             /* statements; an attack must not fill the memory */

void audit_init(audit *a, db *d) { memset(a, 0, sizeof *a); a->d = d; }

void audit_free(audit *a)
{
  db_job_free(a->next);
  db_job_free(a->failed);
  memset(a, 0, sizeof *a);
}

static void put_or_null(db_job *j, const char *z)
{
  if (z) db_put_text(j, z, strlen(z)); else db_put_null(j);
}

void audit_put(db_job *j, const audit_entry *e)
{
  db_put(j, WRITE_AUDIT);
  db_put_int(j, time_wall_sec());
  put_or_null(j, e->account);
  put_or_null(j, e->address);
  put_or_null(j, e->action);
  if (e->target) {
    /* What was typed must not change the terminal of whoever reads it. */
    buffer safe;
    buf_init(&safe, MEM_DB, 0);
    log_escape(&safe, e->target, e->target_len);
    if (buf_err(&safe) != ERR_OK) j->ops.failed = buf_err(&safe);
    db_put_text(j, safe.data, safe.len);
    buf_free(&safe);
  } else db_put_null(j);
  put_or_null(j, e->outcome);
}

static int done(void *ctx, db_job *j)
{
  audit *a = ctx;
  a->in_flight = 0;
  if (j->result == ERR_OK) {
    if (a->tries) log_info("the audit log can be written again");
    a->tries = 0;
    return 0;
  }
  log_error("the audit log cannot be written: %s (%s)", err_text(j->result), j->why);
  a->retry_ms = time_mono_ms() + (1000u << (a->hasty ? 0 : a->tries < 6 ? a->tries : 6));
  a->tries++;
  a->failed = j;
  return 1;
}

db_job *audit_job(audit *a)
{
  if (a->next && buf_err(&a->next->ops) != ERR_OK) {
    /* An entry that did not fit into memory makes the whole job useless. */
    a->lost += a->next->count;
    db_job_free(a->next);
    a->next = NULL;
  }
  if (a->next && a->next->count >= WAITING_MAX) return NULL;
  if (!a->next) a->next = db_job_new(done, a, 0);
  return a->next;
}

void audit_note(audit *a, const audit_entry *e)
{
  db_job *j = audit_job(a);
  if (j) audit_put(j, e); else a->lost++;
}

static void send(audit *a, db_job **j)
{
  err e = db_send(a->d, *j);
  if (e == ERR_BUSY) return;                              /* the next round tries again */
  if (e == ERR_OK) a->in_flight = 1;
  else { a->lost += (*j)->count; db_job_free(*j); }
  *j = NULL;
}

void audit_send(audit *a, uint64_t now)
{
  if (a->lost) { log_error("%u entries of the audit log are lost", a->lost); a->lost = 0; }
  if (a->in_flight) return;
  if (a->failed) { if (now >= a->retry_ms) send(a, &a->failed); return; }
  if (a->next) send(a, &a->next);
}

err audit_flush(audit *a, unsigned ms)
{
  uint64_t now = time_mono_ms(), end = now + ms;
  a->hasty = 1;                                            /* until audit_free */
  a->retry_ms = now;
  for (; a->next || a->failed || a->in_flight; now = time_mono_ms()) {
    if (a->failed) {
      if (now >= end || a->failed->result == ERR_CORRUPT) return a->failed->result;
      if (now < a->retry_ms) { time_sleep_ms(a->retry_ms - now < 50 ? (unsigned)(a->retry_ms - now) : 50); continue; }
    }
    audit_send(a, now);
    if (!db_wait_idle(a->d, now < end ? (unsigned)(end - now) : 0)) return ERR_TIMEOUT;
  }
  return ERR_OK;
}
