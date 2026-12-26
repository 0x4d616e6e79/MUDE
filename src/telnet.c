/* SPDX-License-Identifier: GPL-2.0-only */
#include "telnet.h"

#include <ctype.h>
#include <string.h>

enum { SE = 240, EC = 247, EL = 248, SB = 250, WILL = 251, WONT = 252, DO = 253, DONT = 254, IAC = 255 };
enum { OPT_ECHO = 1, OPT_TTYPE = 24, OPT_NAWS = 31 };
enum { S_DATA, S_IAC, S_OPTION, S_SUB, S_SUB_IAC };
enum { TTYPE_IS = 0, TTYPE_SEND = 1, TTYPE_MAX = 4 };

void telnet_init(telnet *t, char *sub, size_t sub_max)
{
  memset(t, 0, sizeof *t);
  t->sub = sub;
  t->sub_max = sub_max;
  caps_default(&t->caps);
}

static void say(buffer *reply, int command, int option)
{
  char m[3];
  m[0] = (char)(unsigned char)IAC;
  m[1] = (char)(unsigned char)command;
  m[2] = (char)(unsigned char)option;
  buf_add(reply, m, 3);
}

void telnet_start(telnet *t, buffer *reply)
{
  (void)t;
  say(reply, DO, OPT_NAWS);
  say(reply, DO, OPT_TTYPE);
}

void telnet_hide_typing(telnet *t, int hide, buffer *reply)
{
  if (t->echo == (hide != 0)) return;
  t->echo = hide != 0;
  say(reply, hide ? WILL : WONT, OPT_ECHO);
  /* A client answers each change once, so a no may be meant for an older one. */
  if (hide) { if (t->echo_wills < 255) t->echo_wills++; }
  else if ((t->echo_agreed || t->echo_wills) && t->echo_wonts < 255) t->echo_wonts++;
}

int telnet_typing_shown(const telnet *t) { return t->echo_refused || !t->answers; }

static void echo_allowed(telnet *t)
{
  if (t->echo_wills) t->echo_wills--;
  t->echo_agreed = 1;
  t->echo_refused = 0;
}

static void echo_forbidden(telnet *t)
{
  if (t->echo_agreed) {
    t->echo_agreed = 0;
    if (t->echo_wonts) { t->echo_wonts--; return; }       /* it only says that it has heard */
  } else if (t->echo_wills) {
    t->echo_wills--;
    if (t->echo_wonts) t->echo_wonts--;                   /* nothing changes there, so it will not answer */
  } else return;
  t->echo_refused = 1;
}

int telnet_settled(const telnet *t)
{
  return t->naws_seen && t->ttype_seen && t->ttype_asked == 0;
}

/* True the first time only, so that a refusal is never repeated. */
static int first_time(uint8_t *bits, int option)
{
  uint8_t mask = (uint8_t)(1u << (option & 7));
  if (bits[option >> 3] & mask) return 0;
  bits[option >> 3] = (uint8_t)(bits[option >> 3] | mask);
  return 1;
}

static void ask_type(telnet *t, buffer *reply)
{
  static const unsigned char m[] = { IAC, SB, OPT_TTYPE, TTYPE_SEND, IAC, SE };
  t->ttype_asked++;
  buf_add(reply, (const char *)m, sizeof m);
}

static void option(telnet *t, int command, int opt, buffer *reply)
{
  t->answers = 1;
  switch (command) {
    case WILL:
      if (opt == OPT_NAWS) { t->naws_seen = 1; return; }
      if (opt == OPT_TTYPE) {
        if (!t->ttype_seen) { t->ttype_seen = 1; ask_type(t, reply); }
        return;
      }
      if (first_time(t->refused_will, opt)) say(reply, DONT, opt);
      return;
    case WONT:
      if (opt == OPT_NAWS) t->naws_seen = 1;
      if (opt == OPT_TTYPE) { t->ttype_seen = 1; t->ttype_asked = 0; }
      return;
    case DO:
      if (opt == OPT_ECHO && (t->echo || t->echo_wills)) { echo_allowed(t); return; }
      if (first_time(t->refused_do, opt)) say(reply, WONT, opt);
      return;
    default:              /* DONT: nothing else to stop doing */
      if (opt == OPT_ECHO) echo_forbidden(t);
      return;
  }
}

static uint16_t clamp_size(unsigned v, unsigned low, unsigned high)
{
  return (uint16_t)(v < low ? low : v > high ? high : v);
}

static int has(const char *text, const char *word) { return strstr(text, word) != NULL; }

static void terminal_type(telnet *t, const char *p, size_t n, buffer *reply)
{
  char name[sizeof t->last_type];
  size_t i, len = n < sizeof name - 1 ? n : sizeof name - 1;
  if (t->ttype_asked == 0) return;                  /* nobody asked */
  for (i = 0; i < len; i++) name[i] = (char)toupper((unsigned char)p[i]);
  name[len] = 0;
  if (strncmp(name, "MTTS ", 5) == 0) {
    unsigned long bits = 0;
    for (i = 5; name[i] >= '0' && name[i] <= '9' && i < 12; i++) bits = bits * 10u + (unsigned long)(name[i] - '0');
    t->caps.colors = bits & 256 ? 16777216 : bits & 8 ? 256 : bits & 1 ? 16 : t->caps.colors;
    t->caps.utf8 = (bits & 4) != 0;
    t->caps.reader = (bits & 64) != 0;
    t->ttype_asked = 0;                             /* it is always the last one */
  } else {
    if (has(name, "TRUECOLOR") || has(name, "24BIT") || has(name, "DIRECT")) t->caps.colors = 16777216;
    else if (has(name, "256COLOR") && t->caps.colors < 256) t->caps.colors = 256;
    else if (strcmp(name, "DUMB") == 0) t->caps.colors = 0;
    /* A name given twice means the list is at its end. */
    if (strcmp(name, t->last_type) == 0 || t->ttype_asked >= TTYPE_MAX) t->ttype_asked = 0;
    else ask_type(t, reply);
    memcpy(t->last_type, name, sizeof name);
  }
  t->caps_changed = 1;
}

static void subnegotiation(telnet *t, buffer *reply)
{
  const unsigned char *b = (const unsigned char *)t->sub;
  if (t->sub_bad || !t->sub_open) return;
  if (t->sub_option == OPT_NAWS && t->sub_len == 4) {
    unsigned w = b[0] * 256u + b[1], h = b[2] * 256u + b[3];
    if (w) t->caps.width = clamp_size(w, 40, 250);   /* 0 means "not known" */
    if (h) t->caps.height = clamp_size(h, 10, 100);
    t->caps_changed = 1;
  } else if (t->sub_option == OPT_TTYPE && t->sub_len >= 1 && b[0] == TTYPE_IS) {
    terminal_type(t, t->sub + 1, t->sub_len - 1, reply);
  }
}

static void sub_byte(telnet *t, unsigned char c)
{
  if (!t->sub_open) { t->sub_open = 1; t->sub_option = c; return; }
  if (t->sub_len >= t->sub_max) { t->sub_bad = 1; return; }
  t->sub[t->sub_len++] = (char)c;
}

int telnet_feed(telnet *t, unsigned char c, buffer *reply)
{
  switch (t->state) {
    case S_DATA:
      if (c != IAC) return c;
      t->state = S_IAC;
      return TELNET_NOTHING;
    case S_IAC:
      t->state = S_DATA;
      switch (c) {
        case IAC: return IAC;                       /* a data byte, soon dropped */
        case WILL: case WONT: case DO: case DONT:
          t->command = c;
          t->state = S_OPTION;
          return TELNET_NOTHING;
        case SB:
          t->sub_open = t->sub_bad = 0;
          t->sub_len = 0;
          t->state = S_SUB;
          return TELNET_NOTHING;
        case EC: return TELNET_ERASE;
        case EL: return TELNET_ERASE_LINE;
        default: return TELNET_NOTHING;
      }
    case S_OPTION:
      t->state = S_DATA;
      option(t, t->command, c, reply);
      return TELNET_NOTHING;
    case S_SUB:
      if (c == IAC) t->state = S_SUB_IAC; else sub_byte(t, c);
      return TELNET_NOTHING;
    default:                                        /* S_SUB_IAC */
      if (c == IAC) { sub_byte(t, c); t->state = S_SUB; return TELNET_NOTHING; }
      if (c == SE) { subnegotiation(t, reply); t->state = S_DATA; return TELNET_NOTHING; }
      /* A command inside a subnegotiation: the end was lost. Act on it. */
      t->state = S_IAC;
      return telnet_feed(t, c, reply);
  }
}

/* Lines -------------------------------------------------------------------- */

enum { K_DROP, K_TEXT, K_CR, K_LF, K_ERASE, K_TAB, K_NUL };

static int key_kind(int c)
{
  /* Built once: which of the 256 bytes mean what. */
  static unsigned char table[256];
  static int ready;
  if (!ready) {
    int i;
    for (i = 0x20; i <= 0x7e; i++) table[i] = K_TEXT;
    table['\r'] = K_CR;
    table['\n'] = K_LF;
    table[0x08] = table[0x7f] = K_ERASE;
    table['\t'] = K_TAB;
    table[0] = K_NUL;
    ready = 1;
  }
  return table[c & 255];
}

void line_init(line_editor *l, char *buf, size_t max)
{
  memset(l, 0, sizeof *l);
  l->buf = buf;
  l->max = max;
}

void line_reset(line_editor *l) { l->len = 0; l->too_long = l->odd = 0; }

line_event line_feed(line_editor *l, int c)
{
  int kind, after_cr = l->last_cr;
  if (c == TELNET_NOTHING) return LINE_MORE;
  l->last_cr = 0;
  if (c == TELNET_ERASE_LINE) { l->len = 0; return LINE_MORE; }
  kind = c == TELNET_ERASE ? K_ERASE : key_kind(c);
  switch (kind) {
    case K_LF:
      if (after_cr) return LINE_MORE;               /* the second half of CR LF */
      return l->too_long ? LINE_TOO_LONG : LINE_READY;
    case K_CR:
      l->last_cr = 1;
      return l->too_long ? LINE_TOO_LONG : LINE_READY;
    case K_NUL:
      return after_cr ? LINE_MORE : LINE_DROPPED;
    case K_ERASE:
      if (l->len > 0 && !l->too_long) l->len--;
      return LINE_MORE;
    case K_TEXT: case K_TAB:
      if (l->len >= l->max) { l->too_long = 1; return LINE_MORE; }
      l->buf[l->len++] = kind == K_TAB ? ' ' : (char)c;
      return LINE_MORE;
    default:
      if (c >= 0x80) l->odd = 1;
      return LINE_DROPPED;
  }
}

/* PROXY protocol, version 1 ------------------------------------------------ */

static int port_ok(const char *p, size_t n)
{
  unsigned v = 0;
  size_t i;
  if (n == 0 || n > 5 || (p[0] == '0' && n > 1)) return 0;
  for (i = 0; i < n; i++) {
    if (p[i] < '0' || p[i] > '9') return 0;
    v = v * 10u + (unsigned)(p[i] - '0');
  }
  return v <= 65535;
}

int proxy_parse(const char *p, size_t n, net_addr *from)
{
  static const char head[] = "PROXY TCP";
  size_t i, len, field = 0, start, wanted = n < 9 ? n : 9;
  const char *end;
  net_addr to;
  if (memcmp(p, head, wanted) != 0) return -1;
  end = n ? memchr(p, '\n', n < PROXY_LINE_MAX ? n : PROXY_LINE_MAX) : NULL;
  if (!end) return n >= PROXY_LINE_MAX ? -1 : 0;
  len = (size_t)(end - p);
  if (len < 12 || p[len - 1] != '\r' || (p[9] != '4' && p[9] != '6') || p[10] != ' ') return -1;
  len--;
  start = 11;
  for (i = start; i <= len; i++) {
    size_t fl = i - start;
    if (i < len && p[i] != ' ') continue;
    if (field == 0 && !net_addr_parse(p + start, fl, from)) return -1;
    if (field == 1 && !net_addr_parse(p + start, fl, &to)) return -1;
    if (field >= 2 && !port_ok(p + start, fl)) return -1;
    if (++field > 4) return -1;
    start = i + 1;
  }
  if (field != 4) return -1;
  if (p[9] == '4' && (from->family != 4 || to.family != 4)) return -1;
  return (int)(end - p) + 1;
}
