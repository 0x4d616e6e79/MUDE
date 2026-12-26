/* SPDX-License-Identifier: GPL-2.0-only */
#include "account.h"

#include <string.h>

#include "audit.h"
#include "log.h"
#include "platform_time.h"
#include "ratelimit.h"

/* Rows --------------------------------------------------------------------- */

/* The database is not trusted: what does not fit is an error, not cut off. */
static int copy_text(const db_rows *q, int column, char *out, size_t cap)
{
  size_t n;
  const char *p = db_text(q, column, &n);
  if (n >= cap || memchr(p, 0, n)) return 0;
  memcpy(out, p, n);
  out[n] = 0;
  return 1;
}

static err read_row(db_rows *q, account_row *out)
{
  err e = db_next(q);
  int64_t level;
  memset(out, 0, sizeof *out);
  if (e != ERR_OK) return e;
  level = db_int(q, 4);
  out->a.id = (uint64_t)db_int(q, 0);
  out->a.must_change = db_int(q, 3) != 0;
  out->a.level = level < 0 ? 0 : level > LEVEL_ADMIN ? LEVEL_ADMIN : (int32_t)level;
  out->locked_until = db_int(q, 5);
  out->a.muted_until = db_int(q, 7);
  out->a.created_at = db_int(q, 8);
  out->a.seen_at = db_int(q, 9);
  /* An empty hash would be taken for an account that does not exist. */
  if (!copy_text(q, 1, out->a.name, sizeof out->a.name) || !player_name_valid(out->a.name, strlen(out->a.name)) ||
      !copy_text(q, 2, out->hash, sizeof out->hash) || !out->hash[0]) return ERR_CORRUPT;
  if (!copy_text(q, 6, out->lock_reason, sizeof out->lock_reason)) out->lock_reason[0] = 0;
  return ERR_OK;
}

err account_check(db_conn *c, buffer *report)
{
  findings f;
  db_rows q;
  account_row row;
  err e;
  memset(&f, 0, sizeof f);
  f.report = report;
  (void)strcpy(f.where, "accounts");
  db_ask(&q, c, READ_ALL_ACCOUNTS);
  while ((e = read_row(&q, &row)) == ERR_OK || (e == ERR_CORRUPT && row.a.id)) {
    if (e != ERR_OK) found_wrong(&f, "has a name or a password that cannot be read", row.a.id);
    else if (!password_hash_valid(row.hash)) found_wrong(&f, "has a password that is not one", row.a.id);
  }
  db_end(&q);
  return findings_end(&f, e);
}

err account_named(db_conn *c, const char *name, size_t n, account_row *out)
{
  db_rows q;
  err e;
  db_ask(&q, c, READ_ACCOUNT_NAMED);
  db_ask_text(&q, name, n);
  e = read_row(&q, out);
  db_end(&q);
  return e;
}

err account_by_id(db_conn *c, uint64_t id, account_row *out)
{
  db_rows q;
  err e;
  db_ask(&q, c, READ_ACCOUNT_BY_ID);
  db_ask_int(&q, (int64_t)id);
  e = read_row(&q, out);
  db_end(&q);
  return e;
}

int account_is_locked(const account_row *r, int64_t wall_now) { return r->locked_until < 0 || r->locked_until > wall_now; }

/* The brake ---------------------------------------------------------------- */

#define FORGET_MS 7200000u                     /* longer than the longest wait */

static guess **find_guess(brake *b, const char *name)
{
  guess **at = &b->first;
  while (*at && strcmp((*at)->name, name) != 0) at = &(*at)->next;
  return at;
}

static void drop(brake *b, guess **at)
{
  guess *g = *at;
  *at = g->next;
  mem_free(g);
  b->count--;
}

/* Names that do not exist go first, or anybody could wipe out the failures of
 * a real account by trying thousands of others. */
static void make_room(brake *b, uint64_t now)
{
  guess **at, **oldest = NULL;
  for (at = &b->first; *at;) {
    guess *g = *at;
    if (g->running == 0 && time_since(now, g->last_ms) >= FORGET_MS) { drop(b, at); continue; }
    at = &g->next;
  }
  if (b->count < BRAKE_NAMES_MAX) return;
  for (at = &b->first; *at; at = &(*at)->next) {
    const guess *g = *at, *o = oldest ? *oldest : NULL;
    if (g->running == 0 && (!o || g->known < o->known || (g->known == o->known && g->last_ms < o->last_ms))) oldest = at;
  }
  if (oldest) drop(b, oldest);
}

err brake_begin(brake *b, const char *name, int known, uint64_t now, uint64_t *wait_ms)
{
  guess **at = find_guess(b, name), *g = *at;
  *wait_ms = 0;
  if (!g) {
    if (b->count >= BRAKE_NAMES_MAX) make_room(b, now);
    if (b->count >= BRAKE_NAMES_MAX) return ERR_BUSY;
    g = mem_zalloc(MEM_SESSION, sizeof *g);
    if (!g) return ERR_NOMEM;
    memcpy(g->name, name, strlen(name));
    g->last_ms = now;
    g->next = b->first;
    b->first = g;
    b->count++;
  }
  g->known = known;
  if (g->running == 0 && time_since(now, g->last_ms) >= FORGET_MS) g->failures = 0;
  *wait_ms = failure_wait(g->failures, g->last_ms, now);
  if (*wait_ms) return ERR_DENIED;
  if (g->running >= BRAKE_AT_ONCE) return ERR_BUSY;
  g->running++;
  return ERR_OK;
}

unsigned brake_end(brake *b, const char *name, err result, uint64_t now)
{
  guess **at = find_guess(b, name), *g = *at;
  if (!g) return 0;
  g->running--;
  if (result == ERR_OK) g->failures = 0;
  if (result == ERR_DENIED) { if (g->failures < 1000000u) g->failures++; g->last_ms = now; }
  if (g->failures == 0 && g->running == 0) { drop(b, at); return 0; }
  return g->failures;
}

void brake_free(brake *b) { while (b->first) drop(b, &b->first); }

/* The first admin ---------------------------------------------------------- */

static int kept(void *ctx, db_job *j) { *(err *)ctx = j->result; return 0; }

err account_make_admin(db *d, const config *cfg, const char *name, char password[PASSWORD_MADE_MAX], buffer *why)
{
  char fixed[PLAYER_NAME_MAX + 1], hash[PASS_HASH_MAX];
  audit_entry entry;
  account_row row;
  err e, result = ERR_TIMEOUT;
  db_job *j;
  password[0] = 0;
  memset(fixed, 0, sizeof fixed);
  if (!player_name_fix(name, strlen(name), fixed)) { buf_add_z(why, "an account name has 3 to 16 letters\n"); return ERR_ARG; }
  e = account_named(db_main(d), fixed, strlen(fixed), &row);
  if (e != ERR_OK && e != ERR_NOT_FOUND) { buf_addf(why, "the accounts cannot be read: %s\n", err_text(e)); return e; }
  j = db_job_new(kept, &result, 0);
  if (!j) return ERR_NOMEM;
  memset(&entry, 0, sizeof entry);
  entry.action = "make-admin";
  entry.target = fixed;
  entry.target_len = strlen(fixed);
  entry.outcome = "succeeded";
  if (e == ERR_NOT_FOUND) {
    e = password_make(password);
    if (e == ERR_OK) e = password_hash(password, strlen(password), (uint32_t)cfg->v[CFG_AUTH_MEMORY_KB], (uint32_t)cfg->v[CFG_AUTH_PASSES], hash);
    if (e != ERR_OK) { db_job_free(j); buf_addf(why, "cannot make a password: %s\n", err_text(e)); return e; }
    db_put(j, WRITE_ACCOUNT_MAKE);
    db_put_text(j, fixed, strlen(fixed));
    db_put_text(j, hash, strlen(hash));
    db_put_int(j, LEVEL_ADMIN);
    db_put_int(j, time_wall_sec());
  } else {
    db_put(j, WRITE_ACCOUNT_LEVEL);
    db_put_int(j, (int64_t)row.a.id);
    db_put_int(j, LEVEL_ADMIN);
  }
  audit_put(j, &entry);
  e = db_send(d, j);
  if (e != ERR_OK) db_job_free(j);
  else { (void)db_wait_idle(d, 30000); e = result; }
  if (e != ERR_OK) { password[0] = 0; buf_addf(why, "the account cannot be written: %s\n", err_text(e)); }
  return e;
}
