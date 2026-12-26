/* SPDX-License-Identifier: GPL-2.0-only */
#include "session.h"

#include <stdio.h>
#include <string.h>

#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

const char *session_state_name(session_state st)
{
  static const char *const names[SESS_STATES] = {
    "proxy", "negotiate", "login", "password", "signup", "wait", "new_password",
    "account_menu", "chargen", "playing", "closing"
  };
  return names[st];
}

int session_next_line(session *s, char *buf, size_t *n)
{
  size_t len;
  if (s->pending_lines == 0) return 0;
  len = (size_t)(unsigned char)s->pending[0] | (size_t)(unsigned char)s->pending[1] << 8;
  memcpy(buf, s->pending + 2, len);
  s->pending_len -= len + 2;
  memmove(s->pending, s->pending + len + 2, s->pending_len);
  sys_wipe(s->pending + s->pending_len, len + 2);          /* it may have been a password */
  s->pending_lines--;
  *n = len;
  return 1;
}

/* A client that does not read its output is cut off, not waited for. */
static void check_output(session *s)
{
  if (buf_err(&s->out) != ERR_OK && !s->dead) {
    s->dead = 1;
    log_info("session %lu of %s does not read its output (%s)", UL(s->id), s->account[0] ? s->account : "nobody", err_text(buf_err(&s->out)));
  }
}

static void leave_prompt(session *s)
{
  if (s->at_prompt || (s->growing && s->midline)) buf_add(&s->out, "\r\n", 2);
  if (s->growing) s->midline = 0;
  s->at_prompt = 0;
  s->growing = 0;
}

/* A watcher sees each line with a mark in front of it. What is said while
 * typing is hidden stays hidden, and a watcher who is watched passes on only
 * what is their own. */
static int copying;

static void copy_for_watcher(session *s, const char *p, size_t n)
{
  buffer b;
  size_t i = 0;
  if (!s->watcher || copying || s->tn.echo) return;
  buf_init(&b, MEM_SESSION, 0);
  while (n > 0 && p[n - 1] == '\n') n--;
  while (i < n) {
    size_t from = i;
    while (i < n && p[i] != '\n') i++;
    if (b.len) buf_add_c(&b, '\n');
    buf_add_z(&b, "{reset}{cyan}|{/} ");
    buf_add(&b, p + from, i - from);
    i++;
  }
  copying = 1;
  if (b.len && buf_err(&b) == ERR_OK) session_tell(s->watcher, b.data, b.len);
  copying = 0;
  buf_free(&b);
}

void session_tell_private(session *s, const char *p, size_t n)
{
  int was = copying;
  copying = 1;
  session_tell(s, p, n);
  copying = was;
}

void session_watched_line(session *s, const char *p, size_t n)
{
  buffer b;
  if (!s->watcher || s->tn.echo) return;
  buf_init(&b, MEM_SESSION, 0);
  buf_add_z(&b, "{cyan}<{/} ");
  text_escape(&b, p, n);
  if (buf_err(&b) == ERR_OK) session_tell_private(s->watcher, b.data, b.len);
  buf_free(&b);
}

void session_write(session *s, const char *p, size_t n)
{
  size_t spaces = 0, room;
  if (s->dead || n == 0) return;
  copy_for_watcher(s, p, n);
  leave_prompt(s);
  s->col = out_render_wrapped(&s->out, &s->caps, p, n, s->midline ? s->col : 0);
  /* Wrapping drops them, but here more text may follow. */
  room = s->caps.width > s->col ? s->caps.width - s->col : 0;
  while (spaces < n && spaces < room && p[n - 1 - spaces] == ' ') spaces++;
  buf_add_repeat(&s->out, ' ', spaces);
  s->col += spaces;
  s->midline = p[n - 1] != '\n';
  s->want_prompt = 1;
  check_output(s);
}

void session_tell(session *s, const char *p, size_t n)
{
  if (s->dead) return;
  copy_for_watcher(s, p, n);
  leave_prompt(s);
  (void)out_render_wrapped(&s->out, &s->caps, p, n, s->midline ? s->col : 0);
  buf_add(&s->out, "\r\n", 2);
  s->midline = 0;
  s->want_prompt = 1;
  check_output(s);
}

void session_tell_z(session *s, const char *z) { session_tell(s, z, strlen(z)); }

void session_prompt(session *s, const char *p, size_t n)
{
  if (s->dead) return;
  copy_for_watcher(s, p, n);
  if (s->midline || s->at_prompt) buf_add(&s->out, "\r\n", 2);
  out_render(&s->out, &s->caps, p, n);
  s->midline = 0;
  s->growing = 0;
  s->at_prompt = 1;
  s->want_prompt = 0;
  check_output(s);
}

void session_grow(session *s, uint64_t which, const char *all, size_t n, const char *more, size_t m, uint64_t now_ms, uint64_t until_ms)
{
  int last = until_ms == 0;
  if (s->dead) return;
  /* It must not tear a question or another such line apart again and again. */
  if (!last && (s->asking || (s->growing && s->growing != which && s->growing_until_ms > now_ms))) return;
  if (!last && m == 0 && (s->growing != which || !s->midline)) return;     /* nothing new is no reason to begin again */
  if (s->growing != which || !s->midline) {
    leave_prompt(s);
    if (s->midline) buf_add(&s->out, "\r\n", 2);
    s->col = 0;
    more = all;
    m = n;
  }
  s->col = out_render_wrapped(&s->out, &s->caps, more, m, s->col);
  s->midline = !last;
  s->growing = last ? 0 : which;
  s->growing_until_ms = until_ms;
  if (last) {
    buf_add(&s->out, "\r\n", 2);
    s->want_prompt = 1;
    copy_for_watcher(s, all, n);
  }
  check_output(s);
}

void session_hide_typing(session *s, int hide)
{
  int was = s->tn.echo;
  telnet_hide_typing(&s->tn, hide, &s->out);
  /* The Enter key was not shown either. */
  if (was && !hide && !telnet_typing_shown(&s->tn)) buf_add(&s->out, "\r\n", 2);
  if (hide && !was) s->warned = 0;
  session_check_hidden(s);
  check_output(s);
}

void session_check_hidden(session *s)
{
  if (!s->tn.echo || s->warned || !telnet_typing_shown(&s->tn)) return;
  s->warned = 1;
  session_tell_z(s, "{yellow}Careful: your program shows what you type here, so make sure that nobody is looking.{/}");
}

void session_log(const session *s) { log_context(s ? UL(s->id) : 0, s ? s->account : NULL); }

void session_clear(session *s)
{
  if (s->dead || s->caps.reader || !s->caps.colors) return;
  buf_add_z(&s->out, "\033[2J\033[H");
  s->midline = s->at_prompt = 0;
  s->growing = 0;
  s->want_prompt = 1;
}

void session_bell(session *s) { if (!s->dead) buf_add_c(&s->out, '\a'); }

void session_set_state(session *s, session_state st, uint64_t now_ms)
{
  if (s->state == SESS_CLOSING) return;
  s->state = st;
  s->leaving = 0;
  s->answering = 0;                    /* whatever happens to that script, nobody waits for it here */
  s->state_ms = now_ms;
}

void session_close(session *s, const char *why, uint64_t now_ms)
{
  if (s->state == SESS_CLOSING) return;
  if (why && *why) session_tell_z(s, why);
  session_set_state(s, SESS_CLOSING, now_ms);
  s->pending_len = 0;
  s->pending_lines = 0;
}

void session_refresh_caps(session *s)
{
  s->caps = s->tn.caps;
  if (s->set_colors >= 0) s->caps.colors = s->set_colors;
  if (s->set_utf8 >= 0) s->caps.utf8 = s->set_utf8 != 0;
  if (s->set_reader >= 0) s->caps.reader = s->set_reader != 0;
  if (s->set_width > 0) s->caps.width = (uint16_t)s->set_width;
  if (s->set_height > 0) s->caps.height = (uint16_t)s->set_height;
  s->caps.no_map = s->set_map == 0;
}

/* Time --------------------------------------------------------------------- */

int session_held(const session *s, uint64_t now_ms) { return s->hold_until_ms > now_ms; }

void session_hold(session *s, uint64_t ms, uint64_t now_ms)
{
  char text[120];
  s->hold_until_ms = now_ms + ms;
  s->last_hold_ms = now_ms;
  (void)snprintf(text, sizeof text, "You are moving too quickly. Please wait %lu seconds.", UL((ms + 999) / 1000));
  session_tell_z(s, text);
}

void session_charge(session *s, const config *cfg, uint64_t us, uint64_t now_ms)
{
  uint64_t allowed = (uint64_t)cfg->v[CFG_BUDGET_CPU_MS] * 1000u * s->factor;
  s->total_us += us;
  if (time_since(now_ms, s->window_ms) >= (uint64_t)cfg->v[CFG_BUDGET_WINDOW_MS]) {
    s->window_ms = now_ms;
    s->window_us = 0;
  }
  s->window_us += us;
  if (s->window_us <= allowed || s->state == SESS_CLOSING || session_held(s, now_ms)) return;
  if (s->strikes && time_since(now_ms, s->last_hold_ms) > 600000u) s->strikes = 0;
  s->strikes++;
  s->window_ms = now_ms;
  s->window_us = 0;
  if (s->strikes > (unsigned)cfg->v[CFG_HOLD_MAX_STRIKES]) {
    log_warn("session %lu used too much time again and was disconnected", UL(s->id));
    session_close(s, "You are moving too quickly. Goodbye.", now_ms);
    return;
  }
  log_info("session %lu used too much time; hold %u", UL(s->id), s->strikes);
  session_hold(s, (uint64_t)cfg->v[CFG_HOLD_BASE_SEC] * 1000u << (s->strikes - 1 < 16 ? s->strikes - 1 : 16), now_ms);
}
