/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The telnet protocol against clients that say everything there is to say.
 * Each row takes one of the 256 options. Whatever comes, the server answers
 * little, never talks in a circle, and reads the text that follows.
 */
#include "test.h"

#include "random.h"
#include "telnet.h"

enum { SE = 240, SB = 250, WILL = 251, WONT = 252, DO = 253, DONT = 254, IAC = 255 };
enum { ECHO = 1, TTYPE = 24, NAWS = 31 };
static const unsigned char verbs[] = { WILL, WONT, DO, DONT };
#define SUB_MAX 64
#define OPTION ((int)(test_row() & 255))

typedef struct wire { telnet t; char sub[SUB_MAX]; buffer reply, data; } wire;

static void begin(wire *w)
{
  telnet_init(&w->t, w->sub, SUB_MAX);
  buf_clear(&w->reply);
  buf_clear(&w->data);
}

static void open_wire(wire *w) { buf_init(&w->reply, MEM_GENERAL, 0); buf_init(&w->data, MEM_GENERAL, 0); begin(w); }
static void close_wire(wire *w) { buf_free(&w->reply); buf_free(&w->data); }

static void take(wire *w, const unsigned char *p, size_t n)
{
  size_t i;
  for (i = 0; i < n; i++) {
    int c = telnet_feed(&w->t, p[i], &w->reply);
    if (c >= 0) buf_add_c(&w->data, (char)(unsigned char)c);
    CHECK(c >= TELNET_ERASE_LINE && c < 256 && w->t.sub_len <= SUB_MAX);
  }
}

static void take3(wire *w, int verb, int opt)
{
  unsigned char m[3];
  m[0] = IAC;
  m[1] = (unsigned char)verb;
  m[2] = (unsigned char)opt;
  take(w, m, 3);
}

/* It can be drawn on, and text is read as text again. */
static void is_sane(wire *w)
{
  const term_caps *c = &w->t.caps;
  CHECK(c->width >= 40 && c->width <= 250 && c->height >= 10 && c->height <= 100);
  CHECK(c->colors == 0 || c->colors == 16 || c->colors == 256 || c->colors == 16777216);
  buf_clear(&w->data);
  take(w, (const unsigned char *)"ok", 2);
  CHECK(w->data.len == 2 && memcmp(w->data.data, "ok", 2) == 0);
}

/* Every way to say up to five things about the option: a refusal is said
 * once, the type is asked for once, and nothing else is ever answered. */
static void t_verbs(void)
{
  wire w;
  unsigned long len, total, code;
  int opt = OPTION;
  open_wire(&w);
  for (len = 1; len <= 5; len++) for (code = 0, total = 1ul << (2 * len); code < total; code++) {
    unsigned long i;
    unsigned char want[16];
    size_t n = 0;
    int no_will = 0, no_do = 0, asked = 0;
    begin(&w);
    for (i = 0; i < len; i++) {
      int v = verbs[(code >> (2 * i)) & 3];
      if (v == DO && !no_do) { no_do = 1; want[n++] = IAC; want[n++] = WONT; want[n++] = (unsigned char)opt; }
      if (v == WILL && opt != NAWS && opt != TTYPE && !no_will) { no_will = 1; want[n++] = IAC; want[n++] = DONT; want[n++] = (unsigned char)opt; }
      if (opt == TTYPE && (v == WILL || v == WONT) && !asked) {
        asked = 1;
        if (v == WILL) { want[n++] = IAC; want[n++] = SB; want[n++] = TTYPE; want[n++] = 1; want[n++] = IAC; want[n++] = SE; }
      }
      take3(&w, v, opt);
    }
    if (w.reply.len != n || (n && memcmp(w.reply.data, want, n) != 0) || w.data.len != 0) {
      fprintf(stderr, "  option %d, sequence %lu of %lu: %lu bytes of answer instead of %lu\n", opt, code, len, UL(w.reply.len), UL(n));
      CHECK(0);
    }
    is_sane(&w);
  }
  close_wire(&w);
}

/* Subnegotiations of every length and content, whole, cut off, or lost. */
static void t_subs(void)
{
  static const size_t lengths[] = { 0, 1, 2, 3, 4, 5, 20, SUB_MAX - 1, SUB_MAX, SUB_MAX + 1, 300 };
  wire w;
  size_t i, k;
  int opt = OPTION, ending, round;
  open_wire(&w);
  for (round = 0; round < 4; round++) for (ending = 0; ending < 5; ending++) for (i = 0; i < ARRAY_LEN(lengths); i++) {
    unsigned char m[700];
    size_t n = 0;
    begin(&w);
    if (round & 1) take3(&w, WILL, opt);                   /* sometimes it was agreed on */
    m[n++] = IAC;
    m[n++] = SB;
    if (ending != 4) m[n++] = (unsigned char)opt;          /* the option itself can be missing */
    if (ending != 4 && opt == IAC) m[n++] = IAC;
    for (k = 0; k < lengths[i] && ending != 4; k++) {
      m[n] = (unsigned char)(round == 0 ? 0 : round == 1 ? 255 : test_below(256));
      if (m[n++] == IAC) m[n++] = IAC;
    }
    m[n++] = IAC;
    if (ending == 0 || ending == 4) m[n++] = SE;
    else if (ending == 1) { m[n++] = SB; m[n++] = (unsigned char)opt; if (opt == IAC) m[n++] = IAC; m[n++] = IAC; m[n++] = SE; }
    else if (ending == 2) { m[n++] = DO; m[n++] = (unsigned char)opt; }
    else m[n++] = (unsigned char)test_below(240);          /* no command at all */
    take(&w, m, n);
    CHECK_U(w.data.len, 0);
    CHECK(w.reply.len <= 12);
    is_sane(&w);
  }
  close_wire(&w);
}

/* Clients that answer everything in the same way, on and on. */
static void t_peers(void)
{
  static const unsigned char answers[][4] = {              /* to WILL, WONT, DO, DONT */
    { DO, DONT, WILL, WONT }, { DONT, DONT, WONT, WONT }, { DO, DO, WILL, WILL }, { WILL, WONT, DO, DONT }, { DONT, DO, WONT, WILL }
  };
  wire w;
  size_t who;
  int opt = OPTION, hides;
  open_wire(&w);
  for (hides = 0; hides < 2; hides++) for (who = 0; who < ARRAY_LEN(answers) + 1; who++) {
    unsigned turn, said = 0;
    begin(&w);
    telnet_start(&w.t, &w.reply);
    take3(&w, WILL, opt);
    take3(&w, DO, opt);
    for (turn = 0; turn < 40 && w.reply.len > 0; turn++) {
      unsigned char got[200];
      size_t n = w.reply.len, i = 0;
      CHECK(n < sizeof got);
      memcpy(got, w.reply.data, n);
      buf_clear(&w.reply);
      if (hides && turn < 6) telnet_hide_typing(&w.t, (int)(turn & 1) == 0, &w.reply);
      while (i < n) {
        CHECK(got[i] == IAC && i + 2 < n);
        if (got[i + 1] == SB) {                            /* the only one it sends */
          static const unsigned char name[] = { IAC, SB, TTYPE, 0 }, end[] = { IAC, SE };
          CHECK(i + 6 <= n && got[i + 2] == TTYPE && got[i + 3] == 1 && got[i + 4] == IAC && got[i + 5] == SE);
          i += 6;
          said++;
          take(&w, name, 4);
          { unsigned char z[2]; z[0] = (unsigned char)('a' + (who == 2 ? 0 : turn % 26)); take(&w, z, 1); }
          take(&w, end, 2);
          continue;
        }
        CHECK(got[i + 1] >= WILL);
        said++;
        if (who < ARRAY_LEN(answers)) take3(&w, answers[who][got[i + 1] - WILL], got[i + 2]);
        else take3(&w, verbs[test_below(4)], got[i + 2]);
        i += 3;
      }
    }
    if (turn == 40 || said > 24) { fprintf(stderr, "  option %d, client %lu: %u messages, %u turns\n", opt, UL(who), said, turn); CHECK(0); }
    is_sane(&w);
  }
  close_wire(&w);
}

/* What is text and what is not, worked out in another way: by removing one
 * command after the other. */
static size_t text_of(const unsigned char *p, size_t n, unsigned char *out)
{
  size_t i = 0, k = 0;
  while (i < n) {
    if (p[i] != IAC) { out[k++] = p[i++]; continue; }
    if (++i == n) break;
    if (p[i] == IAC) { out[k++] = IAC; i++; continue; }
    if (p[i] >= WILL) { i += 2; continue; }
    if (p[i++] != SB) continue;
    while (i < n) {                                        /* up to a command that is not a doubled 255 */
      if (p[i] != IAC) { i++; continue; }
      if (i + 1 < n && p[i + 1] == IAC) { i += 2; continue; }
      break;
    }
    if (i + 1 < n && p[i + 1] == SE) i += 2;               /* else that command is read as one */
  }
  return k;
}

static void t_streams(void)
{
  enum { N = 3000 };
  static unsigned char in[N], out[N];
  static const unsigned char often[] = { IAC, IAC, IAC, SB, SB, SE, SE, WILL, WONT, DO, DONT, ECHO, TTYPE, NAWS, 0, 'a' };
  wire w;
  size_t i, n, k;
  int round;
  open_wire(&w);
  for (round = 0; round < 10; round++) {
    begin(&w);
    for (i = 0; i < N; i++) in[i] = test_below(4) ? often[test_below(ARRAY_LEN(often))] : test_below(3) ? (unsigned char)OPTION : (unsigned char)test_below(256);
    n = text_of(in, N, out);
    for (i = k = 0; i < N; i++) {
      int c = telnet_feed(&w.t, in[i], &w.reply);
      if (c == TELNET_NOTHING || c == TELNET_ERASE || c == TELNET_ERASE_LINE) continue;
      if (k >= n || out[k] != c) { fprintf(stderr, "  byte %lu: %d is not what comes next\n", UL(i), c); CHECK(0); }
      k++;
    }
    CHECK_U(k, n);
    CHECK(w.reply.len <= 256 * 6 + 4 * 6 + 6);             /* each option refused once, each way */
  }
  close_wire(&w);
}

const test_case suite_wire[] = {
  { "verbs", t_verbs, T_ROWS(256) },
  { "subs", t_subs, T_ROWS(256) },
  { "peers", t_peers, T_ROWS(256) },
  { "streams", t_streams, T_ROWS(256) },
  { NULL, NULL, 0 }
};
