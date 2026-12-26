/* SPDX-License-Identifier: GPL-2.0-only */
/* Scripts, the logs and the audit log. */
#include <stdio.h>
#include <string.h>

#include "admin_int.h"
#include "log.h"
#include "platform_time.h"

static void run_list(op *o)
{
  const script *s = o->a->scripts;
  size_t i, n = script_count(s);
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < n; i++) {
    script_info x;
    char when[TIME_TEXT_MAX];
    script_info_at(s, i, &x);
    if (o->words && !strstr(x.path, o->line)) continue;
    time_format(x.loaded_at, when);
    buf_addf(&b, "%s%s\t%s\t%lu\t%s%lu%s\t%lu\n", x.path, x.disabled ? " {red}disabled{/}" : "", when, UL(x.runs), x.errors ? "{red}" : "", UL(x.errors), x.errors ? "{/}" : "", UL(x.used_us / 1000u));
  }
  if (b.len) add_table(o, "Script\tLoaded (UTC)\tRuns\tErrors\tms used", b.data, b.len); else (void)op_say(o, ERR_OK, "No script fits.");
  buf_free(&b);
  op_end(o, ERR_OK);
}

/* The path of a script, or NULL for all of them. */
static const char *which(const op *o) { return word_is(o, 0, "all") ? NULL : o->line; }

static void show_problems(op *o, const buffer *problems)
{
  add_escaped_lines(&o->out, problems->data ? problems->data : "", problems->len);
  if (buf_err(problems) != ERR_OK) o->out.failed = ERR_NOMEM;
}

static void load(op *o, int commit)
{
  buffer problems;
  uint64_t t = time_mono_us();
  err e;
  buf_init(&problems, MEM_GENERAL, 0);
  e = script_load(o->a->scripts, which(o), commit, &problems);
  t = time_mono_us() - t;
  if (e == ERR_OK) (void)op_say(o, e, "%s, in %lu ms.", commit ? "The new version is running" : "No problems", UL(t / 1000u));
  else (void)op_say(o, e, "%s", commit ? "Nothing was changed. The old version goes on running." : "It has problems:");
  show_problems(o, &problems);
  if (commit) log_info("%s reloaded %s: %s", o->who, which(o) ? which(o) : "all scripts", err_text(e));
  buf_free(&problems);
  op_end(o, e);
}

static void run_check(op *o) { load(o, 0); }
static void run_reload(op *o) { load(o, 1); }

static void run_errors(op *o)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  script_errors(o->a->scripts, o->words ? o->line : NULL, &b);
  if (b.len) show_problems(o, &b); else (void)op_say(o, ERR_OK, "There were no errors.");
  buf_free(&b);
  op_end(o, ERR_OK);
}

static err prepare_disable(op *o)
{
  const script *s = o->a->scripts;
  int off = strcmp(o->cmd->verb, "disable") == 0;
  size_t i;
  for (i = 0; i < script_count(s); i++) {
    script_info x;
    script_info_at(s, i, &x);
    if (strcmp(x.path, o->line) != 0) continue;
    if (!x.disabled == !off) return op_say(o, ERR_EXISTS, "It is %s already.", off ? "disabled" : "enabled");
    buf_addf(&o->effect, off ? "Nothing in %s runs any more, until it is enabled or loaded again." : "%s runs again.", x.path);
    return ERR_OK;
  }
  return op_say(o, ERR_NOT_FOUND, "There is no such script. @script list shows all of them.");
}

static void run_disable(op *o)
{
  err e = script_disable(o->a->scripts, o->line, strcmp(o->cmd->verb, "disable") == 0);
  log_warn("%s: %s %s", o->who, o->cmd->verb, o->line);
  op_end(o, e);
}

/* Tracing ------------------------------------------------------------------ */

static void traced(void *ctx, const char *p, size_t n)
{
  admin *a = ctx;
  session *s = net_session(a->net, a->tracer);
  buffer b;
  if (!s) return;
  buf_init(&b, MEM_GENERAL, 0);
  buf_add_z(&b, "{magenta}*{/} ");
  add_escaped(&b, p, n);
  if (buf_err(&b) == ERR_OK) session_tell(s, b.data, b.len);
  buf_free(&b);
}

static err prepare_trace(op *o)
{
  err e;
  if (o->word[0].p[0] == '#' || (o->word[0].p[0] >= '0' && o->word[0].p[0] <= '9')) e = word_ref(o, 0, &o->id);
  else { e = word_character(o, 0, &o->c); o->id = o->c.id; }
  if (e == ERR_OK) e = word_number(o, 1, 1, 3600, &o->number);
  return e;
}

static void run_trace(op *o)
{
  o->a->tracer = o->session;
  script_trace(o->a->scripts, o->id, time_mono_ms() + (uint64_t)o->number * 1000u, traced, o->a);
  (void)op_say(o, ERR_OK, "For %ld seconds you see every activity of #%lu, and which listeners hear it.", (long)o->number, UL(o->id));
  op_end(o, ERR_OK);
}

/* Logs --------------------------------------------------------------------- */

static void show_log(op *o)
{
  int64_t n = 40;
  size_t i = 0;
  const char *filter;
  buffer b;
  if (o->words && o->word[0].p[0] >= '0' && o->word[0].p[0] <= '9') {
    if (word_number(o, 0, 1, LOG_LINES_KEPT, &n) != ERR_OK) { op_end(o, ERR_ARG); return; }
    i = o->word[0].n;
    while (i < o->len && o->line[i] == ' ') i++;
  }
  filter = o->line + i;
  buf_init(&b, MEM_GENERAL, 0);
  log_recent(strcmp(o->cmd->verb, "server") == 0 ? LOG_SERVER : LOG_SCRIPT, (size_t)n, filter, o->len - i, &b);
  if (b.len) show_problems(o, &b); else (void)op_say(o, ERR_OK, "There are no such lines.");
  buf_free(&b);
  op_end(o, ERR_OK);
}

static err prepare_audit(op *o)
{
  size_t i;
  int64_t age;
  cell *what[2];
  what[0] = &o->find[0];
  what[1] = &o->find[1];
  memset(o->find, 0, sizeof o->find);
  o->until = 0;
  for (i = 0, age = 0; i < o->words; i++) {
    if (i > 0 && duration_parse(o->word[i].p, o->word[i].n, &age)) { if (age > 0) o->until = time_wall_sec() - age; }
    else if (!what[0]->p) *what[0] = o->word[i];
    else if (!what[1]->p) *what[1] = o->word[i];
    else return op_say(o, ERR_ARG, "Usage: @audit [account] [action] [since], for example @audit * sign-in 7d");
  }
  for (i = 0; i < 2; i++) if (what[i]->n == 1 && what[i]->p[0] == '*') what[i]->n = 0;
  return ERR_OK;
}

static size_t add_column(buffer *out, const char *before, const db_rows *q, int column)
{
  size_t n;
  const char *p = db_text(q, column, &n);
  if (n) { buf_add_z(out, before); add_escaped(out, p, n); }
  return n;
}

static err find_entries(db_job *j, db_conn *c)
{
  const op *o = j->ctx;
  db_rows q;
  err e;
  db_ask(&q, c, READ_AUDIT_FIND);
  db_ask_text(&q, o->find[0].p, o->find[0].n);
  db_ask_text(&q, o->find[1].p, o->find[1].n);
  db_ask_int(&q, o->until);
  while ((e = db_next(&q)) == ERR_OK) {
    char when[TIME_TEXT_MAX];
    time_format(db_int(&q, 0), when);
    buf_addf(&j->report, "{dim}%s{/}", when);
    if (!add_column(&j->report, " ", &q, 1)) buf_add_z(&j->report, " nobody");
    (void)add_column(&j->report, " from ", &q, 2);
    (void)add_column(&j->report, ": {bold}", &q, 3);
    buf_add_z(&j->report, "{/}");
    (void)add_column(&j->report, " ", &q, 4);
    (void)add_column(&j->report, ": {bold}", &q, 5);
    buf_add_z(&j->report, "{/}\n");
  }
  db_end(&q);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

static void show_entries(op *o)
{
  size_t i, n = 0;
  for (i = 0; i < o->out.len; i++) if (o->out.data[i] == '\n') n++;
  if (o->read == ERR_OK && n == 0) (void)op_say(o, ERR_OK, "There are no such entries.");
  if (n >= 500) (void)op_say(o, ERR_OK, "These are the newest %lu only.", UL(n));
  op_end(o, o->read);
}

static void run_audit(op *o) { op_load(o, find_entries, show_entries); }

const admin_command script_commands[] = {
  { "script", "list", A_VIEW, 0, 1, "[part of a path]", "The loaded files.", "@script list objects/", NULL, run_list },
  { "script", "check", A_VIEW, 1, 1, "<file|all>", "Loads it without using it, and shows the problems.", "@script check objects/goblin.lua", NULL, run_check },
  { "script", "reload", 0, 1, 1, "<file|all>", "Uses the new version, if all of it is good.", "@script reload all", NULL, run_reload },
  { "script", "errors", A_VIEW, 0, 1, "[file]", "The latest errors, with file and line.", "@script errors objects/goblin.lua", NULL, run_errors },
  { "script", "disable", A_ASK | A_ANYWAY, 1, 1, "<file>", "Stops its listeners or its command.", "@script disable objects/goblin.lua", prepare_disable, run_disable },
  { "script", "enable", A_ASK | A_ANYWAY, 1, 1, "<file>", "Lets them run again.", NULL, prepare_disable, run_disable },
  { "script", "trace", A_ANYWAY, 2, 2, "<char|ref> <seconds>", "Shows what happens around one, and which listeners hear it.", "@script trace Bob 30", prepare_trace, run_trace },
  { "log", "server", A_VIEW | A_REST, 0, 2, "[lines] [part of a line]", "The latest lines of the server log.", "@log server 20 saved", NULL, show_log },
  { "log", "script", A_VIEW | A_REST, 0, 2, "[lines] [part of a line]", "The latest lines of the script log.", "@log script 20 goblin", NULL, show_log },
  { "audit", NULL, A_ANYWAY, 0, 3, "[account] [action] [since]", "Searches the audit log. * is any account or action.", "@audit * sign-in 7d", prepare_audit, run_audit },
  { NULL, NULL, 0, 0, 0, NULL, NULL, NULL, NULL, NULL }
};
