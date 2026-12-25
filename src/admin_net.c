/* SPDX-License-Identifier: GPL-2.0-only */
/* Who is connected, and what can be done about it. */
#include <stdio.h>
#include <string.h>

#include "admin_int.h"
#include "console.h"
#include "log.h"
#include "platform_time.h"

static const char *name_of(const session *s)
{
  const visitor *v = visitor_of(s);
  return v && v->acc ? v->acc->name : "-";
}

static const char *plays(const session *s)
{
  const visitor *v = visitor_of(s);
  return v && v->c ? v->c->p.name->data : "-";
}

static void run_who(op *o)
{
  const network *net = o->a->net;
  uint64_t now = time_mono_ms();
  buffer b;
  size_t i;
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < net->count; i++) {
    const session *s = net->sessions[i];
    buf_addf(&b, "%lu\t%s\t%s\t%s\t%s%s\t", UL(s->id), name_of(s), plays(s), session_state_name(s->state), s->addr_text, s->secure ? "" : " {yellow}open{/}");
    add_age(&b, time_since(now, s->input_ms) / 1000u);
    buf_addf(&b, "\t%lu ms\t", UL(s->total_us / 1000u));
    if (session_held(s, now)) buf_add_z(&b, "{red}on hold{/}"); else if (s->strikes) buf_addf(&b, "%u before", s->strikes);
    buf_add_c(&b, '\n');
  }
  add_table(o, "Id\tAccount\tCharacter\tState\tAddress\tIdle\tTime used\tHolds", b.data, b.len);
  buf_free(&b);
  op_end(o, ERR_OK);
}

/* One session. o->id is its number: it may be gone before the op runs. */
static err prepare_session(op *o)
{
  session *s;
  err e = word_session(o, 0, &s);
  if (e == ERR_OK) o->id = s->id;
  return e;
}

static session *found(op *o)
{
  session *s = net_session(o->a->net, o->id);
  if (s && s->state != SESS_CLOSING) return s;
  op_end(o, op_say(o, ERR_NOT_FOUND, "That session has just ended."));
  return NULL;
}

static void show_session(op *o)
{
  const session *s = found(o);
  uint64_t now = time_mono_ms();
  buffer b;
  if (!s) return;
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "Session\t%lu, %s\nAccount\t%s\nCharacter\t%s\n", UL(s->id), session_state_name(s->state), name_of(s), plays(s));
  buf_addf(&b, "Address\t%s, %s\nConnected for\t", s->addr_text, s->secure ? "secure" : "{yellow}not secure{/}");
  add_age(&b, time_since(now, s->connected_ms) / 1000u);
  buf_add_z(&b, "\nLast line\t");
  add_age(&b, time_since(now, s->input_ms) / 1000u);
  buf_addf(&b, " ago\nTerminal\t%u x %u, colors %s, %s%s%s\n", s->caps.width, s->caps.height, s->caps.colors == 0 ? "none" : s->caps.colors == 16 ? "16" : s->caps.colors == 256 ? "256" : "all", s->caps.utf8 ? "UTF-8" : "no UTF-8",
           s->caps.reader ? ", screen reader" : "", s->caps.no_map ? ", no map" : "");
  buf_addf(&b, "Input\t%u lines waiting, %lu bytes; %u characters dropped\n", s->pending_lines, UL(s->pending_len), s->dropped);
  buf_addf(&b, "Output\t%lu bytes waiting\n", UL(s->out.len));
  buf_addf(&b, "Time used\t%lu ms in all, %lu ms in this window\n", UL(s->total_us / 1000u), UL(s->window_us / 1000u));
  buf_addf(&b, "Holds\t%u recent%s\n", s->strikes, session_held(s, now) ? ", {red}on hold now{/}" : "");
  if (s->watcher) buf_addf(&b, "Watched by\t%s\n", name_of(s->watcher));
  add_table(o, NULL, b.data, b.len);
  buf_free(&b);
  op_end(o, ERR_OK);
}

static err prepare_kick(op *o)
{
  err e = prepare_session(o);
  if (e == ERR_OK && o->id == o->session) e = op_say(o, ERR_DENIED, "That is your own session.");
  return e;
}

/* Its character stays for a while, as after any lost connection. */
static void run_kick(op *o)
{
  session *s = found(o);
  char text[400];
  buffer why;
  if (!s) return;
  buf_init(&why, MEM_GENERAL, 0);
  if (o->words > 1) add_escaped(&why, o->word[1].p, o->word[1].n);
  buf_add_c(&why, 0);
  (void)snprintf(text, sizeof text, "The staff has disconnected you.%s%.300s", why.len > 1 ? " Reason: " : "", why.data ? why.data : "");
  buf_free(&why);
  log_info("%s disconnects session %lu of %s", o->who, UL(s->id), name_of(s));
  session_close(s, text, time_mono_ms());
  op_end(o, ERR_OK);
}

static err prepare_hold(op *o)
{
  err e = prepare_kick(o);
  if (e == ERR_OK) e = word_duration(o, 1, &o->number);
  return e;
}

static void run_hold(op *o)
{
  session *s = found(o);
  uint64_t sec = o->number < 0 ? 100u * 365u * 86400u : (uint64_t)o->number;
  if (!s) return;
  s->hold_until_ms = time_mono_ms() + sec * 1000u;
  session_tell_z(s, "The staff asks you to wait. What you type now has to wait, too.");
  op_end(o, ERR_OK);
}

static void run_release(op *o)
{
  session *s = found(o);
  if (!s) return;
  if (!session_held(s, time_mono_ms())) { op_end(o, op_say(o, ERR_NOT_FOUND, "That session is not on hold.")); return; }
  s->hold_until_ms = 0;
  session_tell_z(s, "You may go on.");
  op_end(o, ERR_OK);
}

/* Watching ----------------------------------------------------------------- */

static unsigned stop_watching(op *o)
{
  const session *me = net_session(o->a->net, o->session);
  unsigned n = 0;
  size_t i;
  for (i = 0; i < o->a->net->count; i++) {
    session *s = o->a->net->sessions[i];
    if (s->watcher && s->watcher == me) { s->watcher = NULL; n++; }
  }
  return n;
}

static void run_watch(op *o)
{
  session *s = found(o);
  if (!s) return;
  if (s->watcher && s->watcher->id != o->session) { op_end(o, op_say(o, ERR_BUSY, "%s is watching this session.", name_of(s->watcher))); return; }
  (void)stop_watching(o);
  s->watcher = net_session(o->a->net, o->session);
  log_info("%s watches session %lu of %s", o->who, UL(s->id), name_of(s));
  (void)op_say(o, ERR_OK, "You see what session %lu sees, with {cyan}|{/} in front, and what is typed there after {cyan}<{/}. @session stop ends it.", UL(s->id));
  op_end(o, ERR_OK);
}

static void run_stop(op *o)
{
  if (stop_watching(o)) op_end(o, ERR_OK); else op_end(o, op_say(o, ERR_NOT_FOUND, "You are watching nobody."));
}

/* Bans --------------------------------------------------------------------- */

static err word_range(op *o, size_t i, ban *b)
{
  memset(b, 0, sizeof *b);
  if (!net_range_parse(o->word[i].p, o->word[i].n, &b->base, &b->bits)) return op_say(o, ERR_ARG, "That is no address, and no range such as 192.0.2.0/24.");
  ban_text(b);
  return ERR_OK;
}

static err prepare_ban(op *o)
{
  err e = word_range(o, 0, &o->range);
  if (e == ERR_OK) e = word_duration(o, 1, &o->number);
  if (e != ERR_OK) return e;
  if (net_range_has(&o->range.base, o->range.bits, &o->addr)) return op_say(o, ERR_DENIED, "Your own address is one of these.");
  if (o->words > 2) {
    if (o->word[2].n >= sizeof o->range.reason) return op_say(o, ERR_ARG, "The reason is too long.");
    memcpy(o->range.reason, o->word[2].p, o->word[2].n);
  }
  strcpy(o->range.by, o->who);
  buf_addf(&o->effect, "Nobody can connect from %s %s%.*s. Whoever is connected from there is disconnected.", o->range.text, o->number < 0 ? "" : "for ", (int)o->word[1].n, o->word[1].p);
  return ERR_OK;
}

static void banned(op *o)
{
  network *net = o->a->net;
  unsigned n = 0;
  size_t i;
  if (ban_set(&net->lim, &o->range) != ERR_OK) { (void)op_say(o, ERR_OK, "It is stored, but there is no memory for it: it counts after the next start."); op_end(o, ERR_OK); return; }
  for (i = 0; i < net->count; i++) {
    session *s = net->sessions[i];
    if (s->id == o->session || s->state == SESS_CLOSING || !net_range_has(&o->range.base, o->range.bits, &s->addr)) continue;
    session_close(s, "Your address has been banned.", time_mono_ms());
    n++;
  }
  log_warn("%s banned %s; %lu session%s disconnected", o->who, o->range.text, MANY(n));
  (void)op_say(o, ERR_OK, "Done. %lu session%s disconnected.", MANY(n));
  op_end(o, ERR_OK);
}

static void run_ban(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  o->range.until = until_of(o->number);
  db_put(j, WRITE_BAN_PUT);
  db_put_text(j, o->range.text, strlen(o->range.text));
  db_put_int(j, o->range.until);
  db_put_text(j, o->range.reason, strlen(o->range.reason));
  db_put_text(j, o->who, strlen(o->who));
  db_put_int(j, time_wall_sec());
  op_commit(o, j, 1, banned);
}

static void list_bans(op *o)
{
  const limits *lim = &o->a->net->lim;
  buffer b;
  size_t i;
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < lim->ban_count; i++) {
    const ban *x = &lim->bans[i];
    char until[TIME_TEXT_MAX];
    if (x->until >= 0 && x->until <= time_wall_sec()) continue;
    until_text(x->until, until);
    buf_addf(&b, "%s\t%s\t%s\t", x->text, until, x->by);
    add_escaped(&b, x->reason, strlen(x->reason));
    buf_add_c(&b, '\n');
  }
  if (b.len) add_table(o, "Address\tBanned (UTC)\tBy\tReason", b.data, b.len); else (void)op_say(o, ERR_OK, "Nobody is banned.");
  buf_free(&b);
  op_end(o, ERR_OK);
}

static err prepare_unban(op *o)
{
  const limits *lim = &o->a->net->lim;
  size_t i;
  err e = word_range(o, 0, &o->range);
  if (e != ERR_OK) return e;
  for (i = 0; i < lim->ban_count; i++) if (strcmp(lim->bans[i].text, o->range.text) == 0) return ERR_OK;
  return op_say(o, ERR_NOT_FOUND, "%s is not banned. @ban list shows the ranges as they were given.", o->range.text);
}

static void unbanned(op *o)
{
  (void)ban_clear(&o->a->net->lim, o->range.text, strlen(o->range.text));
  op_end(o, ERR_OK);
}

static void run_unban(op *o)
{
  db_job *j = op_job(o);
  if (!j) return;
  db_put(j, WRITE_BAN_DELETE);
  db_put_text(j, o->range.text, strlen(o->range.text));
  op_commit(o, j, 1, unbanned);
}

/* Talking ------------------------------------------------------------------ */

static void run_say(op *o)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  buf_add_z(&b, "{bold yellow}[Server]{/} ");
  buf_add(&b, o->word[0].p, o->word[0].n);
  if (buf_err(&b) == ERR_OK) tell_all(o->a, b.data, b.len);
  op_end(o, buf_err(&b));
  buf_free(&b);
}

static err prepare_tell(op *o)
{
  session *s;
  err e;
  if (o->word[0].p[0] >= '0' && o->word[0].p[0] <= '9') return op_say(o, ERR_ARG, "Give the name of a character.");
  e = word_session(o, 0, &s);
  if (e == ERR_OK) o->id = s->id;
  return e;
}

static void run_tell(op *o)
{
  session *s = found(o);
  buffer b;
  if (!s) return;
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "{bold magenta}[Staff] %s tells you:{/} ", o->who);
  buf_add(&b, o->word[1].p, o->word[1].n);
  if (buf_err(&b) == ERR_OK) session_tell(s, b.data, b.len);
  op_end(o, buf_err(&b));
  buf_free(&b);
}

const admin_command net_commands[] = {
  { "who", NULL, A_VIEW, 0, 0, "", "Everybody who is connected.", NULL, NULL, run_who },
  { "session", "show", A_VIEW, 1, 1, "<id|char>", "One connection in detail.", "@session show 12", prepare_session, show_session },
  { "session", "kick", A_REST | A_ANYWAY, 1, 2, "<id|char> [reason]", "Disconnects.", "@session kick Bob Please calm down.", prepare_kick, run_kick },
  { "session", "hold", A_ANYWAY, 2, 2, "<id|char> <duration>", "Nothing that is typed there runs for a while.", "@session hold Bob 5m", prepare_hold, run_hold },
  { "session", "release", A_ANYWAY, 1, 1, "<id|char>", "Ends a hold.", NULL, prepare_session, run_release },
  { "session", "watch", A_PASS | A_ANYWAY, 1, 1, "<id|char>", "Shows you what is seen and typed there, except passwords.", "@session watch Bob", prepare_kick, run_watch },
  { "session", "stop", A_ANYWAY, 0, 0, "", "Ends the watching.", NULL, NULL, run_stop },
  { "ban", "add", A_ASK | A_REST, 2, 3, "<address or range> <duration> [reason]", "Refuses connections.", "@ban add 192.0.2.0/24 7d Flooding.", prepare_ban, run_ban },
  { "ban", "list", A_VIEW, 0, 0, "", "All bans.", NULL, NULL, list_bans },
  { "ban", "remove", 0, 1, 1, "<address or range>", "Lifts a ban.", NULL, prepare_unban, run_unban },
  { "say", NULL, A_REST | A_ANYWAY, 1, 1, "<text>", "Tells everybody something.", "@say The tide is coming in.", NULL, run_say },
  { "tell", NULL, A_REST | A_ANYWAY, 2, 2, "<char> <text>", "Tells one player something.", "@tell Bob Come and see me.", prepare_tell, run_tell },
  { NULL, NULL, 0, 0, 0, NULL, NULL, NULL, NULL, NULL }
};
