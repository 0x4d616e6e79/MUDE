/* SPDX-License-Identifier: GPL-2.0-only */
#include "signin.h"

#include <stdio.h>
#include <string.h>

#include "console.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

enum { FOR_SIGN_IN, FOR_CURRENT, FOR_SIGN_UP, FOR_CHANGE, FOR_PROOF };

#define STORING_MS 15000u
#define MANY_WAIT 10u                  /* passwords; that is more than a second */

void signin_init(signin *sn)
{
  memset(sn, 0, sizeof *sn);
  link_init(&sn->live);
}

static void forget_account(account *a) { link_remove(&a->all); mem_free(a); }

void signin_free(signin *sn)
{
  if (!sn->live.next) return;
  while (!link_empty(&sn->live)) forget_account(LINK_OWNER(account, all, sn->live.next));
  brake_free(&sn->guesses);
  memset(sn, 0, sizeof *sn);
}

visitor *visitor_of(const session *s) { return s->user; }

account *signin_live(const signin *sn, uint64_t id)
{
  link *l;
  for (l = sn->live.next; l != &sn->live; l = l->next) if (LINK_OWNER(account, all, l)->id == id) return LINK_OWNER(account, all, l);
  return NULL;
}

/* Small helpers ------------------------------------------------------------ */

static const char busy[] = "The server is busy. Please try again in a moment.";
static const char broken[] = "That does not work at the moment. Please try again later.";

static void sorry(session *s) { session_close(s, broken, time_mono_ms()); }

static void ask(signin *sn, session *s, const char *prompt, int secret, ask_done done)
{
  question *q = question_new(prompt, strlen(prompt));
  if (!q) { sorry(s); return; }
  q->secret = secret;
  q->max = secret ? PASSWORD_BYTES : 0;
  q->done = done;
  q->ctx = sn;
  q->tag = s->id;
  console_ask(s, q);
}

/* It is not the visitor's doing, so the time to sign in starts again. */
static void not_now(session *s, const char *why)
{
  visitor_of(s)->used_ms = 0;
  session_tell_z(s, why);
}

/* Spaces at both ends do not matter, except in passwords. */
static void trim(const char **p, size_t *n)
{
  while (*n > 0 && (*p)[0] == ' ') { ++*p; --*n; }
  while (*n > 0 && (*p)[*n - 1] == ' ') --*n;
}

static int same_word(const char *p, size_t n, const char *z)
{
  size_t i;
  for (i = 0; i < n; i++) if (!z[i] || (p[i] >= 'A' && p[i] <= 'Z' ? p[i] + 32 : p[i]) != (z[i] >= 'A' && z[i] <= 'Z' ? z[i] + 32 : z[i])) return 0;
  return z[n] == 0;
}

static void wipe_first(visitor *v) { sys_wipe(v->pass, v->pass_len); v->pass_len = 0; }

static void note(signin *sn, const session *s, const char *account_name, const char *action, const char *target, const char *outcome)
{
  audit_entry e;
  memset(&e, 0, sizeof e);
  e.account = account_name;
  e.address = s ? s->addr_text : NULL;
  e.action = action;
  e.target = target;
  e.target_len = target ? strlen(target) : 0;
  e.outcome = outcome;
  audit_note(sn->log, &e);
}

/* The session a helper worked for, if it still waits. */
static session *waiting(const signin *sn, uint64_t id)
{
  session *s = net_session(sn->net, id);
  if (s && (s->dead || s->state != SESS_WAIT)) s = NULL;
  session_log(s);
  return s;
}

static void in_words(uint64_t ms, char out[40])
{
  unsigned long minutes = UL((ms + 59999u) / 60000u);
  if (minutes < 2) strcpy(out, "a minute"); else (void)snprintf(out, 40, "%lu minutes", minutes);
}

/* Signing in --------------------------------------------------------------- */

static void ask_new_name(signin *sn, session *s);
static void ask_new_password(signin *sn, session *s);
static void on_auth(void *ctx, auth_job *j);
static void on_password(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);

static void on_name(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);

static void ask_name(signin *sn, session *s)
{
  session_set_state(s, SESS_LOGIN, time_mono_ms());
  ask(sn, s, "Account name, or {bold}new{/}: ", 0, on_name);
}

static void on_name(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  (void)tag;
  if (how != ASK_ANSWERED) return;
  trim(&p, &n);
  if (n == 0) { ask_name(sn, s); return; }
  if (same_word(p, n, "new")) { ask_new_name(sn, s); return; }
  memset(v->name, 0, sizeof v->name);
  if (!player_name_fix(p, n, v->name)) {
    session_tell_z(s, "The name of an account has 3 to 16 letters and nothing else. Type {bold}new{/} if you have no account yet.");
    ask_name(sn, s);
    return;
  }
  session_set_state(s, SESS_PASSWORD, time_mono_ms());
  ask(sn, s, "Password: ", 1, on_password);
}

/* Hands a password to the hashing thread. row is NULL when there is no such
 * account, which must not make any difference that can be seen from outside. */
static err hash_it(signin *sn, session *s, int what, const account_row *row, const char *p, size_t n)
{
  visitor *v = visitor_of(s);
  auth_job *j = auth_job_new();
  err e;
  if (!j) return ERR_NOMEM;
  memcpy(j->pass, p, n);
  j->pass_len = n;
  j->set = what == FOR_SIGN_UP || what == FOR_CHANGE;
  j->what = what;
  j->memory_kb = (uint32_t)sn->cfg->v[CFG_AUTH_MEMORY_KB];
  j->passes = (uint32_t)sn->cfg->v[CFG_AUTH_PASSES];
  if (row) { strcpy(j->hash, row->hash); j->account_id = row->a.id; }
  j->done = on_auth;
  j->ctx = sn;
  j->session = s->id;
  strcpy(j->name, v->name);
  j->addr = s->addr;
  strcpy(j->addr_text, s->addr_text);
  e = auth_send(sn->hasher, j);
  if (e != ERR_OK) { auth_job_free(j); return e; }
  if (what != FOR_PROOF && auth_waiting(sn->hasher) > MANY_WAIT) session_tell_z(s, "Many people are signing in, so this can take a minute. Please wait.");
  if (what == FOR_PROOF) s->busy++; else session_set_state(s, SESS_WAIT, time_mono_ms());
  return ERR_OK;
}

/* Checks what was typed, unless there were too many failures. Returns 0 when
 * nothing was started; the player was told, and may be asked again. */
static int check_it(signin *sn, session *s, int what, const account_row *row, const char *p, size_t n)
{
  const visitor *v = visitor_of(s);
  uint64_t now = time_mono_ms(), wait, wait_here = limits_wait(&sn->net->lim, &s->addr, now);
  err e = brake_begin(&sn->guesses, v->name, row != NULL, now, &wait);
  if (e == ERR_OK && wait_here) { (void)brake_end(&sn->guesses, v->name, ERR_BUSY, now); e = ERR_DENIED; }
  if (e == ERR_DENIED) {
    char text[160], words[40];
    in_words(wait > wait_here ? wait : wait_here, words);
    (void)snprintf(text, sizeof text, "There were too many failed sign-ins. Please try again in %s.", words);
    note(sn, s, row ? row->a.name : NULL, "sign-in", row ? NULL : "unknown account", "refused");
    session_close(s, text, now);                          /* so that the log cannot be filled quickly */
    return 0;
  }
  if (e == ERR_OK) {
    e = hash_it(sn, s, what, row, p, n);
    if (e != ERR_OK) (void)brake_end(&sn->guesses, v->name, ERR_BUSY, now);
  }
  if (e == ERR_OK) return 1;
  not_now(s, busy);
  return 0;
}

static void on_password(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  const visitor *v = visitor_of(s);
  account_row row;
  err e;
  (void)tag;
  if (how != ASK_ANSWERED) return;
  e = account_named(db_main(sn->d), v->name, strlen(v->name), &row);
  if (e != ERR_OK && e != ERR_NOT_FOUND) {
    log_error("an account cannot be read: %s", err_text(e));      /* not the name: it may be a password */
    not_now(s, broken);
    ask_name(sn, s);
  } else if (!check_it(sn, s, FOR_SIGN_IN, e == ERR_OK ? &row : NULL, p, n) && s->state != SESS_CLOSING) ask_name(sn, s);
  sys_wipe(&row, sizeof row);
}

/* One session for each account: the older one ends, its character stays. */
static void take_over(signin *sn, account *a)
{
  session *o = net_session(sn->net, a->session);
  visitor *v = o ? visitor_of(o) : NULL;
  a->session = 0;
  if (!v || v->acc != a) return;
  sn->let_go(sn->ctx, o);
  v->acc = NULL;
  o->account[0] = 0;
  session_close(o, "You have signed in from somewhere else, so this connection ends.", time_mono_ms());
}

void signin_level(signin *sn, account *a, int32_t level)
{
  session *s = net_session(sn->net, a->session);
  character *c = character_playing(sn->cs, a->id);
  a->level = level;
  if (c) c->p.level = level;
  if (s) s->factor = level >= LEVEL_ADMIN ? (unsigned)sn->cfg->v[CFG_RATE_ADMIN_FACTOR] : 1;
}

/* Where a person goes who has nothing left to do before play. */
static void go_on(signin *sn, session *s)
{
  character *c = character_playing(sn->cs, visitor_of(s)->acc->id);
  if (c) sn->take_up(sn->ctx, s, c); else signin_menu(sn, s);
}

static void signed_in(signin *sn, session *s, const account_row *row, int is_new)
{
  visitor *v = visitor_of(s);
  account *a = signin_live(sn, row->a.id);
  char text[200], when[TIME_TEXT_MAX];
  db_job *j;
  if (sn->closed && row->a.level < LEVEL_ADMIN) {
    note(sn, s, row->a.name, "sign-in", "maintenance", "refused");
    session_tell_z(s, "Only the staff can sign in at the moment. Please try again later.");
    session_close(s, sn->closed_text, time_mono_ms());
    return;
  }
  if (a) take_over(sn, a);
  else {
    a = mem_zalloc(MEM_SESSION, sizeof *a);
    if (!a) { sorry(s); return; }
    link_add(&sn->live, &a->all);
  }
  a->id = row->a.id;
  strcpy(a->name, row->a.name);
  a->must_change = row->a.must_change;
  a->muted_until = row->a.muted_until;
  a->created_at = row->a.created_at;
  a->seen_at = row->a.seen_at;
  a->session = s->id;
  v->acc = a;
  strcpy(s->account, a->name);
  session_log(s);
  v->proven_ms = time_mono_ms();
  signin_level(sn, a, row->a.level);
  if (!is_new) note(sn, s, a->name, "sign-in", NULL, "succeeded");      /* the new account has its entry */
  j = audit_job(sn->log);
  if (j) { db_put(j, WRITE_ACCOUNT_SEEN); db_put_int(j, (int64_t)a->id); db_put_int(j, time_wall_sec()); }
  log_info("%s signs in from %s", a->name, s->addr_text);
  if (is_new) (void)snprintf(text, sizeof text, "Your account is ready. Welcome, %s.", a->name);
  else if (a->seen_at > 0) { time_format(a->seen_at, when); (void)snprintf(text, sizeof text, "Welcome back, %s. You were last here on %s UTC.", a->name, when); }
  else (void)snprintf(text, sizeof text, "Welcome, %s.", a->name);
  session_tell_z(s, text);
  if (sn->motd[0]) session_tell_z(s, sn->motd);
  if (a->must_change) {
    session_tell_z(s, "Your password was for one use only. Please choose a new one.");
    ask_new_password(sn, s);
  } else go_on(sn, s);
}

static void sign_in_checked(signin *sn, session *s, const auth_job *j)
{
  account_row row;
  err e = j->result;
  if (e == ERR_OK) {
    /* A moment has passed: the account may be another now. */
    e = account_by_id(db_main(sn->d), j->account_id, &row);
    if (e == ERR_OK && strcmp(row.hash, j->hash) != 0) e = ERR_DENIED;
  }
  if (e == ERR_DENIED || e == ERR_NOT_FOUND) {
    session_tell_z(s, "That name and that password do not belong together.");
    ask_name(sn, s);
  } else if (e != ERR_OK) {
    log_error("a password cannot be checked: %s (account %lu)", err_text(e), UL(j->account_id));
    not_now(s, broken);
    ask_name(sn, s);
  } else if (account_is_locked(&row, time_wall_sec())) {
    char text[400], when[TIME_TEXT_MAX];
    time_format(row.locked_until, when);
    (void)snprintf(text, sizeof text, "This account is locked%s%s.", row.locked_until < 0 ? "" : " until ", row.locked_until < 0 ? "" : when);
    session_tell_z(s, text);
    if (row.lock_reason[0]) {
      buffer b;
      buf_init(&b, MEM_SESSION, 0);
      buf_add_z(&b, "Reason: ");
      text_escape(&b, row.lock_reason, strlen(row.lock_reason));
      if (buf_err(&b) == ERR_OK) session_tell(s, b.data, b.len);
      buf_free(&b);
    }
    note(sn, s, row.a.name, "sign-in", "locked", "refused");
    session_close(s, NULL, time_mono_ms());
  } else {
    if (j->fresh[0]) {
      db_job *w = audit_job(sn->log);
      if (w) {
        db_put(w, WRITE_ACCOUNT_REHASH);
        db_put_int(w, (int64_t)row.a.id);
        db_put_text(w, j->hash, strlen(j->hash));
        db_put_text(w, j->fresh, strlen(j->fresh));
      }
    }
    signed_in(sn, s, &row, 0);
  }
  sys_wipe(&row, sizeof row);
}

/* New accounts and new passwords ------------------------------------------- */

static int may_sign_up(const signin *sn, session *s)
{
  if (sn->closed) { session_tell_z(s, "No new accounts can be made at the moment. Please try again later."); return 0; }
  if (limits_signups(&sn->net->lim, &s->addr, time_mono_ms()) < (unsigned)sn->cfg->v[CFG_RATE_SIGNUPS_PER_IP_HOUR]) return 1;
  session_tell_z(s, "There were many new accounts from your address. Please try again in an hour.");
  return 0;
}

static void on_new_name(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);

static void ask_new_name(signin *sn, session *s)
{
  if (!may_sign_up(sn, s)) { ask_name(sn, s); return; }
  session_set_state(s, SESS_SIGNUP, time_mono_ms());
  ask(sn, s, "Name for your account (your characters get their own names later): ", 0, on_new_name);
}

static void on_new_name(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  account_row row;
  err e;
  (void)tag;
  if (how != ASK_ANSWERED) return;
  trim(&p, &n);
  if (n == 0) { ask_name(sn, s); return; }
  memset(v->name, 0, sizeof v->name);
  if (!player_name_fix(p, n, v->name)) {
    session_tell_z(s, "The name of an account needs 3 to 16 letters and nothing else, and a few words cannot be used.");
    ask_new_name(sn, s);
    return;
  }
  e = account_named(db_main(sn->d), v->name, strlen(v->name), &row);
  sys_wipe(&row, sizeof row);
  if (e == ERR_NOT_FOUND) { ask_new_password(sn, s); return; }
  session_tell_z(s, e == ERR_OK || e == ERR_CORRUPT ? "That name is taken." : broken);
  ask_new_name(sn, s);
}

static void on_new_password(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);
static void on_same_password(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);

/* Signed in or not: the state says which of the two it is for. */
static void ask_new_password(signin *sn, session *s)
{
  session_set_state(s, visitor_of(s)->acc ? SESS_NEW_PASSWORD : SESS_SIGNUP, time_mono_ms());
  session_tell_z(s, "{dim}A password has 12 to 128 characters. A few words that do not belong together are easy to remember and hard to guess.{/}");
  ask(sn, s, "New password: ", 1, on_new_password);
}

static void on_new_password(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  const char *problem;
  (void)tag;
  if (how != ASK_ANSWERED) return;
  /* Nothing at all: rather not. A one-time password must be replaced, though. */
  if (n == 0 && !(v->acc && v->acc->must_change)) {
    if (v->acc) signin_menu(sn, s); else ask_name(sn, s);
    return;
  }
  problem = password_problem(p, n, v->acc ? v->acc->name : v->name);
  if (problem) { session_tell_z(s, problem); ask(sn, s, "New password: ", 1, on_new_password); return; }
  memcpy(v->pass, p, n);
  v->pass_len = n;
  ask(sn, s, "The same password again: ", 1, on_same_password);
}

static void on_same_password(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  account_row row;
  err e = ERR_OK;
  int same = how == ASK_ANSWERED && n == v->pass_len && memcmp(p, v->pass, n) == 0;
  (void)tag;
  wipe_first(v);
  if (how != ASK_ANSWERED) return;
  if (!same) { session_tell_z(s, "Those were not the same."); ask(sn, s, "New password: ", 1, on_new_password); return; }
  if (v->acc) e = account_by_id(db_main(sn->d), v->acc->id, &row);
  if (e == ERR_OK) e = hash_it(sn, s, v->acc ? FOR_CHANGE : FOR_SIGN_UP, v->acc ? &row : NULL, p, n);
  if (v->acc) sys_wipe(&row, sizeof row);
  if (e == ERR_OK) return;
  not_now(s, e == ERR_BUSY ? busy : broken);
  ask(sn, s, "New password: ", 1, on_new_password);
}

static int account_made(void *ctx, db_job *j)
{
  signin *sn = ctx;
  session *s = waiting(sn, j->tag);
  account_row row;
  err e = j->result;
  if (e != ERR_OK && e != ERR_EXISTS) log_error("an account cannot be written: %s (%s)", err_text(e), j->why);
  if (!s) return 0;
  if (e == ERR_OK) e = account_named(db_main(sn->d), visitor_of(s)->name, strlen(visitor_of(s)->name), &row);
  if (e == ERR_OK) { signed_in(sn, s, &row, 1); sys_wipe(&row, sizeof row); return 0; }
  session_tell_z(s, e == ERR_EXISTS ? "Somebody else has just taken that name." : broken);
  ask_new_name(sn, s);
  return 0;
}

static int password_changed(void *ctx, db_job *j)
{
  signin *sn = ctx;
  session *s = waiting(sn, j->tag);
  if (j->result != ERR_OK) log_error("a password cannot be written: %s (%s)", err_text(j->result), j->why);
  if (!s) return 0;
  if (j->result != ERR_OK) {
    session_tell_z(s, "Your new password could not be stored. The old one is still in use.");
    if (visitor_of(s)->acc->must_change) { sorry(s); return 0; }
  } else {
    visitor_of(s)->acc->must_change = 0;
    session_tell_z(s, "Your password is changed.");
  }
  go_on(sn, s);
  return 0;
}

/* The new hash goes into the database together with its audit entry. */
static void store_hash(signin *sn, session *s, const auth_job *j)
{
  const visitor *v = visitor_of(s);
  db_job *w = NULL;
  audit_entry entry;
  err e = j->result;
  if (e == ERR_EXISTS) {
    session_tell_z(s, "That is the password you have now. Please choose another.");
    ask_new_password(sn, s);
    return;
  }
  /* Many connections may have got this far at once. */
  if (e == ERR_OK && !v->acc && !may_sign_up(sn, s)) { ask_name(sn, s); return; }
  if (e == ERR_OK) { w = db_job_new(v->acc ? password_changed : account_made, sn, s->id); if (!w) e = ERR_NOMEM; }
  if (e == ERR_OK) {
    memset(&entry, 0, sizeof entry);
    entry.account = v->name;
    entry.address = s->addr_text;
    entry.action = v->acc ? "password" : "new account";
    entry.outcome = "succeeded";
    if (v->acc) {
      entry.account = v->acc->name;
      db_put(w, WRITE_ACCOUNT_PASSWORD);
      db_put_int(w, (int64_t)v->acc->id);
      db_put_text(w, j->fresh, strlen(j->fresh));
      db_put_int(w, 0);
    } else {
      db_put(w, WRITE_ACCOUNT_ADD);
      db_put_text(w, v->name, strlen(v->name));
      db_put_text(w, j->fresh, strlen(j->fresh));
      db_put_int(w, time_wall_sec());
    }
    audit_put(w, &entry);
    e = db_send(sn->d, w);
    if (e != ERR_OK) db_job_free(w);
    else if (!v->acc) limits_signed_up(&sn->net->lim, &s->addr, time_mono_ms());
  }
  if (e == ERR_OK) return;
  log_error("a new password cannot be stored: %s", err_text(e));
  not_now(s, e == ERR_BUSY ? busy : broken);
  ask_new_password(sn, s);
}

/* What the hashing thread found out ---------------------------------------- */

static void on_auth(void *ctx, auth_job *j)
{
  signin *sn = ctx;
  session *s = j->what == FOR_PROOF ? net_session(sn->net, j->session) : waiting(sn, j->session);
  uint64_t now = time_mono_ms();
  session_log(s);
  if (!j->set) {
    /* A failure counts even if nobody waited for the answer. */
    unsigned failures = brake_end(&sn->guesses, j->name, j->result, now);
    if (j->result == ERR_DENIED) {
      audit_entry entry;
      limits_failed(&sn->net->lim, &j->addr, now);
      memset(&entry, 0, sizeof entry);
      entry.account = j->account_id ? j->name : NULL;     /* a password in place of a name must not be kept */
      entry.address = j->addr_text;
      entry.action = j->what == FOR_CURRENT ? "password" : j->what == FOR_PROOF ? "admin password" : "sign-in";
      entry.target = j->account_id ? NULL : "unknown account";
      entry.target_len = j->account_id ? 0 : strlen(entry.target);
      entry.outcome = "failed";
      audit_note(sn->log, &entry);
      if (failures == 5) log_warn("five failed sign-ins in a row for one name, the last from %s", j->addr_text);
    }
  }
  if (!s) return;
  if (j->what == FOR_PROOF) {
    visitor *v = visitor_of(s);
    s->busy--;
    s->want_prompt = 1;
    if (s->dead || s->state == SESS_CLOSING) return;        /* the session's end ends the rest */
    if (j->result == ERR_OK) v->proven_ms = now;
    else session_tell_z(s, j->result == ERR_DENIED ? "That is not your password." : broken);
    v->proved(v->prove_ctx, s, j->result == ERR_OK);
  } else if (j->what == FOR_SIGN_IN) sign_in_checked(sn, s, j);
  else if (j->what != FOR_CURRENT) store_hash(sn, s, j);
  else if (j->result == ERR_OK) ask_new_password(sn, s);
  else {
    session_tell_z(s, j->result == ERR_DENIED ? "That is not your password." : broken);
    signin_menu(sn, s);
  }
}

/* The account menu --------------------------------------------------------- */

static void on_choice(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);

enum { DO_NEW, DO_DELETE, DO_PASSWORD, DO_SIGN_OUT, DO_ADMIN, DO_COUNT };

static size_t choices(const visitor *v) { return v->row_count + (v->acc->level >= LEVEL_ADMIN ? DO_COUNT : DO_ADMIN); }

static void ask_choice(signin *sn, session *s)
{
  char prompt[40];
  (void)snprintf(prompt, sizeof prompt, "Choose 1-%lu: ", UL(choices(visitor_of(s))));
  ask(sn, s, prompt, 0, on_choice);
}

void signin_menu(signin *sn, session *s)
{
  static const char *const others[DO_COUNT] = { "Make a new character", "Delete a character", "Change your password", "Sign out", "Administration" };
  visitor *v = visitor_of(s);
  buffer b;
  size_t i;
  err e;
  if (s->state == SESS_CLOSING) return;
  session_set_state(s, SESS_ACCOUNT_MENU, time_mono_ms());
  e = characters_of(sn->cs, v->acc->id, v->rows, ARRAY_LEN(v->rows), &v->row_count);
  if (e != ERR_OK) {
    log_error("the characters of %s cannot be read: %s", v->acc->name, err_text(e));
    sorry(s);
    return;
  }
  buf_init(&b, MEM_SESSION, 0);
  buf_addf(&b, "\n{bold}%s{/}\n", v->acc->name);
  for (i = 0; i < v->row_count; i++) {
    char when[TIME_TEXT_MAX];
    time_format(v->rows[i].played_at, when);
    buf_addf(&b, "%3lu  Play {bold}%s{/}%*s{dim}last played %.10s{/}\n", UL(i + 1), v->rows[i].name, (int)(PLAYER_NAME_MAX + 2 - strlen(v->rows[i].name)), "", when);
  }
  for (i = v->row_count; i < choices(v); i++) buf_addf(&b, "%3lu  %s%s", UL(i + 1), others[i - v->row_count], i + 1 < choices(v) ? "\n" : "");
  if (buf_err(&b) == ERR_OK) session_tell(s, b.data, b.len); else not_now(s, broken);
  buf_free(&b);
  ask_choice(sn, s);
}

static void on_doomed_name(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);
static void on_yes(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);
static void on_current(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);

static void sign_out(signin *sn, session *s)
{
  visitor *v = visitor_of(s);
  log_info("%s signs out", v->acc->name);
  forget_account(v->acc);
  v->acc = NULL;
  s->account[0] = 0;
  v->used_ms = 0;
  v->looked_ms = time_mono_ms();
  s->factor = 1;
  session_tell_z(s, "You are signed out.");
  ask_name(sn, s);
}

static const character_row *row_named(const visitor *v, const char *p, size_t n)
{
  size_t i;
  for (i = 0; i < v->row_count; i++) if (same_word(p, n, v->rows[i].name)) return &v->rows[i];
  return NULL;
}

static void on_choice(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  const character_row *row;
  size_t i, number = 0;
  (void)tag;
  if (how != ASK_ANSWERED) return;
  trim(&p, &n);
  if (n == 0) { signin_menu(sn, s); return; }
  row = row_named(v, p, n);
  if (!row) {
    for (i = 0; i < n && i < 4 && p[i] >= '0' && p[i] <= '9'; i++) number = number * 10 + (size_t)(p[i] - '0');
    if (same_word(p, n, "quit")) number = v->row_count + DO_SIGN_OUT + 1;
    else if (i < n || number == 0 || number > choices(v)) {
      session_tell_z(s, "Please type one of the numbers above, or the name of a character.");
      ask_choice(sn, s);
      return;
    }
    if (number <= v->row_count) row = &v->rows[number - 1];
  }
  if (row) { sn->play(sn->ctx, s, row->id); return; }
  switch (number - v->row_count - 1) {
    case DO_NEW:
      if (v->row_count >= (size_t)sn->cfg->v[CFG_ACCOUNT_CHARACTERS_MAX]) {
        session_tell_z(s, "You have as many characters as an account may have.");
        ask_choice(sn, s);
      } else sn->chargen(sn->ctx, s);
      break;
    case DO_DELETE:
      if (v->row_count == 0) { session_tell_z(s, "You have no character."); ask_choice(sn, s); }
      else ask(sn, s, "Which one? Type the whole name, or just press Enter to keep them all: ", 0, on_doomed_name);
      break;
    case DO_PASSWORD:
      session_set_state(s, SESS_NEW_PASSWORD, time_mono_ms());
      ask(sn, s, "Your password now: ", 1, on_current);
      break;
    case DO_ADMIN: ask_choice(sn, s); sn->admin_help(sn->ctx, s); break;
    default: sign_out(sn, s); break;
  }
}

static void on_doomed_name(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  const character_row *row;
  char text[160];
  (void)tag;
  if (how != ASK_ANSWERED) return;
  trim(&p, &n);
  row = row_named(v, p, n);
  if (!row) {
    if (n > 0) session_tell_z(s, "You have no character of that name.");
    signin_menu(sn, s);
    return;
  }
  v->deleting = row->id;
  strcpy(v->deleted, row->name);
  (void)snprintf(text, sizeof text, "%s and everything they carry will be gone for good. Type {bold}yes{/} to go on: ", row->name);
  ask(sn, s, text, 0, on_yes);
}

static void on_yes(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  uint64_t id = v->deleting;
  err e;
  (void)tag;
  v->deleting = 0;
  if (how != ASK_ANSWERED) return;
  trim(&p, &n);
  if (!same_word(p, n, "yes")) { session_tell_z(s, "Nothing was deleted."); signin_menu(sn, s); return; }
  e = character_delete(sn->cs, v->acc->id, id);
  if (e != ERR_OK) {
    log_warn("the character %s cannot be deleted: %s", v->deleted, err_text(e));
    session_tell_z(s, e == ERR_CORRUPT ? "That is not possible, because a part of this character cannot be read. The staff has to repair it first." : broken);
    signin_menu(sn, s);
    return;
  }
  log_info("%s deletes the character %s", v->acc->name, v->deleted);
  note(sn, s, v->acc->name, "delete character", v->deleted, "succeeded");
  v->deleting = id;
  v->deleting_ms = time_mono_ms();
  store_hurry(sn->cs->s);
  session_set_state(s, SESS_WAIT, v->deleting_ms);
}

static void on_current(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  account_row row;
  err e;
  (void)tag;
  if (how != ASK_ANSWERED) return;
  if (n == 0) { signin_menu(sn, s); return; }
  strcpy(v->name, v->acc->name);
  e = account_by_id(db_main(sn->d), v->acc->id, &row);
  if (e != ERR_OK) { not_now(s, broken); signin_menu(sn, s); }
  else if (!check_it(sn, s, FOR_CURRENT, &row, p, n)) signin_menu(sn, s);
  sys_wipe(&row, sizeof row);
}

/* An admin's password, once more ------------------------------------------- */

static void on_proof(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  signin *sn = ctx;
  visitor *v = visitor_of(s);
  account_row row;
  err e;
  (void)tag;
  if (how != ASK_ANSWERED || n == 0) { v->proved(v->prove_ctx, s, 0); return; }
  strcpy(v->name, v->acc->name);
  e = account_by_id(db_main(sn->d), v->acc->id, &row);
  if (e != ERR_OK) not_now(s, broken);
  if (e != ERR_OK || !check_it(sn, s, FOR_PROOF, &row, p, n)) v->proved(v->prove_ctx, s, 0);
  sys_wipe(&row, sizeof row);
}

void signin_prove(signin *sn, session *s, void (*done)(void *ctx, session *s, int ok), void *ctx)
{
  static const char prompt[] = "Your password: ";
  visitor *v = visitor_of(s);
  question *q = question_new(prompt, sizeof prompt - 1);
  v->proved = done;
  v->prove_ctx = ctx;
  if (!q) { not_now(s, broken); done(ctx, s, 0); return; }
  q->secret = 1;
  q->max = PASSWORD_BYTES;
  q->done = on_proof;
  q->ctx = sn;
  q->tag = s->id;
  console_ask_first(s, q);
}

/* Coming, waiting and going ------------------------------------------------ */

void signin_open(signin *sn, session *s)
{
  visitor *v = mem_zalloc(MEM_SESSION, sizeof *v);
  s->user = v;
  if (!v) { sorry(s); return; }
  v->looked_ms = time_mono_ms();
  session_tell_z(s, "{bold}Welcome.{/}");
  ask_name(sn, s);
}

void signin_closed(signin *sn, session *s)
{
  visitor *v = visitor_of(s);
  (void)sn;
  if (!v) return;
  if (v->acc) forget_account(v->acc);
  sys_wipe(v, sizeof *v);
  mem_free(v);
  s->user = NULL;
}

void signin_refused(signin *sn, session *s, const char *p, size_t n)
{
  visitor *v = visitor_of(s);
  audit_entry e;
  size_t len = 0;
  session_tell_z(s, "Unknown command.");
  if (!v || !v->acc) return;
  /* Only the first word. What follows might be anything, even a password. */
  while (len < n && p[len] != ' ') len++;
  memset(&e, 0, sizeof e);
  e.account = v->acc->name;
  e.address = s->addr_text;
  e.action = "command";
  e.target = p;
  e.target_len = len < 80 ? len : 80;
  e.outcome = "refused";
  audit_note(sn->log, &e);
  /* The log must not be filled by somebody who types nothing else. */
  session_charge(s, sn->cfg, 20000u, time_mono_ms());
}

static void check(signin *sn, session *s, uint64_t now)
{
  visitor *v = visitor_of(s);
  uint64_t idle = (uint64_t)sn->cfg->v[CFG_SESSION_IDLE_SEC] * 1000u, login = (uint64_t)sn->cfg->v[CFG_SESSION_LOGIN_SEC] * 1000u;
  if (!v || s->state == SESS_CLOSING) return;
  if (!v->acc) {
    /* While the server works on a password, only the server is slow. */
    if (s->state != SESS_WAIT) v->used_ms += time_since(now, v->looked_ms);
    v->looked_ms = now;
    if (v->used_ms >= login) session_close(s, "The time to sign in is over. Please connect again.", now);
    return;
  }
  if (s->state == SESS_WAIT && v->deleting) {
    int gone = character_is_gone(sn->cs, v->deleting);
    char text[160];
    if (!gone && time_since(now, v->deleting_ms) < STORING_MS) return;
    (void)snprintf(text, sizeof text, gone ? "%s is gone." : "%s will be gone for good as soon as the world can be saved.", v->deleted);
    v->deleting = 0;
    session_tell_z(s, text);
    signin_menu(sn, s);
    return;
  }
  if (s->state != SESS_PLAYING && s->state != SESS_WAIT && time_since(now, s->input_ms) >= idle) session_close(s, "You have been idle for too long.", now);
}

void signin_tick(signin *sn, uint64_t now)
{
  size_t i;
  for (i = 0; i < sn->net->count; i++) check(sn, sn->net->sessions[i], now);
}
