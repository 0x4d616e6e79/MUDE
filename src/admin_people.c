/* SPDX-License-Identifier: GPL-2.0-only */
/* Accounts and characters. */
#include <stdio.h>
#include <string.h>

#include "admin_int.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

#define ROWS_MAX 1000u                 /* what the statements give at most */

static const char last_admin[] = "This is the last admin who can sign in. Make somebody else an admin first.";

static void add_when(buffer *out, int64_t at)
{
  char when[TIME_TEXT_MAX];
  if (at <= 0) { buf_add_z(out, "never"); return; }
  time_format(at, when);
  buf_add_z(out, when);
}

static const char *level_name(int32_t level) { return level >= LEVEL_ADMIN ? "admin" : "player"; }

static void add_until(buffer *out, const char *what, int64_t until)
{
  char text[TIME_TEXT_MAX];
  if (until >= 0 && until <= time_wall_sec()) return;
  until_text(until, text);
  if (out->len && out->data[out->len - 1] != '\t') buf_add_z(out, ", ");
  buf_addf(out, "%s %s", what, text);
}

/* A part of a name, in small letters; what is no letter finds nothing. */
static void take_part(op *o, const cell *c)
{
  size_t i;
  for (i = 0; i < c->n && i < PLAYER_NAME_MAX; i++) o->name[i] = (char)(c->p[i] >= 'A' && c->p[i] <= 'Z' ? c->p[i] + 32 : c->p[i]);
  o->name[i] = 0;
}

/* Lists of accounts -------------------------------------------------------- */

static err prepare_list(op *o)
{
  size_t i;
  int64_t age;
  o->number = o->until = 0;
  o->id = 0;
  o->name[0] = 0;
  for (i = 0; i < o->words; i++) {
    if (word_is(o, i, "admin")) o->number = LEVEL_ADMIN;
    else if (word_is(o, i, "locked")) o->until = time_wall_sec();
    else if (word_is(o, i, "unseen")) {
      if (++i == o->words) return op_say(o, ERR_ARG, "Since when? For example: unseen 30d");
      if (word_duration(o, i, &age) != ERR_OK) return ERR_ARG;
      if (age > 0) o->id = (uint64_t)(time_wall_sec() - age);
    } else if (o->name[0]) return op_say(o, ERR_ARG, "Only one part of a name, please.");
    else take_part(o, &o->word[i]);
  }
  return ERR_OK;
}

static err find_accounts(db_job *j, db_conn *c)
{
  const op *o = j->ctx;
  db_rows q;
  err e;
  db_ask(&q, c, READ_ACCOUNTS_LIKE);
  db_ask_text(&q, o->name, strlen(o->name));
  db_ask_int(&q, o->number);
  db_ask_int(&q, o->until);
  db_ask_int(&q, (int64_t)o->id);
  while ((e = db_next(&q)) == ERR_OK) {
    size_t n;
    const char *name = db_text(&q, 0, &n);
    add_escaped(&j->report, name, n);
    buf_addf(&j->report, "\t%s\t%ld\t", level_name((int32_t)db_int(&q, 1)), (long)db_int(&q, 5));
    add_when(&j->report, db_int(&q, 4));
    buf_add_c(&j->report, '\t');
    add_until(&j->report, "locked", db_int(&q, 2));
    add_until(&j->report, "muted", db_int(&q, 3));
    buf_add_c(&j->report, '\n');
  }
  db_end(&q);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

/* The report holds rows; a table takes their place. */
static size_t to_table(op *o, const char *headers)
{
  buffer rows = o->out;
  size_t i, n = 0;
  buf_init(&o->out, MEM_GENERAL, 0);
  for (i = 0; i < rows.len; i++) if (rows.data[i] == '\n') n++;
  if (buf_err(&rows) == ERR_OK) add_table(o, headers, rows.data, rows.len); else o->out.failed = ERR_NOMEM;
  buf_free(&rows);
  if (n >= ROWS_MAX) (void)op_say(o, ERR_OK, "These are the first %lu only.", UL(n));
  return n;
}

static void show_accounts(op *o)
{
  if (o->read == ERR_OK && to_table(o, "Account\tLevel\tCharacters\tLast seen (UTC)\tState") == 0) (void)op_say(o, ERR_OK, "No account fits.");
  op_end(o, o->read);
}

static void list_accounts(op *o) { op_load(o, find_accounts, show_accounts); }

/* One account -------------------------------------------------------------- */

/* Their names, those that are not stored yet included. */
static err characters_text(op *o, buffer *out, size_t *n)
{
  character_row *rows = mem_alloc(MEM_GENERAL, VISITOR_CHARACTERS * sizeof *rows);
  size_t i;
  err e = rows ? characters_of(o->a->cs, o->row.a.id, rows, VISITOR_CHARACTERS, n) : ERR_NOMEM;
  for (i = 0; e == ERR_OK && i < *n; i++) buf_addf(out, "%s%s", i == 0 ? "" : i + 1 == *n ? " and " : ", ", rows[i].name);
  mem_free(rows);
  return e;
}

static err prepare_account(op *o) { return word_account(o, 0, &o->row); }

static err read_account(db_job *j, db_conn *c)
{
  const op *o = j->ctx;
  db_rows q;
  err e;
  size_t n;
  const char *p;
  unsigned some = 0;
  db_ask(&q, c, READ_FAILED_SIGN_INS);
  db_ask_text(&q, o->row.a.name, strlen(o->row.a.name));
  while ((e = db_next(&q)) == ERR_OK) {
    buf_add_z(&j->report, "Failed sign-in\t");
    add_when(&j->report, db_int(&q, 0));
    buf_add_z(&j->report, " UTC from ");
    p = db_text(&q, 1, &n);
    add_escaped(&j->report, p, n);
    buf_add_c(&j->report, '\n');
  }
  db_end(&q);
  if (e != ERR_NOT_FOUND) return e;
  db_ask(&q, c, READ_NOTES);
  db_ask_int(&q, (int64_t)o->row.a.id);
  while ((e = db_next(&q)) == ERR_OK) some++;
  db_end(&q);
  if (some) buf_addf(&j->report, "Staff notes\t%u, see @account note %s\n", some, o->row.a.name);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

static void show_account(op *o)
{
  const account_row *r = &o->row;
  const session *s = session_of_account(o->a, r->a.id);
  size_t n;
  buffer b, more = o->out;
  if (o->read != ERR_OK) { op_end(o, o->read); return; }
  buf_init(&o->out, MEM_GENERAL, 0);
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "Account\t{bold}%s{/}, %s\nState\t", r->a.name, level_name(r->a.level));
  add_until(&b, "locked", r->locked_until);
  if (account_is_locked(r, time_wall_sec()) && r->lock_reason[0]) { buf_add_z(&b, " ("); add_escaped(&b, r->lock_reason, strlen(r->lock_reason)); buf_add_z(&b, ")"); }
  add_until(&b, "muted", r->a.muted_until);
  if (r->a.must_change) { if (b.data && b.data[b.len - 1] != '\t') buf_add_z(&b, ", "); buf_add_z(&b, "has a one-time password"); }
  if (b.data && b.data[b.len - 1] == '\t') buf_add_z(&b, "good");
  buf_add_z(&b, "\nCreated (UTC)\t");
  add_when(&b, r->a.created_at);
  buf_add_z(&b, "\nLast seen (UTC)\t");
  if (s) buf_addf(&b, "signed in now, session %lu from %s", UL(s->id), s->addr_text); else add_when(&b, r->a.seen_at);
  buf_add_z(&b, "\nCharacters\t");
  if (characters_text(o, &b, &n) != ERR_OK) buf_add_z(&b, "{bold red}cannot be read{/}"); else if (n == 0) buf_add_z(&b, "none");
  buf_add_c(&b, '\n');
  buf_add(&b, more.data ? more.data : "", more.len);
  if (buf_err(&more) != ERR_OK) b.failed = ERR_NOMEM;
  if (buf_err(&b) == ERR_OK) add_table(o, NULL, b.data, b.len); else o->out.failed = ERR_NOMEM;
  buf_free(&b);
  buf_free(&more);
  op_end(o, ERR_OK);
}

static void run_show(op *o) { op_load(o, read_account, show_account); }

/* New accounts and passwords ----------------------------------------------- */

static err new_name(op *o, size_t i, const char *what)
{
  memset(o->name, 0, sizeof o->name);
  if (player_name_fix(o->word[i].p, o->word[i].n, o->name)) return ERR_OK;
  return op_say(o, ERR_ARG, "The name of %s needs 3 to 16 letters and nothing else, and a few words cannot be used.", what);
}

static err account_name_free(op *o)
{
  account_row other;
  err e = account_named(db_main(o->a->d), o->name, strlen(o->name), &other);
  sys_wipe(&other, sizeof other);
  if (e == ERR_NOT_FOUND) return ERR_OK;
  return op_say(o, e == ERR_OK || e == ERR_CORRUPT ? ERR_EXISTS : e, "The name %s is taken.", o->name);
}

static err prepare_create(op *o)
{
  err e = new_name(o, 0, "an account");
  return e == ERR_OK ? account_name_free(o) : e;
}

static void say_password(op *o, const char *what)
{
  (void)op_say(o, ERR_OK, "%s Its password, shown only now and good for one sign-in: {bold}%s{/}", what, o->made);
  op_end(o, ERR_OK);
}

static void created(op *o) { log_info("%s made the account %s", o->who, o->name); say_password(o, "The account is ready."); }

static void create_hashed(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  db_put(j, WRITE_ACCOUNT_MAKE);
  db_put_text(j, o->name, strlen(o->name));
  db_put_text(j, o->row.hash, strlen(o->row.hash));
  db_put_int(j, LEVEL_PLAYER);
  db_put_int(j, time_wall_sec());
  op_commit(o, j, 1, created);
}

static void run_create(op *o) { op_password(o, create_hashed); }

static err prepare_password(op *o)
{
  err e = word_account(o, 0, &o->row);
  if (e != ERR_OK) return e;
  buf_addf(&o->effect, "The password of the account %s stops working. You get a new one for a single sign-in, and whoever is signed in with the account is disconnected.", o->row.a.name);
  return ERR_OK;
}

static void password_set(op *o)
{
  log_info("%s gave the account %s a one-time password", o->who, o->row.a.name);
  if (o->row.a.id != o->account) end_account_session(o->a, o->row.a.id, "The staff has changed the password of this account.");
  say_password(o, "The account has a new password.");
}

static void password_hashed(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  db_put(j, WRITE_ACCOUNT_PASSWORD);
  db_put_int(j, (int64_t)o->row.a.id);
  db_put_text(j, o->row.hash, strlen(o->row.hash));
  db_put_int(j, 1);
  op_commit(o, j, 1, password_set);
}

static void run_password(op *o) { op_password(o, password_hashed); }

/* Changing an account ------------------------------------------------------ */

static void put_lock(op *o, db_job *j, int64_t until, const char *reason, size_t n)
{
  db_put(j, WRITE_ACCOUNT_LOCK);
  db_put_int(j, (int64_t)o->row.a.id);
  db_put_int(j, until);
  if (n) db_put_text(j, reason, n); else db_put_null(j);
  o->refusal = last_admin;
}

static err prepare_lock(op *o)
{
  err e = word_account(o, 0, &o->row);
  if (e == ERR_OK) e = word_duration(o, 1, &o->number);
  if (e == ERR_OK) e = not_oneself(o, o->row.a.id);
  if (e != ERR_OK) return e;
  if (o->words > 2 && o->word[2].n >= sizeof o->row.lock_reason) return op_say(o, ERR_ARG, "The reason is too long.");
  buf_addf(&o->effect, "The account %s, %s, cannot sign in %s%.*s. Whoever is signed in with it is disconnected, and its character leaves the world.", o->row.a.name,
           level_name(o->row.a.level), o->number < 0 ? "" : "for ", (int)o->word[1].n, o->word[1].p);
  return ERR_OK;
}

static void locked(op *o)
{
  log_info("%s locked the account %s", o->who, o->row.a.name);
  end_account_session(o->a, o->row.a.id, "This account has been locked.");
  op_end(o, ERR_OK);
}

static void run_lock(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  put_lock(o, j, until_of(o->number), o->words > 2 ? o->word[2].p : NULL, o->words > 2 ? o->word[2].n : 0);
  op_commit(o, j, 1, locked);
}

static err prepare_unlock(op *o)
{
  err e = word_account(o, 0, &o->row);
  if (e != ERR_OK) return e;
  if (!account_is_locked(&o->row, time_wall_sec())) return op_say(o, ERR_NOT_FOUND, "The account %s is not locked.", o->row.a.name);
  buf_addf(&o->effect, "The account %s can sign in again.", o->row.a.name);
  return ERR_OK;
}

static void over(op *o) { op_end(o, ERR_OK); }

static void run_unlock(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  put_lock(o, j, 0, NULL, 0);
  op_commit(o, j, 1, over);
}

static err prepare_mute(op *o)
{
  err e = word_account(o, 0, &o->row);
  if (e == ERR_OK) e = word_duration(o, 1, &o->number);
  if (e == ERR_OK) o->until = until_of(o->number);
  return e;
}

static err prepare_unmute(op *o)
{
  o->until = 0;
  return word_account(o, 0, &o->row);
}

/* Who is there now is told, and is muted at once. */
static void muted(op *o)
{
  account *acc = signin_live(o->a->sn, o->row.a.id);
  character *c = character_playing(o->a->cs, o->row.a.id);
  session *s = session_of_account(o->a, o->row.a.id);
  if (acc) acc->muted_until = o->until;
  if (c) c->p.muted_until = o->until;
  if (s) {
    char text[400], until[TIME_TEXT_MAX];
    buffer reason;
    until_text(o->until, until);
    buf_init(&reason, MEM_GENERAL, 0);
    if (o->words > 2) add_escaped(&reason, o->word[2].p, o->word[2].n);
    buf_add_c(&reason, 0);
    if (o->until == 0) strcpy(text, "You may speak again.");
    else (void)snprintf(text, sizeof text, "The staff has muted you %s.%s%.250s", until, reason.len > 1 ? " Reason: " : "", reason.data ? reason.data : "");
    session_tell_z(s, text);
    buf_free(&reason);
  }
  op_end(o, ERR_OK);
}

static void run_mute(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  db_put(j, WRITE_ACCOUNT_MUTE);
  db_put_int(j, (int64_t)o->row.a.id);
  db_put_int(j, o->until);
  op_commit(o, j, 1, muted);
}

static err prepare_level(op *o)
{
  err e = word_account(o, 0, &o->row);
  if (e != ERR_OK) return e;
  if (word_is(o, 1, "admin")) o->number = LEVEL_ADMIN;
  else if (word_is(o, 1, "player")) o->number = LEVEL_PLAYER;
  else return op_say(o, ERR_ARG, "The level is player or admin.");
  if (o->number < LEVEL_ADMIN) e = not_oneself(o, o->row.a.id);
  if (e != ERR_OK) return e;
  if (o->row.a.level == o->number) return op_say(o, ERR_EXISTS, "The account %s has this level already.", o->row.a.name);
  if (o->number == LEVEL_ADMIN) buf_addf(&o->effect, "The account %s becomes an admin and can then do everything that you can do.", o->row.a.name);
  else buf_addf(&o->effect, "The account %s is no longer an admin, beginning with its next command.", o->row.a.name);
  return ERR_OK;
}

static void level_set(op *o)
{
  account *acc = signin_live(o->a->sn, o->row.a.id);
  character *c = character_playing(o->a->cs, o->row.a.id);
  log_warn("%s made the account %s: %s", o->who, o->row.a.name, level_name((int32_t)o->number));
  if (acc) signin_level(o->a->sn, acc, (int32_t)o->number);
  if (c) c->p.level = (int32_t)o->number;
  check_watchers(o->a);
  op_end(o, ERR_OK);
}

static void run_level(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  db_put(j, WRITE_ACCOUNT_LEVEL);
  db_put_int(j, (int64_t)o->row.a.id);
  db_put_int(j, o->number);
  o->refusal = last_admin;
  op_commit(o, j, 1, level_set);
}

static err prepare_rename(op *o)
{
  err e = word_account(o, 0, &o->row);
  if (e == ERR_OK) e = new_name(o, 1, "an account");
  if (e == ERR_OK) e = account_name_free(o);
  if (e == ERR_OK) buf_addf(&o->effect, "The account %s is called %s from now on and signs in with that name.", o->row.a.name, o->name);
  return e;
}

static void renamed(op *o)
{
  account *acc = signin_live(o->a->sn, o->row.a.id);
  session *s = session_of_account(o->a, o->row.a.id);
  if (acc) strcpy(acc->name, o->name);
  if (s) strcpy(s->account, o->name);
  if (s && s->id != o->session) {
    char text[120];
    (void)snprintf(text, sizeof text, "The staff has renamed your account. Sign in as %s from now on.", o->name);
    session_tell_z(s, text);
  }
  op_end(o, ERR_OK);
}

static void run_rename(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  db_put(j, WRITE_ACCOUNT_RENAME);
  db_put_int(j, (int64_t)o->row.a.id);
  db_put_text(j, o->name, strlen(o->name));
  op_commit(o, j, 1, renamed);
}

/* Deleting an account ------------------------------------------------------ */

static err prepare_delete(op *o)
{
  size_t n;
  err e = word_account(o, 0, &o->row);
  if (e == ERR_OK) e = not_oneself(o, o->row.a.id);
  if (e != ERR_OK) return e;
  buf_addf(&o->effect, "The account %s, %s, is deleted for good, with ", o->row.a.name, level_name(o->row.a.level));
  e = characters_text(o, &o->effect, &n);
  if (e != ERR_OK) return op_say(o, e, "Its characters cannot be read.");
  buf_add_z(&o->effect, n ? " and everything they have." : "no characters.");
  return ERR_OK;
}

static void put_delete(void *ctx, db_job *j)
{
  const op *o = ctx;
  db_put(j, WRITE_ACCOUNT_DELETE);
  db_put_int(j, (int64_t)o->row.a.id);
}

/* It is locked by now, so nothing new can happen to it. All characters must be
 * readable before the first one goes. */
static void delete_rest(op *o)
{
  static const char left[] = "The account stays, but it is locked.";
  uint64_t id = o->row.a.id;
  character_row *rows = mem_alloc(MEM_GENERAL, VISITOR_CHARACTERS * sizeof *rows);
  err e = rows ? ERR_OK : ERR_NOMEM;
  size_t i, n;
  end_account_session(o->a, id, "This account has been deleted.");
  if (e == ERR_OK && op_store_fails(o)) { mem_free(rows); return; }
  do {
    character *c;
    n = 0;
    if (e == ERR_OK) e = characters_of(o->a->cs, id, rows, VISITOR_CHARACTERS, &n);
    for (i = 0; i < n && e == ERR_OK; i++) {
      e = character_fetch(o->a->cs, id, rows[i].id, &c);
      if (e != ERR_OK) (void)op_say(o, e, "%s cannot be read.", rows[i].name);
    }
    for (i = 0; i < n && e == ERR_OK; i++) e = character_delete(o->a->cs, id, rows[i].id);
  } while (e == ERR_OK && n == VISITOR_CHARACTERS);
  mem_free(rows);
  if (e != ERR_OK) { (void)op_say(o, e, "%s: %s", left, err_text(e)); op_end(o, e); return; }
  log_warn("%s deleted the account %s", o->who, o->row.a.name);
  o->after = NULL;
  op_ride(o, put_delete, 0);
}

static void run_delete(op *o)
{
  static const char reason[] = "It is being deleted.";
  db_job *j;
  if (op_store_fails(o)) return;
  j = op_job(o);
  if (!j) return;
  put_lock(o, j, -1, reason, sizeof reason - 1);
  op_commit(o, j, 0, delete_rest);
}

/* Notes -------------------------------------------------------------------- */

static err prepare_note(op *o) { o->view = o->words < 2; return word_account(o, 0, &o->row); }

static err read_notes(db_job *j, db_conn *c)
{
  const op *o = j->ctx;
  db_rows q;
  err e;
  db_ask(&q, c, READ_NOTES);
  db_ask_int(&q, (int64_t)o->row.a.id);
  while ((e = db_next(&q)) == ERR_OK) {
    size_t n;
    const char *p;
    add_when(&j->report, db_int(&q, 0));
    buf_add_c(&j->report, '\t');
    p = db_text(&q, 1, &n);
    add_escaped(&j->report, p, n);
    buf_add_c(&j->report, '\t');
    p = db_text(&q, 2, &n);
    add_escaped(&j->report, p, n);
    buf_add_c(&j->report, '\n');
  }
  db_end(&q);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

static void show_notes(op *o)
{
  if (o->read == ERR_OK && to_table(o, "When (UTC)\tBy\tNote") == 0) (void)op_say(o, ERR_OK, "There are no notes about %s.", o->row.a.name);
  op_end(o, o->read);
}

static void run_note(op *o)
{
  db_job *j;
  if (o->view) { op_load(o, read_notes, show_notes); return; }
  j = op_job(o);
  if (!j) return;
  db_put(j, WRITE_NOTE_ADD);
  db_put_int(j, (int64_t)o->row.a.id);
  db_put_text(j, o->who, strlen(o->who));
  db_put_int(j, time_wall_sec());
  db_put_text(j, o->word[1].p, o->word[1].n);
  op_commit(o, j, 1, over);
}

/* Characters --------------------------------------------------------------- */

static err prepare_char_list(op *o) { if (o->words) take_part(o, &o->word[0]); return ERR_OK; }

static err find_characters(db_job *j, db_conn *c)
{
  const op *o = j->ctx;
  db_rows q;
  err e;
  db_ask(&q, c, READ_CHARACTERS_LIKE);
  db_ask_text(&q, o->name, strlen(o->name));
  while ((e = db_next(&q)) == ERR_OK) {
    size_t n;
    const char *p = db_text(&q, 0, &n);
    add_escaped(&j->report, p, n);
    buf_add_c(&j->report, '\t');
    p = db_text(&q, 1, &n);
    add_escaped(&j->report, p, n);
    buf_addf(&j->report, "\t%ld %ld %ld\t", (long)db_int(&q, 2), (long)db_int(&q, 3), (long)db_int(&q, 4));
    add_when(&j->report, db_int(&q, 5));
    buf_add_c(&j->report, '\n');
  }
  db_end(&q);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

static void show_characters(op *o)
{
  if (o->read == ERR_OK && to_table(o, "Character\tAccount\tPlace\tLast saved (UTC)") == 0) (void)op_say(o, ERR_OK, "No character fits.");
  op_end(o, o->read);
}

static void load_characters(op *o) { op_load(o, find_characters, show_characters); }

/* What has just been made or renamed is stored first, so that it is found. */
static void list_characters(op *o)
{
  const store *st = o->a->st;
  if (st->failed || !store_is_dirty(st)) { load_characters(o); return; }
  o->after = load_characters;
  op_ride(o, NULL, 0);
}

static err prepare_char(op *o) { return word_character(o, 0, &o->c); }

/* The account of o->c, for the text only. */
static const char *owner_name(op *o)
{
  account_row *r = &o->other;
  if (account_by_id(db_main(o->a->d), o->c.account_id, r) != ERR_OK) return "an account that cannot be read";
  sys_wipe(r->hash, sizeof r->hash);
  return r->a.name;
}

static void show_character(op *o)
{
  buffer b;
  character *c;
  err e;
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "Character\t{bold}%s{/}, #%lu\nAccount\t%s\nPlace\t", o->c.name, UL(o->c.id), owner_name(o));
  add_place(&b, &o->c.at);
  buf_add_z(&b, "\nLast played (UTC)\t");
  if (o->c.online) buf_add_z(&b, "in the world now"); else add_when(&b, o->c.played_at);
  buf_add_c(&b, '\n');
  if (buf_err(&b) == ERR_OK) add_table(o, NULL, b.data, b.len);
  buf_free(&b);
  e = character_fetch(o->a->cs, o->c.account_id, o->c.id, &c);
  if (e == ERR_OK) { buf_add_z(&o->out, "\nIt carries:\n"); add_contents(&o->out, o->a->w, c->p.body); }
  else (void)op_say(o, e, "\n{bold red}What it carries cannot be read: %s.{/}", err_text(e));
  op_end(o, e);
}

static err prepare_char_rename(op *o)
{
  err e = word_character(o, 0, &o->c);
  if (e == ERR_OK) e = new_name(o, 1, "a character");
  if (e != ERR_OK) return e;
  if (!character_name_free(o->a->cs, o->name, strlen(o->name))) return op_say(o, ERR_EXISTS, "The name %s is taken.", o->name);
  buf_addf(&o->effect, "The character %s is called %s from now on.", o->c.name, o->name);
  return ERR_OK;
}

static err fetch(op *o, character **c)
{
  err e = character_fetch(o->a->cs, o->c.account_id, o->c.id, c);
  if (e != ERR_OK) { (void)op_say(o, e, "%s cannot be read, so nothing was changed: %s.", o->c.name, err_text(e)); op_end(o, e); }
  return e;
}

static void tell_player(const character *c, const char *text)
{
  if (c->p.user) session_tell_z(c->p.user, text);
}

static void run_char_rename(op *o)
{
  character *c;
  char text[120];
  err e;
  if (op_store_fails(o) || fetch(o, &c) != ERR_OK) return;
  e = character_rename(o->a->cs, c, o->name, strlen(o->name));
  if (e != ERR_OK) { op_end(o, e); return; }
  (void)snprintf(text, sizeof text, "The staff has renamed you. You are %s now.", o->name);
  tell_player(c, text);
  op_ride(o, NULL, 0);
}

static err prepare_transfer(op *o)
{
  character_row *rows;
  size_t n = 0;
  err e = word_character(o, 0, &o->c);
  if (e == ERR_OK) e = word_account(o, 1, &o->row);
  if (e != ERR_OK) return e;
  if (o->row.a.id == o->c.account_id) return op_say(o, ERR_EXISTS, "%s belongs to that account already.", o->c.name);
  if (account_is_locked(&o->row, time_wall_sec())) return op_say(o, ERR_BLOCKED, "The account %s is locked.", o->row.a.name);
  rows = mem_alloc(MEM_GENERAL, VISITOR_CHARACTERS * sizeof *rows);
  e = rows ? characters_of(o->a->cs, o->row.a.id, rows, VISITOR_CHARACTERS, &n) : ERR_NOMEM;
  mem_free(rows);
  if (e != ERR_OK) return op_say(o, e, "The characters of that account cannot be read.");
  if (n >= (size_t)o->a->cfg->v[CFG_ACCOUNT_CHARACTERS_MAX]) return op_say(o, ERR_FULL, "The account %s has as many characters as it may have.", o->row.a.name);
  buf_addf(&o->effect, "The character %s goes from the account %s to the account %s, with everything it has.", o->c.name, owner_name(o), o->row.a.name);
  if (o->c.online) buf_add_z(&o->effect, " It leaves the world first.");
  return ERR_OK;
}

/* Out of the world, if it is there. Returns the session that played it: its
 * menu comes after the change, or it would show what is no longer true. */
static session *take_out(op *o)
{
  pc *p = world_pc(o->a->w, o->c.id);
  return p ? o->a->send_away(o->a->ctx, character_of(p)) : NULL;
}

static void to_menu(admin *a, session *s, const char *text)
{
  if (!s) return;
  if (text) session_tell_z(s, text);
  signin_menu(a->sn, s);
}

static void run_transfer(op *o)
{
  admin *a = o->a;                                         /* o may be over before the menu comes */
  character *c;
  session *s;
  if (op_store_fails(o)) return;
  s = take_out(o);
  if (fetch(o, &c) != ERR_OK) { to_menu(a, s, NULL); return; }
  character_give_to(o->a->cs, c, o->row.a.id);
  to_menu(a, s, "The staff has given this character to another account.");
  log_info("%s gave the character %s to the account %s", o->who, o->c.name, o->row.a.name);
  op_ride(o, NULL, 0);
}

static err prepare_char_move(op *o)
{
  unsigned blocks;
  err e = word_character(o, 0, &o->c);
  if (e == ERR_OK) e = word_place(o, 1, &o->at);
  if (e != ERR_OK) return e;
  e = cell_blocks(o->a->w, &o->at, &blocks);
  if (e != ERR_OK) return op_say(o, e, "That place cannot be read.");
  return ERR_OK;
}

static err move_character(void *ctx)
{
  op *o = ctx;
  pc *p = world_pc(o->a->w, o->c.id);
  return p ? pc_move(o->a->w, p, &o->at) : ERR_NOT_FOUND;
}

static void run_char_move(op *o)
{
  character *c;
  if (o->c.online) { op_world(o, o->c.id, move_character); return; }
  if (op_store_fails(o) || fetch(o, &c) != ERR_OK) return;
  character_put_at(o->a->cs, c, &o->at);
  op_ride(o, NULL, 0);
}

static err need_online(op *o) { return o->c.online ? ERR_OK : op_say(o, ERR_NOT_FOUND, "%s is not in the world.", o->c.name); }

static err prepare_give(op *o)
{
  object *thing;
  err e = word_character(o, 0, &o->c);
  if (e == ERR_OK) e = need_online(o);
  if (e == ERR_OK) e = word_object(o, 1, &thing);
  o->number = 1;
  if (e == ERR_OK && o->words > 2) e = word_number(o, 2, 1, 100000, &o->number);
  if (e != ERR_OK) return e;
  if (!thing->has_def) return op_say(o, ERR_NOT_FOUND, "The script of that object is missing.");
  o->object = (uint32_t)thing->by_id.id;
  return ERR_OK;
}

static err give(void *ctx)
{
  op *o = ctx;
  world *w = o->a->w;
  const pc *p = world_pc(w, o->c.id);
  object *thing = object_by_id(w, o->object);
  ref *r;
  err e;
  if (!p || !thing) return ERR_NOT_FOUND;
  e = ref_create(w, p->body, thing, NULL, (uint64_t)o->number, &r);
  return e;
}

static void run_give(op *o) { op_world(o, 0, give); }

static err prepare_take(op *o)
{
  const pc *p;
  view v;
  err e = word_character(o, 0, &o->c);
  if (e == ERR_OK) e = need_online(o);
  if (e == ERR_OK) e = word_ref(o, 1, &o->id);
  if (e == ERR_OK) e = world_view(o->a->w, o->id, &v);
  if (e != ERR_OK) return e;
  p = world_pc(o->a->w, o->c.id);
  if (!v.r || !p || container_root(v.r->in) != p->body) return op_say(o, ERR_NOT_FOUND, "%s does not have that.", o->c.name);
  buf_addf(&o->effect, "%s loses ", o->c.name);
  add_ref(&o->effect, v.r);
  buf_add_z(&o->effect, v.r->owns && v.r->owns->first ? " and everything in it." : ".");
  return ERR_OK;
}

static err take(void *ctx)
{
  op *o = ctx;
  ref *r = world_ref(o->a->w, o->id);
  return r ? ref_delete(o->a->w, r) : ERR_NOT_FOUND;
}

static void run_take(op *o) { op_world(o, 0, take); }

static err prepare_char_delete(op *o)
{
  const session *s = op_session(o);
  err e = word_character(o, 0, &o->c);
  if (e != ERR_OK) return e;
  if (s && visitor_of(s)->c && visitor_of(s)->c->p.by_id.id == o->c.id) return op_say(o, ERR_DENIED, "You are playing this character. Leave the world first.");
  buf_addf(&o->effect, "The character %s of the account %s is deleted for good, with everything it has.", o->c.name, owner_name(o));
  if (o->c.online) buf_add_z(&o->effect, " It is in the world now.");
  return ERR_OK;
}

static void run_char_delete(op *o)
{
  admin *a = o->a;                                         /* o may be over before the menu comes */
  session *s;
  err e;
  if (op_store_fails(o)) return;
  s = take_out(o);
  e = character_delete(o->a->cs, o->c.account_id, o->c.id);
  to_menu(a, s, e == ERR_OK ? "The staff has deleted this character." : NULL);
  if (e != ERR_OK) { (void)op_say(o, e, "%s is not deleted: %s.", o->c.name, err_text(e)); op_end(o, e); return; }
  log_warn("%s deleted the character %s", o->who, o->c.name);
  op_ride(o, NULL, 0);
}

const admin_command people_commands[] = {
  { "account", "list", A_VIEW, 0, 5, "[part of a name] [admin] [locked] [unseen <duration>]", "Searches the accounts.", "@account list locked", prepare_list, list_accounts },
  { "account", "show", A_VIEW, 1, 1, "<account>", "Everything about one account.", "@account show Alice", prepare_account, run_show },
  { "account", "create", A_PASS | A_SECRET, 1, 1, "<account>", "Makes an account with a one-time password.", "@account create Alice", prepare_create, run_create },
  { "account", "lock", A_ASK | A_REST, 2, 3, "<account> <duration> [reason]", "Blocks sign-in, and disconnects.", "@account lock Bob 7d Spam in the harbor.", prepare_lock, run_lock },
  { "account", "unlock", A_ASK, 1, 1, "<account>", "Allows sign-in again.", NULL, prepare_unlock, run_unlock },
  { "account", "mute", A_REST, 2, 3, "<account> <duration> [reason]", "Its characters cannot speak.", "@account mute Bob 12h", prepare_mute, run_mute },
  { "account", "unmute", 0, 1, 1, "<account>", "They can speak again.", NULL, prepare_unmute, run_mute },
  { "account", "password", A_ASK | A_PASS | A_SECRET, 1, 1, "<account>", "Replaces a lost password with a one-time password.", "@account password Alice", prepare_password, run_password },
  { "account", "level", A_ASK | A_PASS, 2, 2, "<account> <player|admin>", "Makes an admin, or a player again.", "@account level Alice admin", prepare_level, run_level },
  { "account", "rename", A_ASK, 2, 2, "<account> <new name>", "Changes the name of an account.", "@account rename Bob Robert", prepare_rename, run_rename },
  { "account", "delete", A_ASK | A_PASS, 1, 1, "<account>", "Deletes it with all its characters.", "@account delete Bob", prepare_delete, run_delete },
  { "account", "note", A_REST, 1, 2, "<account> [text]", "Shows the notes of the staff, or adds one.", "@account note Bob Warned for the second time.", prepare_note, run_note },
  { "char", "list", A_VIEW, 0, 1, "[part of a name]", "Searches the characters.", "@char list man", prepare_char_list, list_characters },
  { "char", "show", A_ANYWAY, 1, 1, "<char>", "Everything about one character, and what it carries.", "@char show Alice", prepare_char, show_character },
  { "char", "rename", A_ASK, 2, 2, "<char> <new name>", "Changes its name.", "@char rename Bob Robert", prepare_char_rename, run_char_rename },
  { "char", "transfer", A_ASK | A_PASS, 2, 2, "<char> <account>", "Gives it to another account.", "@char transfer Bob Alice", prepare_transfer, run_transfer },
  { "char", "move", 0, 2, 4, "<char> <x> <y> <z>", "Moves it, whether it is in the world or not.", "@char move Bob 98 38 0", prepare_char_move, run_char_move },
  { "char", "give", 0, 2, 3, "<char> <object> [count]", "Makes something that it then carries.", "@char give Bob dagger 2", prepare_give, run_give },
  { "char", "take", A_ASK, 2, 2, "<char> <ref>", "Deletes something that it carries.", "@char take Bob #1234", prepare_take, run_take },
  { "char", "delete", A_ASK | A_PASS, 1, 1, "<char>", "Deletes it with everything it has.", "@char delete Bob", prepare_char_delete, run_char_delete },
  { NULL, NULL, 0, 0, 0, NULL, NULL, NULL, NULL, NULL }
};
