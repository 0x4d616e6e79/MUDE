/* SPDX-License-Identifier: GPL-2.0-only */
#include "net.h"

#include <string.h>

#include "log.h"
#include "memory.h"
#include "platform_file.h"
#include "platform_time.h"

#define NEGOTIATE_MS 2000u
#define PROXY_MS 5000u
#define CLOSE_MS 3000u
#define QUEUE_BYTES_MAX 1048576u
#define OUT_KEPT 4096u                 /* an empty output buffer larger than this is given back */

static int64_t cfg_of(const network *n, config_id id) { return n->cfg->v[id]; }

err net_open(network *n, const config *cfg, wake_pipe *wake)
{
  err e;
  size_t fds;
  memset(n, 0, sizeof *n);
  n->cfg = cfg;
  n->wake = wake;
  n->listen_fd = n->proxy_fd = -1;
  n->max = (size_t)cfg->v[CFG_NET_MAX_SESSIONS];
  limits_init(&n->lim);
  fds = net_raise_fd_limit(n->max + 64);
  if (fds && fds < n->max + 32) log_warn("only %lu files may be open; fewer sessions will fit", UL(fds));
  n->sessions = mem_zalloc(MEM_SESSION, n->max * sizeof *n->sessions);
  n->items = mem_zalloc(MEM_SESSION, (n->max + 3) * sizeof *n->items);
  n->line = mem_alloc(MEM_SESSION, (size_t)cfg->v[CFG_INPUT_LINE_MAX] + 1);
  if (!n->sessions || !n->items || !n->line) { net_close_all(n); net_free(n); return ERR_NOMEM; }
  n->port = (unsigned)cfg->v[CFG_NET_PORT];
  n->proxy_port = (unsigned)cfg->v[CFG_NET_PROXY_PORT];
  e = net_listen(&n->port, 0, &n->listen_fd);
  if (e == ERR_OK) e = net_listen(&n->proxy_port, 1, &n->proxy_fd);
  if (e != ERR_OK) {
    log_error("cannot listen on port %u%s", n->listen_fd < 0 ? n->port : n->proxy_port, e == ERR_BUSY ? ": another program uses it" : "");
    net_close_all(n);
    net_free(n);
  }
  return e;
}

static void free_session(network *n, session *s)
{
  if (s->counted) limits_closed(&n->lim, &s->addr);
  net_close(s->fd);
  if (s->raw) sys_wipe(s->raw, s->raw_cap);         /* passwords pass through here */
  if (s->line.buf) sys_wipe(s->line.buf, s->line.max);
  if (s->pending) sys_wipe(s->pending, s->pending_cap);
  mem_free(s->raw);
  mem_free(s->line.buf);
  mem_free(s->tn.sub);
  mem_free(s->pending);
  buf_free(&s->out);
  mem_free(s);
}

void net_close_all(network *n)
{
  while (n->count > 0) {                                  /* out of the list first: closing may look others up */
    session *s = n->sessions[--n->count];
    if (n->on_close) n->on_close(n->ctx, s);
    free_session(n, s);
  }
  net_close(n->listen_fd);
  net_close(n->proxy_fd);
  n->listen_fd = n->proxy_fd = -1;
}

void net_free(network *n)
{
  limits_free(&n->lim);
  mem_free(n->sessions);
  mem_free(n->items);
  mem_free(n->line);
  n->sessions = NULL;
  n->items = NULL;
  n->line = NULL;
}

session *net_session(network *n, uint64_t id)
{
  size_t i;
  for (i = 0; i < n->count; i++) if (n->sessions[i]->id == id) return n->sessions[i];
  return NULL;
}

/* Opening ------------------------------------------------------------------ */

static unsigned queue_lines(const network *n, const session *s) { return (unsigned)cfg_of(n, CFG_RATE_CMD_QUEUE) * s->factor; }

/* Room for every line that may wait. Only settings and the level of the
 * account change it, never what a client sends. */
static size_t queue_bytes(const network *n, const session *s)
{
  size_t all = (size_t)queue_lines(n, s) * (s->line.max + 2);
  return all < QUEUE_BYTES_MAX ? all : QUEUE_BYTES_MAX;
}

static void fit_limits(const network *n, session *s)
{
  size_t want = queue_bytes(n, s);
  char *p;
  s->out.max = (size_t)cfg_of(n, CFG_NET_OUTPUT_MAX);
  if (s->pending_cap == want || s->pending_len > want || (p = mem_alloc(MEM_SESSION, want)) == NULL) return;
  if (s->pending) {
    memcpy(p, s->pending, s->pending_len);
    sys_wipe(s->pending, s->pending_cap);
    mem_free(s->pending);
  }
  s->pending = p;
  s->pending_cap = want;
}

static session *new_session(network *n, int fd, uint64_t now)
{
  session *s = mem_zalloc(MEM_SESSION, sizeof *s);
  char *sub;
  size_t line_max = (size_t)cfg_of(n, CFG_INPUT_LINE_MAX), sub_max = (size_t)cfg_of(n, CFG_INPUT_SUBNEG_MAX);
  if (!s) return NULL;
  s->fd = -1;
  buf_init(&s->out, MEM_SESSION, (size_t)cfg_of(n, CFG_NET_OUTPUT_MAX));
  s->raw_cap = (size_t)cfg_of(n, CFG_INPUT_RAW_BYTES);
  s->raw = mem_alloc(MEM_SESSION, s->raw_cap);
  line_init(&s->line, mem_alloc(MEM_SESSION, line_max), line_max);
  sub = mem_alloc(MEM_SESSION, sub_max);
  telnet_init(&s->tn, sub, sub_max);
  s->factor = 1;
  fit_limits(n, s);
  if (!s->raw || !s->line.buf || !sub || !s->pending) { free_session(n, s); return NULL; }
  s->id = ++n->next_id;
  s->fd = fd;
  s->set_colors = s->set_utf8 = s->set_reader = s->set_map = s->set_width = s->set_height = -1;
  s->connected_ms = s->input_ms = s->state_ms = s->window_ms = now;
  session_refresh_caps(s);
  return s;
}

/* More than so many parts of what all sessions may have. */
static int short_of_memory(unsigned parts, unsigned used)
{
  uint64_t limit = mem_limit(MEM_SESSION);
  return limit && mem_used(MEM_SESSION) > limit / parts * used;
}

/* Decides whether this address may connect. The reason is sent as it is. */
static const char *refuse(network *n, session *s, uint64_t now)
{
  err e;
  if (ban_find(&n->lim, &s->addr, time_wall_sec())) return "You may not connect from this address.";
  e = limits_connect(&n->lim, &s->addr, (unsigned)cfg_of(n, CFG_RATE_CONN_PER_IP_MIN),
                     (unsigned)cfg_of(n, CFG_RATE_SESSIONS_PER_IP), now);
  if (e == ERR_DENIED) return "Too many connections from your address. Please try again in a minute.";
  if (e != ERR_OK) return "The server is full. Please try again later.";
  s->counted = 1;
  return NULL;
}

static void admit(network *n, session *s, uint64_t now)
{
  const char *why;
  net_addr_format(&s->addr, s->addr_text);
  why = refuse(n, s, now);
  if (why) {
    session_close(s, why, now);
    return;
  }
  session_set_state(s, SESS_NEGOTIATE, now);
  telnet_start(&s->tn, &s->out);
}

static void accept_from(network *n, int listen_fd, uint64_t now)
{
  int fd, tries;
  net_addr a;
  for (tries = 0; tries < 64; tries++) {
    session *s;
    err e = net_accept(listen_fd, &fd, &a);
    if (e == ERR_BUSY) return;
    if (e != ERR_OK) {                 /* out of files, most likely: rest a while */
      n->accept_pause_ms = now + 1000;
      log_warn("cannot accept a connection");
      return;
    }
    s = n->count < n->max && !short_of_memory(4, 3) ? new_session(n, fd, now) : NULL;
    if (!s) {
      static const char full[] = "The server is full. Please try again later.\r\n";
      (void)net_write(fd, full, sizeof full - 1);
      net_close(fd);
      continue;
    }
    n->sessions[n->count++] = s;
    s->addr = a;
    s->secure = listen_fd == n->proxy_fd || net_addr_is_loopback(&a);
    if (listen_fd == n->proxy_fd) s->state = SESS_PROXY;
    else admit(n, s, now);
  }
}

/* Reading ------------------------------------------------------------------ */

static void add_line(network *n, session *s, uint64_t now)
{
  size_t len = s->line.len;
  if (s->state <= SESS_NEGOTIATE || s->state == SESS_CLOSING) return;
  s->input_ms = now;
  s->at_prompt = 0;                    /* the player pressed Enter */
  if (s->growing) { s->growing = 0; s->midline = 0; }
  if (s->line.odd) {
    /* Half a name or password would be another one, and nobody would know. */
    int refused = s->state != SESS_PLAYING || s->tn.echo;
    if (refused) session_tell_z(s, "Only the letters A to Z, digits and plain signs can be used here, so that was ignored.");
    else if (!s->letters_ms || time_since(now, s->letters_ms) >= 60000u) {
      s->letters_ms = now;
      session_tell_z(s, "Only the letters A to Z, digits and plain signs can be used here. The others were left out.");
    }
    if (refused) return;
  }
  if (s->pending_lines == 0) s->lines_lost = 0;
  if (s->pending_lines >= queue_lines(n, s) || s->pending_len + len + 2 > s->pending_cap) {
    if (!s->lines_lost) session_tell_z(s, "You are typing too quickly, so some of your lines are lost.");
    s->lines_lost = 1;
    return;
  }
  s->pending[s->pending_len] = (char)(unsigned char)(len & 255u);
  s->pending[s->pending_len + 1] = (char)(unsigned char)(len >> 8);
  memcpy(s->pending + s->pending_len + 2, s->line.buf, len);
  s->pending_len += len + 2;
  s->pending_lines++;
}

static void count_dropped(network *n, session *s, uint64_t now)
{
  if (time_since(now, s->dropped_ms) >= 60000u) { s->dropped_ms = now; s->dropped = 0; }
  if (++s->dropped <= (unsigned)cfg_of(n, CFG_INPUT_DROPPED_PER_MIN)) return;
  s->dropped = 0;
  if (s->dropped_warned) {
    session_close(s, "Your client keeps sending characters that cannot be used here. Goodbye.", now);
    return;
  }
  s->dropped_warned = 1;
  session_tell_z(s, "Your client is sending characters that cannot be used here. They are ignored.");
}

static void take_bytes(network *n, session *s, const char *p, size_t len, uint64_t now)
{
  size_t i;
  for (i = 0; i < len && s->state != SESS_CLOSING && !s->dead; i++) {
    int c = telnet_feed(&s->tn, (unsigned char)p[i], &s->out);
    switch (line_feed(&s->line, c)) {
      case LINE_READY:
        add_line(n, s, now);
        sys_wipe(s->line.buf, s->line.len);
        line_reset(&s->line);
        break;
      case LINE_TOO_LONG:
        sys_wipe(s->line.buf, s->line.max);
        line_reset(&s->line);
        s->at_prompt = 0;
        session_tell_z(s, "That line is too long, so it was ignored.");
        break;
      case LINE_DROPPED: count_dropped(n, s, now); break;
      default: break;
    }
  }
  if (s->tn.caps_changed) { s->tn.caps_changed = 0; session_refresh_caps(s); }
  session_check_hidden(s);
  if (buf_err(&s->out) != ERR_OK) s->dead = 1;
}

/* The PROXY line is gathered in the raw buffer before anything else. */
static void take_proxy(network *n, session *s, uint64_t now)
{
  size_t have = s->line.len;           /* borrowed as a counter until now */
  int used = proxy_parse(s->raw, have, &s->addr);
  if (used == 0) return;
  if (used < 0) {
    log_warn("a connection on the proxy port did not start with a PROXY line");
    s->dead = 1;
    return;
  }
  s->line.len = 0;
  admit(n, s, now);
  take_bytes(n, s, s->raw + used, have - (size_t)used, now);
}

static double byte_burst(const network *n, const session *s)
{
  double rate = (double)cfg_of(n, CFG_RATE_BYTES_PER_SEC) * s->factor;
  return rate * 2 > (double)s->raw_cap ? rate * 2 : (double)s->raw_cap;
}

static void read_from(network *n, session *s, uint64_t now)
{
  long got;
  size_t held = s->state == SESS_PROXY ? s->line.len : 0;   /* PROXY bytes so far */
  double rate = (double)cfg_of(n, CFG_RATE_BYTES_PER_SEC) * s->factor;
  size_t room = s->raw_cap - held;
  double left = bucket_left(&s->byte_rate, rate, byte_burst(n, s), now);
  if (left < 1) return;
  if ((double)room > left) room = (size_t)left;
  got = net_read(s->fd, s->raw + held, room);
  if (got == NET_WOULD_BLOCK) return;
  if (got == NET_EOF || got == NET_ERROR) { s->dead = 1; return; }
  bucket_spend(&s->byte_rate, (double)got);
  if (s->state == SESS_PROXY) {
    s->line.len = held + (size_t)got;
    take_proxy(n, s, now);
    if (s->state != SESS_PROXY) sys_wipe(s->raw, s->raw_cap);
    return;
  }
  take_bytes(n, s, s->raw, (size_t)got, now);
  sys_wipe(s->raw, (size_t)got);                          /* a password may be sent before it is asked for */
}

int net_wait(network *n, int timeout_ms)
{
  size_t i, k = 0, first;
  uint64_t now = time_mono_ms();
  int woke = 0, accept_now = now >= n->accept_pause_ms;
  size_t count = n->count;
  n->items[k].fd = n->wake ? n->wake->fds[0] : -1;
  n->items[k++].want = NET_IN;
  n->items[k].fd = accept_now ? n->listen_fd : -1;
  n->items[k++].want = NET_IN;
  n->items[k].fd = accept_now ? n->proxy_fd : -1;
  n->items[k++].want = NET_IN;
  first = k;
  for (i = 0; i < count; i++) {
    session *s = n->sessions[i];
    int want = 0;
    double rate = (double)cfg_of(n, CFG_RATE_BYTES_PER_SEC) * s->factor;
    if (!s->dead && s->state != SESS_CLOSING && bucket_left(&s->byte_rate, rate, byte_burst(n, s), now) >= 1) want |= NET_IN;
    if (!s->dead && s->out.len > 0) want |= NET_OUT;
    /* With nothing to wait for, a hang-up would wake poll again and again. */
    n->items[k].fd = want ? s->fd : -1;
    n->items[k++].want = want;
  }
  if (net_poll(n->items, k, timeout_ms) <= 0) return 0;
  now = time_mono_ms();
  if (n->wake && n->items[0].got) { wake_drain(n->wake); woke = 1; }
  for (i = 0; i < count; i++) {
    session *s = n->sessions[i];
    int got = n->items[first + i].got;
    if (got & NET_IN) read_from(n, s, now);
    else if (got & NET_HUP) s->dead = 1;
  }
  if (n->items[1].got & NET_IN) accept_from(n, n->listen_fd, now);
  if (n->items[2].got & NET_IN) accept_from(n, n->proxy_fd, now);
  return woke;
}

/* Running ------------------------------------------------------------------ */

static int may_run(const network *n, session *s, uint64_t now)
{
  if (s->dead || s->pending_lines == 0 || s->state == SESS_CLOSING || s->state <= SESS_NEGOTIATE) return 0;
  if (s->state == SESS_WAIT || s->busy || session_held(s, now)) return 0;
  /* What was typed ahead is meant for the questions that are still to come. */
  if (s->answering || s->leaving || (s->state == SESS_CHARGEN && !s->asking)) return 0;
  return bucket_left(&s->cmd_rate, (double)cfg_of(n, CFG_RATE_CMD_PER_SEC) * s->factor,
                     (double)cfg_of(n, CFG_RATE_CMD_BURST) * s->factor, now) >= 1;
}

int net_lines_ready(network *n, uint64_t now)
{
  size_t i;
  for (i = 0; i < n->count; i++) if (may_run(n, n->sessions[i], now)) return 1;
  return 0;
}

unsigned net_run_lines(network *n, uint64_t slice_us)
{
  uint64_t start = time_mono_us(), t0 = start;
  unsigned ran = 0, before;
  if (n->count == 0) return 0;
  do {
    size_t i, count = n->count;
    before = ran;
    for (i = 0; i < count; i++) {
      session *s = n->sessions[(n->turn + i) % count];
      size_t len;
      uint64_t t1, before_us;
      if (!may_run(n, s, t0 / 1000u)) continue;
      if (!session_next_line(s, n->line, &len)) continue;
      bucket_spend(&s->cmd_rate, 1);
      s->want_prompt = 1;
      before_us = s->total_us;
      session_log(s);
      n->on_line(n->ctx, s, n->line, len);
      sys_wipe(n->line, len);
      ran++;
      t1 = time_mono_us();
      before_us = s->total_us - before_us;                /* a command has charged its own part already */
      session_charge(s, n->cfg, t1 - t0 > before_us ? t1 - t0 - before_us : 0, t1 / 1000u);
      t0 = t1;
      session_log(NULL);
      if (t1 - start >= slice_us) { n->turn = (n->turn + i + 1) % count; return ran; }
    }
  } while (ran > before);
  n->turn = n->count ? (n->turn + 1) % n->count : 0;
  return ran;
}

void net_tick(network *n, uint64_t now)
{
  size_t i;
  if (now >= n->tidy_ms) {
    n->tidy_ms = now + 60000u;
    limits_tidy(&n->lim, now);
    ban_tidy(&n->lim, time_wall_sec());
  }
  for (i = 0; i < n->count; i++) {
    session *s = n->sessions[i];
    fit_limits(n, s);
    if (s->state == SESS_PROXY && time_since(now, s->connected_ms) > PROXY_MS) {
      log_warn("no PROXY line came in time");
      s->dead = 1;
    }
    if (s->state == SESS_NEGOTIATE && (telnet_settled(&s->tn) || time_since(now, s->state_ms) >= NEGOTIATE_MS)) {
      session_refresh_caps(s);
      session_log(s);
      n->on_open(n->ctx, s);
      session_log(NULL);
    }
    if (s->hold_until_ms && s->hold_until_ms <= now) {
      s->hold_until_ms = 0;
      if (s->state != SESS_CLOSING) session_tell_z(s, "You may go on.");
    }
  }
}

static void send_to(session *s)
{
  size_t sent = 0;
  while (sent < s->out.len) {
    long r = net_write(s->fd, s->out.data + sent, s->out.len - sent);
    if (r == NET_WOULD_BLOCK) break;
    if (r <= 0) { s->dead = 1; break; }
    sent += (size_t)r;
  }
  buf_drop_front(&s->out, sent);
  if (s->out.len == 0 && s->out.cap > OUT_KEPT) buf_free(&s->out);
}

/* Clients that do not read could together take the memory of all the others.
 * The one that holds most goes first. */
static void make_room(network *n)
{
  size_t i;
  session *most = NULL;
  if (!short_of_memory(8, 7)) return;
  for (i = 0; i < n->count; i++) if (!n->sessions[i]->dead && (!most || n->sessions[i]->out.cap > most->out.cap)) most = n->sessions[i];
  if (!most || most->out.cap <= OUT_KEPT) return;
  most->dead = 1;
  log_warn("sessions need too much memory; session %lu had %lu bytes to read and was disconnected", UL(most->id), UL(most->out.len));
}

void net_flush(network *n, uint64_t now)
{
  size_t i = 0;
  make_room(n);
  while (i < n->count) {
    session *s = n->sessions[i];
    if (!s->dead && s->state != SESS_CLOSING && s->want_prompt && !s->busy) {
      s->want_prompt = 0;
      session_log(s);
      n->on_prompt(n->ctx, s);                            /* may want it again, to be asked next time */
      session_log(NULL);
    }
    if (!s->dead && s->out.len > 0) send_to(s);
    if (s->state == SESS_CLOSING && (s->out.len == 0 || time_since(now, s->state_ms) > CLOSE_MS)) s->dead = 1;
    if (!s->dead) { i++; continue; }
    n->count--;                                           /* out of the list first: closing may look others up */
    memmove(n->sessions + i, n->sessions + i + 1, (n->count - i) * sizeof *n->sessions);
    session_log(s);
    if (n->on_close) n->on_close(n->ctx, s);
    session_log(NULL);
    free_session(n, s);
  }
}
