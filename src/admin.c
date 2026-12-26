/* SPDX-License-Identifier: GPL-2.0-only */
#include "admin.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "admin_int.h"
#include "console.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

enum { OP_ASKING, OP_PROVING, OP_NOTING, OP_RUNNING };

#define PROVEN_MS 300000u              /* a password counts this long */
#define ANSWER_MS 120000u
#define PATIENCE_MS 1000u              /* then the session goes on without the answer */
#define OPS_PER_SESSION 5u
#define NOTE_MAX 2000u

static const admin_command *const tables[] = {
  help_commands, server_commands, people_commands, net_commands, world_commands, script_commands
};
static const char *const table_names[] = {
  NULL, "Server", "Accounts and characters", "Sessions and network", "World", "Scripts and logs"
};

#define EACH_OP(a, l) for (l = (a)->ops.next; l != &(a)->ops; l = l->next)
#define OP(l) LINK_OWNER(op, all, l)

/* Ending ------------------------------------------------------------------- */

session *op_session(const op *o)
{
  session *s = net_session(o->a->net, o->session);
  return s && !s->dead && s->state != SESS_CLOSING ? s : NULL;
}

static void let_go_on(op *o)
{
  session *s = net_session(o->a->net, o->session);
  if (!o->waits) return;
  o->waits = 0;
  if (s) { s->busy--; s->want_prompt = 1; }
}

static void drop(op *o)
{
  let_go_on(o);
  link_remove(&o->all);
  if (o->out.data) sys_wipe(o->out.data, o->out.len);
  sys_wipe(o->made, sizeof o->made);
  sys_wipe(&o->row, sizeof o->row);
  buf_free(&o->effect);
  buf_free(&o->out);
  map_run_free(o->maps);
  mem_free(o->line);
  mem_free(o);
}

err op_say(op *o, err e, const char *fmt, ...)
{
  char line[1024];
  va_list ap;
  va_start(ap, fmt);
  (void)vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  buf_add_z(&o->out, line);
  buf_add_c(&o->out, '\n');
  return e;
}

static void answer(op *o, err e)
{
  session *s = op_session(o);
  size_t n;
  if (!s) return;
  if (o->out.len == 0 && e == ERR_OK) buf_add_z(&o->out, "Done.");
  if (o->out.len == 0) buf_addf(&o->out, "That did not work: %s.", err_text(e));
  if (buf_err(&o->out) != ERR_OK) { session_tell_z(s, "There is not enough memory to show the answer."); return; }
  n = o->out.len;
  while (n > 0 && o->out.data[n - 1] == '\n') n--;
  if (o->cmd->flags & A_SECRET) session_tell_private(s, o->out.data, n);
  else console_page_first(s, o->out.data, n);
}

static void entry_of(const op *o, const char *outcome, char action[48], buffer *target, audit_entry *e)
{
  memset(e, 0, sizeof *e);
  (void)snprintf(action, 48, "@%s%s%s", o->cmd->noun, o->cmd->verb ? " " : "", o->cmd->verb ? o->cmd->verb : "");
  buf_init(target, MEM_GENERAL, 0);
  buf_add(target, o->line, o->len);
  if (o->effect.len) {
    if (target->len) buf_add_z(target, " -- ");
    text_strip(target, o->effect.data, o->effect.len);
  }
  if (target->len > NOTE_MAX) {
    size_t n = NOTE_MAX;
    while (n > 0 && ((unsigned char)target->data[n] & 0xc0u) == 0x80u) n--;
    buf_truncate(target, n);
  }
  e->account = o->who;
  e->address = o->from;
  e->action = action;
  e->target = target->data;
  e->target_len = target->len;
  e->outcome = outcome;
}

static const char *outcome_of(err e) { return e == ERR_OK ? "succeeded" : e == ERR_DENIED ? "refused" : "failed"; }

static void put_outcome(const op *o, db_job *j, const char *outcome)
{
  db_put(j, WRITE_AUDIT_OUTCOME);
  db_put_int(j, o->entry);
  db_put_text(j, outcome, strlen(outcome));
}

void op_end(op *o, err e)
{
  if (!(o->cmd->flags & A_VIEW) && !o->view && !o->noted) {
    db_job *j = o->entry ? audit_job(o->a->log) : NULL;
    if (j) put_outcome(o, j, outcome_of(e));
    if (!o->entry) {
      char action[48];
      buffer target;
      audit_entry entry;
      entry_of(o, outcome_of(e), action, &target, &entry);
      if (buf_err(&target) == ERR_OK) audit_note(o->a->log, &entry); else o->a->log->lost++;
      buf_free(&target);
    }
  }
  answer(o, e);
  drop(o);
}

/* Changing things ---------------------------------------------------------- */

int op_store_fails(op *o)
{
  if (!o->a->st->failed) return 0;
  (void)op_say(o, ERR_DB, "Nothing can be stored at the moment, so nothing was changed. See @log server.");
  op_end(o, ERR_DB);
  return 1;
}

static void ride_put(void *ctx, db_job *j)
{
  op *o = ctx;
  if (o->ride_put) o->ride_put(o, j);
  if (o->entry) put_outcome(o, j, outcome_of(o->result));
}

static void ride_done(void *ctx, err e)
{
  op *o = ctx;
  o->noted = o->entry != 0;                               /* in the same batch, now or when it works again */
  if (o->after && (e == ERR_OK || (o->cmd->flags & A_VIEW))) { o->after(o); return; }
  if (e != ERR_OK) (void)op_say(o, e, "{yellow}It is done, but it cannot be stored at the moment (%s). The server keeps trying.{/}", err_text(e));
  op_end(o, o->result);
}

void op_ride(op *o, void (*put)(void *ctx, db_job *j), int first)
{
  o->ride_put = put;
  o->ride.put = ride_put;
  o->ride.done = ride_done;
  o->ride.ctx = o;
  o->ride.first = first;
  store_ride(o->a->st, &o->ride);
}

void op_world(op *o, uint64_t actor, err (*fn)(void *ctx))
{
  err e;
  if (op_store_fails(o)) return;
  e = world_command(o->a->w, actor, 0, fn, o);
  if (e == ERR_OK) { op_ride(o, NULL, 0); return; }
  (void)op_say(o, e, "Nothing was changed: %s.", err_text(e));
  op_end(o, e);
}

static int committed(void *ctx, db_job *j)
{
  op *o = ctx;
  err e = j->result;
  if (e == ERR_OK) { o->noted = o->last && o->entry; o->after(o); return 0; }
  if (e == ERR_NOT_FOUND && o->refusal) { (void)op_say(o, ERR_DENIED, "%s", o->refusal); op_end(o, ERR_DENIED); return 0; }
  log_error("an admin command cannot be stored: %s (%s)", err_text(e), j->why);
  if (o->out.len == 0) (void)op_say(o, e, "Nothing was changed: %s.", err_text(e));
  op_end(o, e);
  return 0;
}

db_job *op_job(op *o)
{
  db_job *j = db_job_new(committed, o, 0);
  if (!j) op_end(o, ERR_NOMEM);
  return j;
}

void op_commit(op *o, db_job *j, int last, void (*after)(op *o))
{
  err e;
  o->after = after;
  o->last = last;
  if (o->entry && last) put_outcome(o, j, "succeeded");
  e = db_send(o->a->d, j);
  if (e == ERR_OK) return;
  db_job_free(j);
  op_end(o, e);
}

static int loaded(void *ctx, db_job *j)
{
  op *o = ctx;
  o->read = j->result;
  buf_add(&o->out, j->report.data ? j->report.data : "", j->report.len);
  if (buf_err(&j->report) != ERR_OK) o->out.failed = ERR_NOMEM;
  if (o->after) o->after(o); else op_end(o, o->read);
  return 0;
}

void op_load(op *o, err (*work)(db_job *j, db_conn *c), void (*after)(op *o))
{
  db_job *j = db_job_new(loaded, o, 0);
  err e = j ? ERR_OK : ERR_NOMEM;
  o->after = after;
  if (j) { j->work = work; e = db_send_loader(o->a->d, j); }
  if (e == ERR_OK) return;
  db_job_free(j);
  op_end(o, e);
}

static void hashed(void *ctx, auth_job *j)
{
  op *o = ctx;
  if (j->result != ERR_OK) { op_end(o, j->result); return; }
  strcpy(o->row.hash, j->fresh);
  o->after(o);
}

void op_password(op *o, void (*after)(op *o))
{
  auth_job *j = auth_job_new();
  err e = j ? password_make(o->made) : ERR_NOMEM;
  o->after = after;
  if (e == ERR_OK) {
    j->pass_len = strlen(o->made);
    memcpy(j->pass, o->made, j->pass_len);
    j->set = 1;
    j->memory_kb = (uint32_t)o->a->cfg->v[CFG_AUTH_MEMORY_KB];
    j->passes = (uint32_t)o->a->cfg->v[CFG_AUTH_PASSES];
    j->done = hashed;
    j->ctx = o;
    e = auth_send(o->a->hasher, j);
  }
  if (e == ERR_OK) return;
  if (j) auth_job_free(j);
  op_end(o, e);
}

/* Before it runs ----------------------------------------------------------- */

static void proceed(op *o);

/* The one place that says who may do anything. Asked again before every step. */
static err may(const admin *a, const session *s, const op *o)
{
  const visitor *v = visitor_of(s);
  if (!v || !v->acc || v->acc->level < LEVEL_ADMIN || (o && v->acc->id != o->account)) return ERR_DENIED;
  if (a->cfg->v[CFG_ADMIN_REQUIRE_TLS] && !s->secure) return ERR_BLOCKED;
  if (s->state != SESS_PLAYING && s->state != SESS_ACCOUNT_MENU) return ERR_BUSY;
  if (o && (o->cmd->flags & A_PLAY) && !(s->state == SESS_PLAYING && v->c)) return ERR_NOT_FOUND;
  return ERR_OK;
}

/* What it does could not be stored. Said before any question is asked. */
static err can_store(op *o)
{
  if ((o->cmd->flags & (A_VIEW | A_ANYWAY)) || o->view || !o->a->st->failed) return ERR_OK;
  buf_clear(&o->out);
  return op_say(o, ERR_DB, "Nothing can be stored at the moment, so nothing was changed. See @log server.");
}

/* Everything can have changed while the op was waiting. 0 when it is over. */
static int refresh(op *o, int last)
{
  session *s = op_session(o);
  buffer before;
  err e;
  int same;
  if (!s) { op_end(o, ERR_CLOSED); return 0; }
  buf_clear(&o->out);
  e = may(o->a, s, o);
  if (e != ERR_OK) {
    (void)op_say(o, e, e == ERR_DENIED ? "Unknown command." : e == ERR_BLOCKED ? "Admin commands need a secure connection." :
                       e == ERR_NOT_FOUND ? "This needs a character in the world." : "Not at this moment.");
    op_end(o, e == ERR_BLOCKED ? ERR_DENIED : e);
    return 0;
  }
  before = o->effect;
  buf_init(&o->effect, MEM_GENERAL, 0);
  e = o->cmd->prepare ? o->cmd->prepare(o) : ERR_OK;
  if (e == ERR_OK && buf_err(&o->effect) != ERR_OK) e = ERR_NOMEM;
  same = before.len == o->effect.len && (before.len == 0 || memcmp(before.data, o->effect.data, before.len) == 0);
  buf_free(&before);
  if (e == ERR_OK) e = can_store(o);
  if (e == ERR_OK && !same && last) e = op_say(o, ERR_BUSY, "Something has changed meanwhile, so nothing was done. Please try again.");
  if (e != ERR_OK) { op_end(o, e); return 0; }
  if (!same) o->agreed = 0;
  return 1;
}

static void on_answer(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n)
{
  op *o = ctx;
  (void)tag;
  while (n > 0 && p[n - 1] == ' ') n--;
  if (how != ASK_ANSWERED || n != 3 || memcmp(p, "yes", 3) != 0) {
    if (how != ASK_CLOSED) session_tell_z(s, "Nothing was done.");
    drop(o);
    return;
  }
  o->agreed = 1;
  if (refresh(o, 0)) proceed(o);
}

static void ask(op *o, session *s)
{
  static const char prompt[] = "Type yes to do it: ";
  question *q = question_new(prompt, sizeof prompt - 1);
  buf_add(&o->out, o->effect.data ? o->effect.data : "", o->effect.len);
  if (q && buf_err(&o->out) == ERR_OK) q->before = str_in(MEM_SESSION, o->out.data ? o->out.data : "", o->out.len);
  if (!q || !q->before) { question_free(q); op_end(o, ERR_NOMEM); return; }
  q->deadline_ms = time_mono_ms() + ANSWER_MS;
  q->done = on_answer;
  q->ctx = o;
  o->phase = OP_ASKING;
  console_ask_first(s, q);
}

static void proved(void *ctx, session *s, int ok)
{
  op *o = ctx;
  (void)s;
  if (!ok) { (void)op_say(o, ERR_DENIED, "Nothing was done."); op_end(o, ERR_DENIED); return; }
  if (refresh(o, 0)) proceed(o);
}

static void run(op *o)
{
  o->phase = OP_RUNNING;
  o->begun_ms = time_mono_ms();
  if (o->cmd->flags & A_LONG) let_go_on(o);
  buf_clear(&o->out);                                     /* what prepare remarked */
  o->cmd->run(o);
}

/* While nothing can be stored, an admin still has to be able to look after it
 * or to stop the server. The log has it then, and the entry follows. */
static int goes_unnoted(const op *o)
{
  char action[48];
  buffer target;
  audit_entry entry;
  if (!(o->cmd->flags & A_ANYWAY)) return 0;
  entry_of(o, "", action, &target, &entry);
  log_warn("%s from %s: %s %.*s (not in the audit log yet)", o->who, o->from, action, (int)(target.len < 400 ? target.len : 400), target.data ? target.data : "");
  buf_free(&target);
  return 1;
}

/* The entry is stored before anything happens. */
static int noted(void *ctx, db_job *j)
{
  op *o = ctx;
  if (j->result != ERR_OK && goes_unnoted(o)) {
    if (refresh(o, 1)) run(o);
    return 0;
  }
  if (j->result != ERR_OK) {
    log_error("the audit log cannot be written: %s (%s)", err_text(j->result), j->why);
    (void)op_say(o, j->result, "The audit log cannot be written, so nothing was done.");
    op_end(o, j->result);
    return 0;
  }
  o->entry = j->row_id;
  if (refresh(o, 1)) run(o);
  return 0;
}

static void note_first(op *o)
{
  char action[48];
  buffer target;
  audit_entry entry;
  db_job *j = db_job_new(noted, o, 0);
  err e = ERR_NOMEM;
  o->phase = OP_NOTING;
  if (j) {
    entry_of(o, "started", action, &target, &entry);
    audit_put(j, &entry);
    e = buf_err(&target);
    buf_free(&target);
    if (e == ERR_OK) e = db_send(o->a->d, j);
  }
  if (e == ERR_OK) return;
  db_job_free(j);
  (void)op_say(o, e, "The audit log cannot be written, so nothing was done.");
  op_end(o, e);
}

/* The next thing that is missing before it may run. */
static void proceed(op *o)
{
  session *s = op_session(o);
  if (!s) { op_end(o, ERR_CLOSED); return; }
  if ((o->cmd->flags & A_ASK) && !o->agreed) { ask(o, s); return; }
  if ((o->cmd->flags & A_PASS) && (!visitor_of(s)->proven_ms || time_since(time_mono_ms(), visitor_of(s)->proven_ms) > PROVEN_MS)) {
    o->phase = OP_PROVING;
    signin_prove(o->a->sn, s, proved, o);
    return;
  }
  s->busy++;
  o->waits = 1;
  o->begun_ms = time_mono_ms();
  if ((o->cmd->flags & A_VIEW) || o->view) run(o); else note_first(o);
}

/* What was typed ----------------------------------------------------------- */

static size_t skip(const char *p, size_t n, size_t i) { while (i < n && p[i] == ' ') i++; return i; }
static size_t word_end(const char *p, size_t n, size_t i) { while (i < n && p[i] != ' ') i++; return i; }
static int cell_is(const cell *c, const char *z) { return c->n == strlen(z) && memcmp(c->p, z, c->n) == 0; }

static void add_usage(buffer *out, const admin_command *c)
{
  buf_addf(out, "@%s%s%s%s%s", c->noun, c->verb ? " " : "", c->verb ? c->verb : "", c->words[0] ? " " : "", c->words);
}

/* The words are separated by spaces; with A_REST the last goes on to the end. */
static int split(op *o, const char *p, size_t n)
{
  size_t i = skip(p, n, 0);
  while (n > i && p[n - 1] == ' ') n--;
  o->line = mem_alloc(MEM_GENERAL, n - i + 1);
  if (!o->line) return 0;                                 /* the entry about this has len 0, so no words */
  o->len = n - i;
  memcpy(o->line, p + i, o->len);
  o->line[o->len] = 0;
  i = 0;
  while (i < o->len) {
    size_t end = word_end(o->line, o->len, i);
    if ((o->cmd->flags & A_REST) && o->words + 1 == o->cmd->most) end = o->len;
    if (o->words == OP_WORDS) { o->words++; break; }
    o->word[o->words].p = o->line + i;
    o->word[o->words++].n = end - i;
    i = skip(o->line, o->len, end);
  }
  return 1;
}

static void start(admin *a, session *s, const admin_command *c, const char *p, size_t n)
{
  const account *acc = visitor_of(s)->acc;
  op *o;
  const link *l;
  unsigned running = 0;
  err e;
  EACH_OP(a, l) if (OP(l)->session == s->id) running++;
  if (running >= OPS_PER_SESSION) { session_tell_z(s, "Please wait until one of your other commands is over."); return; }
  o = mem_zalloc(MEM_GENERAL, sizeof *o);
  if (!o) { session_tell_z(s, "There is not enough memory for this."); return; }
  o->a = a;
  o->cmd = c;
  o->session = s->id;
  o->account = acc->id;
  o->addr = s->addr;
  strcpy(o->who, acc->name);
  strcpy(o->from, s->addr_text);
  buf_init(&o->effect, MEM_GENERAL, 0);
  buf_init(&o->out, MEM_GENERAL, 0);
  link_add(&a->ops, &o->all);
  if (!split(o, p, n)) { op_end(o, ERR_NOMEM); return; }
  e = may(a, s, o) == ERR_NOT_FOUND ? op_say(o, ERR_ARG, "This needs a character in the world.") : ERR_OK;
  if (e == ERR_OK && (o->words < c->least || o->words > c->most)) {
    buf_add_z(&o->out, "Usage: ");
    add_usage(&o->out, c);
    if (c->example) { buf_add_z(&o->out, "\nExample: "); buf_add_z(&o->out, c->example); }
    e = ERR_ARG;
  }
  if (e == ERR_OK && c->prepare) e = c->prepare(o);
  if (e == ERR_OK) e = buf_err(&o->effect);
  if (e == ERR_OK) e = can_store(o);
  /* A mistake in typing, a name that nobody has included: nothing was attempted. */
  if (e == ERR_ARG || e == ERR_NOT_FOUND || e == ERR_EXISTS) { answer(o, e); drop(o); }
  else if (e != ERR_OK) op_end(o, e);
  else proceed(o);
}

/* A question about an older command that was not answered. */
static void drop_question(admin *a, session *s)
{
  link *l = a->ops.next;
  while (l != &a->ops) {
    op *o = OP(l);
    l = l->next;
    if (o->session != s->id || o->phase != OP_ASKING) continue;
    session_tell_z(s, "Nothing was done about your last command.");
    console_forget(s, o, 0);
    drop(o);
  }
}

static const admin_command *find(const cell *noun, const cell *verb, buffer *usage)
{
  const admin_command *alone = NULL;
  size_t t;
  for (t = 0; t < ARRAY_LEN(tables); t++) {
    const admin_command *c;
    for (c = tables[t]; c->noun; c++) {
      if (!cell_is(noun, c->noun)) continue;
      if (c->verb && cell_is(verb, c->verb)) return c;
      if (!c->verb) alone = c;
      buf_add_z(usage, usage->len ? "\n       " : "Usage: ");
      add_usage(usage, c);
    }
  }
  return alone;
}

void admin_line(admin *a, session *s, const char *p, size_t n)
{
  const visitor *v = visitor_of(s);
  const admin_command *c;
  cell noun, verb;
  size_t i = word_end(p, n, 0), j;
  buffer usage;
  err e = may(a, s, NULL);
  if (e == ERR_DENIED || !v) { signin_refused(a->sn, s, p, n); return; }
  if (e == ERR_BLOCKED) {
    audit_entry entry;
    memset(&entry, 0, sizeof entry);
    entry.account = v->acc->name;
    entry.address = s->addr_text;
    entry.action = "admin command";
    entry.target = p;
    entry.target_len = i;
    entry.outcome = "refused";
    audit_note(a->log, &entry);
    session_tell_z(s, "Admin commands need a secure connection.");
    return;
  }
  if (e != ERR_OK) return;
  console_close_pages(s);
  drop_question(a, s);
  noun.p = p + 1;
  noun.n = i - 1;
  j = skip(p, n, i);
  verb.p = p + j;
  verb.n = word_end(p, n, j) - j;
  buf_init(&usage, MEM_GENERAL, 0);
  c = find(&noun, &verb, &usage);
  if (c) start(a, s, c, p + (c->verb ? j + verb.n : i), n - (c->verb ? j + verb.n : i));
  else if (usage.len && buf_err(&usage) == ERR_OK) session_tell(s, usage.data, usage.len);
  else session_tell_z(s, "There is no such command. Type @help to see all of them.");
  buf_free(&usage);
}

/* @help -------------------------------------------------------------------- */

static void run_help(op *o)
{
  size_t t, found = 0;
  buffer rows;
  buf_init(&rows, MEM_GENERAL, 0);
  for (t = 0; t < ARRAY_LEN(tables); t++) {
    const admin_command *c;
    if (o->words == 0 && table_names[t]) buf_addf(&o->out, "\n{bold}%s{/}\n", table_names[t]);
    buf_clear(&rows);
    for (c = tables[t]; c->noun; c++) {
      if (o->words > 0 && !word_is(o, 0, c->noun)) continue;
      found++;
      add_usage(&rows, c);
      buf_addf(&rows, "\t%s%s\n", c->what, (c->flags & A_PLAY) ? " Needs a character in the world." : "");
      if (o->words > 0 && c->example) buf_addf(&rows, "\t{dim}%s{/}\n", c->example);
    }
    add_table(o, NULL, rows.data, rows.len);
  }
  buf_free(&rows);
  if (!found) { (void)op_say(o, ERR_ARG, "There is no help about that. Type @help for everything."); op_end(o, ERR_ARG); return; }
  if (o->words == 0) (void)op_say(o, ERR_OK, "\n@help account shows examples for one group.");
  op_end(o, ERR_OK);
}

const admin_command help_commands[] = {
  { "help", NULL, A_VIEW, 0, 1, "[group]", "This list, or one group with examples.", "@help account", NULL, run_help },
  { NULL, NULL, 0, 0, 0, NULL, NULL, NULL, NULL, NULL }
};

/* Reading words ------------------------------------------------------------ */

int word_is(const op *o, size_t i, const char *z) { return i < o->words && cell_is(&o->word[i], z); }

err no_word(op *o, size_t i) { return i >= o->words ? ERR_OK : op_say(o, ERR_ARG, "That is a word too many."); }

err not_oneself(op *o, uint64_t account_id)
{
  return account_id != o->account ? ERR_OK : op_say(o, ERR_DENIED, "You cannot do this to your own account.");
}

/* What was typed, short and harmless enough to be repeated. */
static const char *quoted(const op *o, size_t i, char out[80])
{
  size_t j, n = 0;
  for (j = 0; j < o->word[i].n && n < 40; j++) {
    unsigned char c = (unsigned char)o->word[i].p[j];
    if (c == '{') out[n++] = '{';                         /* {{ shows one */
    out[n++] = c >= 32 && c < 127 ? (char)c : '?';
  }
  out[n] = 0;
  return out;
}

err word_account(op *o, size_t i, account_row *out)
{
  char name[PLAYER_NAME_MAX + 1], text[80];
  err e = ERR_NOT_FOUND;
  memset(name, 0, sizeof name);
  if (player_name_fix(o->word[i].p, o->word[i].n, name)) e = account_named(db_main(o->a->d), name, strlen(name), out);
  if (e == ERR_OK) return ERR_OK;
  return op_say(o, e, e == ERR_NOT_FOUND ? "There is no account %s." : "The account %s cannot be read.", quoted(o, i, text));
}

err word_character(op *o, size_t i, character_info *out)
{
  char name[PLAYER_NAME_MAX + 1], text[80];
  const session *s = op_session(o);
  err e = ERR_NOT_FOUND;
  if (word_is(o, i, "me")) {
    const character *c = s ? visitor_of(s)->c : NULL;
    if (!c) return op_say(o, ERR_ARG, "You are not in the world.");
    return character_named(o->a->cs, c->p.name->data, c->p.name->len, out);
  }
  memset(name, 0, sizeof name);
  if (player_name_fix(o->word[i].p, o->word[i].n, name)) e = character_named(o->a->cs, name, strlen(name), out);
  if (e == ERR_OK) return ERR_OK;
  return op_say(o, e, e == ERR_NOT_FOUND ? "There is no character %s." : "The character %s cannot be read.", quoted(o, i, text));
}

err word_number(op *o, size_t i, int64_t low, int64_t high, int64_t *out)
{
  const cell *c = &o->word[i];
  size_t j = c->n > 1 && c->p[0] == '-';
  int64_t v = 0;
  int good = c->n - j > 0 && c->n - j < 18;
  for (; good && j < c->n; j++) { if (c->p[j] < '0' || c->p[j] > '9') good = 0; else v = v * 10 + (c->p[j] - '0'); }
  if (good && c->p[0] == '-') v = -v;
  if (!good || v < low || v > high) {
    char text[80];
    return op_say(o, ERR_ARG, "%s is not a number from %ld to %ld.", quoted(o, i, text), (long)low, (long)high);
  }
  *out = v;
  return ERR_OK;
}

int duration_parse(const char *p, size_t n, int64_t *sec)
{
  size_t i;
  int64_t v = 0;
  if (n == 7 && memcmp(p, "forever", 7) == 0) { *sec = -1; return 1; }
  if (n < 2 || n > 7) return 0;
  for (i = 0; i + 1 < n; i++) { if (p[i] < '0' || p[i] > '9') return 0; v = v * 10 + (p[i] - '0'); }
  if (p[n - 1] == 'm') v *= 60;
  else if (p[n - 1] == 'h') v *= 3600;
  else if (p[n - 1] == 'd') v *= 86400;
  else return 0;
  *sec = v;
  return v > 0;
}

err word_duration(op *o, size_t i, int64_t *sec)
{
  char text[80];
  if (duration_parse(o->word[i].p, o->word[i].n, sec)) return ERR_OK;
  return op_say(o, ERR_ARG, "%s is not a duration. Use 30m, 12h, 7d or forever.", quoted(o, i, text));
}

int64_t until_of(int64_t duration) { return duration < 0 ? -1 : duration == 0 ? 0 : time_wall_sec() + duration; }

void until_text(int64_t until, char out[TIME_TEXT_MAX])
{
  if (until < 0) strcpy(out, "forever"); else { strcpy(out, "until "); time_format(until, out + 6); }
}

err word_session(op *o, size_t i, session **out)
{
  char text[80];
  const pc *p = NULL;
  int digit = o->word[i].p[0] >= '0' && o->word[i].p[0] <= '9';
  int64_t id;
  *out = NULL;
  if (digit) {
    err e = word_number(o, i, 0, 1000000000000, &id);
    if (e != ERR_OK) return e;
    *out = net_session(o->a->net, (uint64_t)id);
  } else {
    if (word_is(o, i, "me")) *out = op_session(o);
    else p = world_find_pc(o->a->w, o->word[i].p, o->word[i].n);
    if (p) *out = p->user;
  }
  if (*out && (*out)->state != SESS_CLOSING && !(*out)->dead) return ERR_OK;
  return op_say(o, ERR_NOT_FOUND, digit ? "There is no session %s." : p ? "%s is in the world, but nobody is connected." : "Nobody called %s is playing.", quoted(o, i, text));
}

err word_ref(op *o, size_t i, uint64_t *out)
{
  const cell *c = &o->word[i];
  size_t j = c->p[0] == '#';
  uint64_t v = 0;
  view found;
  char text[80];
  int good = c->n - j > 0;                                 /* terrain has 20 digits */
  err e = ERR_NOT_FOUND;
  for (; good && j < c->n; j++) {
    if (c->p[j] < '0' || c->p[j] > '9' || v > (U64_MAX - (uint64_t)(c->p[j] - '0')) / 10u) good = 0;
    else v = v * 10u + (uint64_t)(c->p[j] - '0');
  }
  if (!good) return op_say(o, ERR_ARG, "%s is not the number of a reference. @look shows them.", quoted(o, i, text));
  if (v) e = world_view(o->a->w, v, &found);
  if (e != ERR_OK) return op_say(o, e, e == ERR_NOT_FOUND ? "There is no reference %s." : "The reference %s cannot be read.", quoted(o, i, text));
  *out = v;
  return ERR_OK;
}

err word_object(op *o, size_t i, object **out)
{
  char text[80];
  *out = object_find(o->a->w, o->word[i].p, o->word[i].n);
  return *out ? ERR_OK : op_say(o, ERR_NOT_FOUND, "There is no object %s.", quoted(o, i, text));
}

err word_place(op *o, size_t i, location *out)
{
  int64_t v[3];
  size_t k;
  if (i >= o->words || word_is(o, i, "here")) {
    const session *s = op_session(o);
    const character *c = s ? visitor_of(s)->c : NULL;
    if (!c) return op_say(o, ERR_ARG, "You are nowhere in the world: give a place as x y z.");
    *out = c->p.at;
    return no_word(o, i + 1);
  }
  if (o->words < i + 3) return op_say(o, ERR_ARG, "A place is here, or three numbers: x y z.");
  for (k = 0; k < 3; k++) {
    err e = word_number(o, i + k, -WORLD_XY_LIMIT, WORLD_XY_LIMIT, &v[k]);
    if (e != ERR_OK) return e;
  }
  out->x = (int32_t)v[0];
  out->y = (int32_t)v[1];
  out->z = (int32_t)v[2];
  if (!location_valid(out)) return op_say(o, ERR_ARG, "That is outside of the world.");
  return no_word(o, i + 3);
}

err op_place_fails(op *o, err e)
{
  if (e == ERR_CORRUPT) return op_say(o, e, "That place cannot be read.");
  return op_say(o, e, "That place cannot be loaded now: %s.", err_text(e));
}

/* Writing ------------------------------------------------------------------ */

void add_escaped(buffer *out, const char *p, size_t n)
{
  size_t i, from = 0;
  for (i = 0; i <= n; i++) {
    if (i < n && (unsigned char)p[i] >= 32 && p[i] != 127) continue;
    text_escape(out, p + from, i - from);
    if (i < n) buf_add_c(out, ' ');
    from = i + 1;
  }
}

void add_escaped_lines(buffer *out, const char *p, size_t n)
{
  size_t i, from = 0;
  for (i = 0; i <= n; i++) {
    if (i < n && p[i] != '\n') continue;
    add_escaped(out, p + from, i - from);
    if (i < n) buf_add_c(out, '\n');
    from = i + 1;
  }
}

void add_table(op *o, const char *headers, const char *rows, size_t n)
{
  const session *s = op_session(o);
  table_opts t;
  cell head[TABLE_COLS_MAX], *cells;
  size_t i, from, count = 0, cols = 1, at = 0, col = 0;
  if (n == 0) return;
  memset(&t, 0, sizeof t);
  if (headers) {
    for (i = 0, from = 0, cols = 0;; i++) {
      if (headers[i] && headers[i] != '\t') continue;
      head[cols].p = headers + from;
      head[cols++].n = i - from;
      from = i + 1;
      if (!headers[i] || cols == TABLE_COLS_MAX) break;
    }
    t.headers = head;
  } else for (i = 0; i < n && rows[i] != '\n'; i++) if (rows[i] == '\t') cols++;
  for (i = 0; i < n; i++) if (rows[i] == '\n') count++;
  cells = mem_zalloc(MEM_GENERAL, count * cols * sizeof *cells);
  if (!cells) { o->out.failed = ERR_NOMEM; return; }
  for (i = 0, from = 0; i < n && at < count; i++) {
    if (rows[i] != '\t' && rows[i] != '\n') continue;
    if (col < cols) { cells[at * cols + col].p = rows + from; cells[at * cols + col].n = i - from; }
    col++;
    from = i + 1;
    if (rows[i] == '\n') { at++; col = 0; }
  }
  t.cols = cols;
  t.border = BORDER_NONE;
  t.max_width = s ? s->caps.width : 80;
  text_table(&o->out, cells, count, &t);
  if (o->out.len && o->out.data[o->out.len - 1] != '\n') buf_add_c(&o->out, '\n');
  mem_free(cells);
}

void add_place(buffer *out, const location *at) { buf_addf(out, "%ld %ld %ld", (long)at->x, (long)at->y, (long)at->z); }

void add_age(buffer *out, uint64_t sec)
{
  if (sec < 60) buf_addf(out, "%lu s", UL(sec));
  else if (sec < 3600) buf_addf(out, "%lu min", UL(sec / 60));
  else if (sec < 86400) buf_addf(out, "%lu h %lu min", UL(sec / 3600), UL(sec / 60 % 60));
  else buf_addf(out, "%lu days %lu h", UL(sec / 86400), UL(sec / 3600 % 24));
}

/* People ------------------------------------------------------------------- */

session *session_of_account(const admin *a, uint64_t id)
{
  const account *acc = signin_live(a->sn, id);
  return acc ? net_session(a->net, acc->session) : NULL;
}

int people_online(const admin *a)
{
  size_t i;
  int n = 0;
  for (i = 0; i < a->net->count; i++) {
    const visitor *v = visitor_of(a->net->sessions[i]);
    if (v && v->acc) n++;
  }
  return n;
}

void tell_all(admin *a, const char *p, size_t n)
{
  size_t i;
  for (i = 0; i < a->net->count; i++) {
    session *s = a->net->sessions[i];
    if (s->state > SESS_NEGOTIATE && s->state != SESS_CLOSING) session_tell(s, p, n);
  }
}

void end_account_session(admin *a, uint64_t id, const char *why)
{
  character *c = character_playing(a->cs, id);
  session *s = session_of_account(a, id);
  if (c) (void)a->send_away(a->ctx, c);
  if (s && s->state != SESS_CLOSING) session_close(s, why, time_mono_ms());
}

static int may_still(const admin *a, const session *s)
{
  err e = may(a, s, NULL);
  return e != ERR_DENIED && e != ERR_BLOCKED;
}

void check_watchers(admin *a)
{
  const session *s = net_session(a->net, a->tracer);
  size_t i;
  for (i = 0; i < a->net->count; i++) if (a->net->sessions[i]->watcher && !may_still(a, a->net->sessions[i]->watcher)) a->net->sessions[i]->watcher = NULL;
  if (a->tracer && (!s || !may_still(a, s))) { a->tracer = 0; script_trace(a->scripts, 0, 0, NULL, NULL); }
}

/* For the server ----------------------------------------------------------- */

void admin_init(admin *a) { memset(a, 0, sizeof *a); link_init(&a->ops); }

static err read_setting(db_conn *c, const char *key, char out[MOTD_MAX + 1], int *there)
{
  db_rows q;
  size_t n;
  const char *p;
  err e;
  db_ask(&q, c, READ_SETTING);
  db_ask_text(&q, key, strlen(key));
  e = db_next(&q);
  *there = e == ERR_OK;
  if (e == ERR_OK) {
    p = db_text(&q, 0, &n);
    if (n > MOTD_MAX) e = ERR_CORRUPT; else { memcpy(out, p, n); out[n] = 0; }
  }
  db_end(&q);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

/* 0 when the range is not one. */
static int read_ban(const db_rows *q, ban *b)
{
  size_t n;
  const char *p = db_text(q, 0, &n);
  memset(b, 0, sizeof *b);
  if (!net_range_parse(p, n, &b->base, &b->bits)) return 0;
  ban_text(b);
  b->until = db_int(q, 1);
  p = db_text(q, 2, &n);
  if (n < sizeof b->reason) memcpy(b->reason, p, n);
  p = db_text(q, 3, &n);
  if (n < sizeof b->by) memcpy(b->by, p, n);
  return 1;
}

static err check_settings(db_conn *c, buffer *report)
{
  static const char *const keys[] = { "motd", "maintenance" };
  static const char *const says[] = { "motd is too long", "maintenance is too long" };
  char text[MOTD_MAX + 1];
  findings f;
  db_rows q;
  ban b;
  uint64_t row = 0;
  size_t i;
  int there;
  err e = ERR_OK;
  memset(&f, 0, sizeof f);
  f.report = report;
  (void)strcpy(f.where, "settings");
  for (i = 0; i < ARRAY_LEN(keys) && e == ERR_OK; i++) {
    e = read_setting(c, keys[i], text, &there);
    if (e == ERR_CORRUPT) { found_wrong(&f, says[i], MOTD_MAX); e = ERR_OK; }
  }
  if (e != ERR_OK) return e;
  (void)strcpy(f.where, "bans");
  db_ask(&q, c, READ_BANS);
  while ((e = db_next(&q)) == ERR_OK) if (row++, !read_ban(&q, &b)) found_wrong(&f, "a range cannot be read, that of row", row);
  db_end(&q);
  return findings_end(&f, e);
}

err admin_check(db_conn *c, buffer *report)
{
  static err (*const parts[])(db_conn *, buffer *) = { db_examine, store_check, account_check, character_check, check_settings };
  err all = ERR_OK;
  size_t i;
  for (i = 0; i < ARRAY_LEN(parts); i++) {
    err e = parts[i](c, report);
    if (e == ERR_CORRUPT) all = e; else if (e != ERR_OK) return e;
  }
  return all;
}

static err read_bans(admin *a)
{
  db_rows q;
  err e;
  db_ask(&q, db_main(a->d), READ_BANS);
  while ((e = db_next(&q)) == ERR_OK) {
    ban b;
    if (!read_ban(&q, &b)) { e = ERR_CORRUPT; break; }
    e = ban_set(&a->net->lim, &b);
    if (e != ERR_OK) break;
  }
  db_end(&q);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

err admin_open(admin *a, buffer *why)
{
  int there;
  err e = read_setting(db_main(a->d), "motd", a->sn->motd, &there);
  if (e == ERR_OK) { e = read_setting(db_main(a->d), "maintenance", a->sn->closed_text, &there); a->sn->closed = there; }
  if (e == ERR_OK) e = read_bans(a);
  if (e != ERR_OK) buf_addf(why, "the settings of the server cannot be read: %s\n", err_text(e));
  if (e == ERR_CORRUPT) buf_add_z(why, "put a backup in its place, or repair the tables settings and bans with the sqlite3 program\n");
  a->started_ms = a->minute_ms = time_mono_ms();
  if (e == ERR_OK) backup_look(a);
  if (a->sn->closed) log_warn("maintenance is on: only admins can sign in");
  return e;
}

void admin_free(admin *a)
{
  if (!a->ops.next) return;
  while (!link_empty(&a->ops)) { OP(a->ops.next)->waits = 0; drop(OP(a->ops.next)); }
}

void admin_closed(admin *a, session *s)
{
  link *l = a->ops.next;
  size_t i;
  while (l != &a->ops) {
    op *o = OP(l);
    l = l->next;
    if (o->session == s->id && o->phase <= OP_PROVING) drop(o);
  }
  for (i = 0; i < a->net->count; i++) if (a->net->sessions[i]->watcher == s) a->net->sessions[i]->watcher = NULL;
  if (a->tracer == s->id) { a->tracer = 0; script_trace(a->scripts, 0, 0, NULL, NULL); }
}

static void take_steps(admin *a)
{
  link *l = a->ops.next;
  while (l != &a->ops) {
    op *o = OP(l);
    l = l->next;
    if (o->step) o->step(o);
  }
}

void admin_tick(admin *a, uint64_t now)
{
  const link *l;
  take_steps(a);
  EACH_OP(a, l) {
    op *o = OP(l);
    session *s = op_session(o);
    if (!o->waits || o->phase < OP_NOTING || time_since(now, o->begun_ms) < PATIENCE_MS) continue;
    let_go_on(o);
    if (s) session_tell_z(s, "This takes a while. The answer comes when it is over.");
  }
  check_watchers(a);
  server_tick(a, now);
}

static void tell_admins(admin *a, const char *z)
{
  size_t i;
  for (i = 0; i < a->net->count; i++) {
    session *s = a->net->sessions[i];
    const visitor *v = visitor_of(s);
    if (v && v->acc && v->acc->level >= LEVEL_ADMIN && s->state != SESS_CLOSING) session_tell_z(s, z);
  }
}

void admin_trouble(void *ctx, const char *text)
{
  admin *a = ctx;
  char line[400];
  (void)snprintf(line, sizeof line, "{bold yellow}[Server]{/} %.300s", text);
  tell_admins(a, line);
}

void admin_round(admin *a, uint64_t us)
{
  a->rounds++;
  a->round_us += us;
  if (us > a->round_max) a->round_max = us;
}

/* Only the first word: the rest may be private. */
void admin_ran(admin *a, const char *line, size_t n, const char *who, uint64_t us)
{
  size_t i, low = 0, len = word_end(line, n, 0);
  slow_line *at;
  for (i = 1; i < SLOW_KEPT; i++) if (a->slow[i].us < a->slow[low].us) low = i;
  at = &a->slow[low];
  if (us <= at->us) return;
  memset(at, 0, sizeof *at);
  if (len >= sizeof at->what) len = sizeof at->what - 1;
  for (i = 0; i < len; i++) at->what[i] = line[i] > 32 && line[i] < 127 && line[i] != '{' ? line[i] : '?';
  (void)snprintf(at->who, sizeof at->who, "%s", who);
  at->us = us;
  at->at = time_wall_sec();
}
