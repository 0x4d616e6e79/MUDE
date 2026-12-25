/* SPDX-License-Identifier: GPL-2.0-only */
#include "test.h"

#include <stdlib.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include "client.h"
#include "log.h"
#include "markup.h"
#include "net.h"
#include "platform_file.h"
#include "platform_time.h"

/* Telnet ------------------------------------------------------------------- */

typedef struct feed {
  telnet t;
  line_editor l;
  char sub[64], line[512];
  buffer reply, lines;       /* each line followed by "|", "!" for a long one */
  unsigned dropped;
} feed;

static void feed_open(feed *f)
{
  memset(f, 0, sizeof *f);
  telnet_init(&f->t, f->sub, sizeof f->sub);
  line_init(&f->l, f->line, sizeof f->line);
  buf_init(&f->reply, MEM_GENERAL, 0);
  buf_init(&f->lines, MEM_GENERAL, 0);
}

static void feed_close(feed *f) { buf_free(&f->reply); buf_free(&f->lines); }

static void feed_bytes(feed *f, const char *p, size_t n)
{
  size_t i;
  for (i = 0; i < n; i++) {
    line_event e = line_feed(&f->l, telnet_feed(&f->t, (unsigned char)p[i], &f->reply));
    CHECK(f->l.len <= f->l.max && f->t.sub_len <= f->t.sub_max);
    if (e == LINE_READY) { buf_add(&f->lines, f->l.buf, f->l.len); buf_add_c(&f->lines, '|'); line_reset(&f->l); }
    if (e == LINE_TOO_LONG) { buf_add_c(&f->lines, '!'); line_reset(&f->l); }
    if (e == LINE_DROPPED) f->dropped++;
  }
}

#define FEED(f, lit) feed_bytes((f), (lit), sizeof(lit) - 1)

static void t_telnet_options(void)
{
  feed f;
  feed_open(&f);
  telnet_start(&f.t, &f.reply);
  CHECK_MEM(f.reply.data, f.reply.len, "\377\375\037\377\375\030");
  buf_clear(&f.reply);
  FEED(&f, "\377\373\037" "\377\372\037\000\144\000\036\377\360");
  CHECK_U(f.t.caps.width, 100);
  CHECK_U(f.t.caps.height, 30);
  CHECK(!telnet_settled(&f.t));
  FEED(&f, "\377\373\030");
  CHECK_MEM(f.reply.data, f.reply.len, "\377\372\030\001\377\360");
  FEED(&f, "\377\372\030\000MUDLET\377\360");
  FEED(&f, "\377\372\030\000xterm-256color\377\360");
  CHECK_U(f.t.caps.colors, 256);
  FEED(&f, "\377\372\030\000MTTS 325\377\360");       /* 256 + 64 + 4 + 1 */
  CHECK_U(f.t.caps.colors, 16777216);
  CHECK(f.t.caps.utf8 && f.t.caps.reader && telnet_settled(&f.t));
  CHECK_U(f.lines.len, 0);
  CHECK_U(f.l.len, 0);
  /* An answer nobody asked for changes nothing. */
  FEED(&f, "\377\372\030\000MTTS 0\377\360");
  CHECK(f.t.caps.utf8);
  feed_close(&f);
}

/* o: any option; h: the server hides typing; s: shows it again; y and n: DO and
 * DONT ECHO. A client answers each change once, and late. */
static const struct { const char *does; int shown; } echoes[] = {
  { "h", 1 }, { "oh", 0 }, { "ohy", 0 }, { "ohn", 1 }, { "hy", 0 }, { "hn", 1 },
  { "ohysn", 0 }, { "ohysnh", 0 }, { "ohysnhy", 0 }, { "ohyshny", 0 }, { "ohshyny", 0 }, { "ohyshn", 0 },
  { "ohshnn", 1 }, { "ohsn", 1 }, { "ohsnh", 1 }, { "ohsnhn", 1 }, { "ohnsh", 1 }, { "ohnshy", 0 }, { "ohnshn", 1 },
  { "ohyn", 1 }, { "ohyny", 0 }, { "ohynyn", 1 }, { "ohyyyy", 0 }, { "ohnnnn", 1 }, { "oy", 0 }, { "on", 0 }, { "onh", 0 }, { "oyyyh", 0 }, { "oyyyhn", 1 },
  { "ohyshyshyshynynynyny", 0 }, { "ohyshshshsnyny", 0 }, { "ohhhhhy", 0 }, { "ohhhhhn", 1 }, { "ohysssn", 0 }, { "ohysssnhn", 1 }
};

static void t_telnet_echo(void)
{
  const char *p;
  feed f;
  feed_open(&f);
  for (p = echoes[test_row()].does; *p; p++) {
    if (*p == 'o') FEED(&f, "\377\374\037");
    else if (*p == 'h' || *p == 's') telnet_hide_typing(&f.t, *p == 'h', &f.reply);
    else if (*p == 'y') FEED(&f, "\377\375\001"); else FEED(&f, "\377\376\001");
  }
  if (telnet_typing_shown(&f.t) != echoes[test_row()].shown) { fprintf(stderr, "  %s\n", echoes[test_row()].does); CHECK(0); }
  feed_close(&f);
}

static void t_telnet_no_loops(void)
{
  feed f;
  int i;
  feed_open(&f);
  for (i = 0; i < 10000; i++) {
    char m[3];
    m[0] = '\377';
    m[1] = (char)(unsigned char)(251 + test_below(4));
    m[2] = (char)(unsigned char)test_below(256);
    feed_bytes(&f, m, 3);
  }
  /* One refusal for each option and direction, and one terminal question. */
  CHECK(f.reply.len <= 256 * 3 * 2 + 6);
  i = (int)f.reply.len;
  for (i = 0; i < 100; i++) FEED(&f, "\377\372\030\000SAME\377\360");
  CHECK(f.reply.len <= 256 * 3 * 2 + 6 + 6 * 4);
  feed_close(&f);
}

static void t_telnet_bad_sub(void)
{
  feed f;
  int i;
  feed_open(&f);
  FEED(&f, "\377\373\030\377\372\030\000");
  for (i = 0; i < 1000000; i++) FEED(&f, "A");         /* never ends */
  CHECK_U(f.l.len, 0);
  FEED(&f, "\377\360ok\r\n");
  CHECK_MEM(f.lines.data, f.lines.len, "ok|");
  CHECK_U(f.t.caps.colors, 16);
  /* Screen sizes at both ends, the wrong length, and an empty one. */
  FEED(&f, "\377\372\037\000\000\000\000\377\360");
  CHECK(f.t.caps.width == 80 && f.t.caps.height == 24);
  FEED(&f, "\377\372\037\377\377\377\377\377\377\377\377\377\360");
  CHECK(f.t.caps.width == 250 && f.t.caps.height == 100);
  FEED(&f, "\377\372\037\000\001\000\001\377\360");
  CHECK(f.t.caps.width == 40 && f.t.caps.height == 10);
  FEED(&f, "\377\372\037\000\120\000\377\360" "\377\372\377\360" "\377\372\037\377\360");
  CHECK(f.t.caps.width == 40 && f.t.caps.height == 10);
  /* The end marker was lost: the next command still counts. */
  FEED(&f, "\377\372\037\000\377\373\001x\r\n");
  CHECK_MEM(f.lines.data, f.lines.len, "ok|x|");
  feed_close(&f);
}

/* However the bytes are cut, and the machine is fed one at a time anyway, the
 * result must be the same as for the whole; so compare against a second one
 * that was copied in the middle of everything. */
static void t_telnet_random(void)
{
  int round;
  for (round = 0; round < 300; round++) {
    feed f;
    char noise[600];
    size_t i, n = test_below(sizeof noise);
    feed_open(&f);
    for (i = 0; i < n; i++) {
      static const unsigned char likely[] = { 255, 250, 240, 251, 253, 24, 31, 0, 1, '\r', '\n', 8, 247, 248, 'M', '9' };
      noise[i] = (char)(unsigned char)(test_below(3) ? likely[test_below(sizeof likely)] : test_below(256));
    }
    feed_bytes(&f, noise, n);
    for (i = 0; i < f.lines.len; i++) CHECK(f.lines.data[i] >= 0x20 && f.lines.data[i] < 0x7f);
    CHECK(f.t.caps.width >= 40 && f.t.caps.width <= 250 && f.t.caps.height >= 10 && f.t.caps.height <= 100);
    /* It always recovers. */
    buf_clear(&f.lines);
    FEED(&f, "\377\360\377\360\r\nstill here\r\n");
    CHECK(f.lines.len >= 11 && memcmp(f.lines.data + f.lines.len - 11, "still here|", 11) == 0);
    feed_close(&f);
  }
}

/* Lines -------------------------------------------------------------------- */

static void t_line_ends(void)
{
  feed f;
  feed_open(&f);
  FEED(&f, "a\rb\nc\r\nd\r\0e\r\n\r\n\n\r\r");
  CHECK_MEM(f.lines.data, f.lines.len, "a|b|c|d|e|||||");
  CHECK_U(f.dropped, 0);
  feed_close(&f);
}

static void t_line_bytes(void)
{
  int c;
  for (c = 0; c < 256; c++) {
    feed f;
    char b = (char)(unsigned char)c;
    feed_open(&f);
    FEED(&f, "ab");
    feed_bytes(&f, &b, 1);
    if (c == 255) { feed_close(&f); continue; }        /* starts a command */
    FEED(&f, "z\r\n");
    if (c >= 0x20 && c <= 0x7e) CHECK(f.lines.len == 5 && f.lines.data[2] == b);
    else if (c == 9) CHECK_MEM(f.lines.data, f.lines.len, "ab z|");
    else if (c == '\r' || c == '\n') CHECK_MEM(f.lines.data, f.lines.len, "ab|z|");
    else if (c == 8 || c == 127) CHECK_MEM(f.lines.data, f.lines.len, "az|");
    else { CHECK_MEM(f.lines.data, f.lines.len, "abz|"); CHECK_U(f.dropped, 1); }
    feed_close(&f);
  }
}

static void t_line_long(void)
{
  int extra;
  for (extra = -1; extra <= 1; extra++) {
    feed f;
    int i;
    feed_open(&f);
    for (i = 0; i < 512 + extra; i++) FEED(&f, "x");
    FEED(&f, "\r\nnext\r\n");
    if (extra <= 0) CHECK_U(f.lines.len, 512 + extra + 1 + 5);
    else CHECK_MEM(f.lines.data, f.lines.len, "!next|");
    feed_close(&f);
  }
  {
    feed f;
    int i;
    feed_open(&f);
    for (i = 0; i < 3000000; i++) FEED(&f, "y");
    /* Erasing must not turn it back into a short, different command. */
    for (i = 0; i < 600; i++) FEED(&f, "\b");
    FEED(&f, "quit\r\n");
    CHECK_MEM(f.lines.data, f.lines.len, "!");
    FEED(&f, "\b\b\b\bok\r\n\377\367\377\370\377\377q\377\370z\n");
    CHECK_MEM(f.lines.data, f.lines.len, "!ok|z|");
    feed_close(&f);
  }
}

/* PROXY -------------------------------------------------------------------- */

static int proxy(const char *z, net_addr *a) { return proxy_parse(z, strlen(z), a); }

static void t_proxy(void)
{
  static const char *const bad[] = {
    "HELLO\r\n", "P\r\n", "PROXY UNKNOWN\r\n", "PROXY TCP4\r\n", "PROXY TCP4 1.2.3.4\r\n",
    "PROXY TCP4 1.2.3.4 5.6.7.8 1 2\n", "PROXY TCP4 1.2.3.4 5.6.7.8 1 2 3\r\n", "PROXY TCP4 1.2.3.4 5.6.7.8 1\r\n",
    "PROXY TCP4 1.2.3.4 5.6.7.8 1 65536\r\n", "PROXY TCP4 1.2.3.4 5.6.7.8 01 2\r\n", "PROXY TCP4 1.2.3.4 5.6.7.8 -1 2\r\n",
    "PROXY TCP4 1.2.3.256 5.6.7.8 1 2\r\n", "PROXY TCP4 1.2.3 5.6.7.8 1 2\r\n", "PROXY TCP5 1.2.3.4 5.6.7.8 1 2\r\n",
    "PROXY TCP4  1.2.3.4 5.6.7.8 1 2\r\n", "PROXY TCP4 ::1 ::1 1 2\r\n", "PROXY TCP6 zz ::1 1 2\r\n",
    "proxy tcp4 1.2.3.4 5.6.7.8 1 2\r\n", "\r\n", "PROXY TCP4 1.2.3.4 5.6.7.8 1 \r\n", "\r\n\r\n\0\r\nQUIT\n"
  };
  static const char good[] = "PROXY TCP4 1.2.3.4 5.6.7.8 11 65535\r\nhello";
  char text[NET_ADDR_TEXT], big[200];
  net_addr a;
  size_t i;
  memset(&a, 0, sizeof a);
  CHECK_U(proxy(good, &a), sizeof good - 1 - 5);
  net_addr_format(&a, text);
  CHECK(strcmp(text, "1.2.3.4") == 0);
  CHECK(proxy("PROXY TCP6 2001:db8::7 ::1 1 2\r\n", &a) > 0);
  net_addr_format(&a, text);
  CHECK(strcmp(text, "2001:db8::7") == 0);
  for (i = 0; i < sizeof good - 1 - 5; i++) CHECK_U(proxy_parse(good, i, &a), 0);
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    if (proxy(bad[i], &a) >= 0) fprintf(stderr, "  accepted: %s\n", bad[i]);
    CHECK(proxy(bad[i], &a) < 0);
  }
  memset(big, 'x', sizeof big);
  memcpy(big, "PROXY TCP4 ", 11);
  CHECK(proxy_parse(big, 106, &a) == 0 && proxy_parse(big, 107, &a) < 0 && proxy_parse(big, 200, &a) < 0);
}

/* Limits ------------------------------------------------------------------- */

static net_addr addr(const char *z)
{
  net_addr a;
  memset(&a, 0, sizeof a);
  CHECK(net_addr_parse(z, strlen(z), &a));
  return a;
}

static void t_bucket(void)
{
  bucket b;
  int i, got = 0;
  memset(&b, 0, sizeof b);
  for (i = 0; i < 20; i++) got += bucket_take(&b, 4, 10, 1, 1000);
  CHECK_U(got, 10);
  CHECK(!bucket_take(&b, 4, 10, 1, 1249) && bucket_take(&b, 4, 10, 1, 1250));
  for (i = 0, got = 0; i < 100; i++) got += bucket_take(&b, 4, 10, 1, 1000000000);
  CHECK_U(got, 10);
  /* A clock that goes back gives nothing. */
  CHECK(!bucket_take(&b, 4, 10, 1, 5));
}

/* The same limits, written down as simply as possible, beside the real ones.
 * Time likes to stop just before, at and after each moment that matters. */
static void t_limits_model(void)
{
  static const unsigned steps[] = { 0, 0, 0, 1, 2, 59998, 59999, 60000, 60001, 120000, 119999, 1800000, 3599999, 3600000, 3600001, 7199999, 7200000, 7200001 };
  static const unsigned waits[] = { 0, 0, 0, 0, 0, 1, 2, 4, 8, 16, 32, 60 };                   /* minutes after so many failures */
  struct { net_addr a; unsigned here, connects, failures, signups; uint64_t minute, failed, signed_up; } m[5];
  limits l;
  uint64_t now = 100000000u;
  unsigned i, step;
  limits_init(&l);
  memset(m, 0, sizeof m);
  m[0].a = addr("10.0.0.1"); m[1].a = addr("10.0.0.2"); m[2].a = addr("2001:db8::1"); m[3].a = addr("2001:db8:0:1::1"); m[4].a = addr("127.0.0.1");
  for (step = 0; step < 4000; step++) {
    const unsigned per_min = 1 + (unsigned)test_below(4), at_once = 1 + (unsigned)test_below(3);
    unsigned live = 0;
    i = (unsigned)test_below(ARRAY_LEN(m));
    if (m[i].connects && now - m[i].minute >= 60000) m[i].connects = 0;
    if (m[i].failures && now - m[i].failed >= 7200000) m[i].failures = 0;
    if (m[i].signups && now - m[i].signed_up >= 3600000) m[i].signups = 0;
    switch (test_below(7)) {
    case 0: case 1: {
      const int may = m[i].connects < per_min && m[i].here < at_once;
      CHECK((limits_connect(&l, &m[i].a, per_min, at_once, now) == ERR_OK) == may);
      if (m[i].connects == 0) m[i].minute = now;
      if (may) { m[i].connects++; m[i].here++; }
      break;
    }
    case 2: limits_closed(&l, &m[i].a); if (m[i].here) m[i].here--; break;
    case 3: case 4: limits_failed(&l, &m[i].a, now); m[i].failures++; m[i].failed = now; break;
    case 5: limits_signed_up(&l, &m[i].a, now); if (m[i].signups++ == 0) m[i].signed_up = now; break;
    default: limits_tidy(&l, now); break;
    }
    if (test_below(3) == 0) now += steps[test_below(ARRAY_LEN(steps))];
    for (i = 0; i < ARRAY_LEN(m); i++) {
      const unsigned f = m[i].failures && now - m[i].failed < 7200000 ? m[i].failures : 0;
      const unsigned s = m[i].signups && now - m[i].signed_up < 3600000 ? m[i].signups : 0;
      const uint64_t whole = 60000u * (uint64_t)waits[f < ARRAY_LEN(waits) ? f : ARRAY_LEN(waits) - 1], gone = now - m[i].failed;
      CHECK_U(limits_failures(&l, &m[i].a, now), f);
      CHECK_U(limits_signups(&l, &m[i].a, now), s);
      CHECK_U(limits_wait(&l, &m[i].a, now), f && whole > gone ? whole - gone : 0);
      /* An address that was refused is remembered for a minute, too. */
      live += f || s || m[i].here || now - m[i].minute < 60000;
    }
    CHECK(l.entries >= live);
    if (test_below(20) == 0) { limits_tidy(&l, now); test_note("addresses in use, kept", live, UL(l.entries)); CHECK_U(l.entries, live); }
  }
  for (i = 0; i < ARRAY_LEN(m); i++) while (m[i].here) { limits_closed(&l, &m[i].a); m[i].here--; }
  limits_tidy(&l, now + 7200000);
  CHECK_U(l.entries, 0);
  limits_free(&l);
}

static void t_limits(void)
{
  limits l;
  net_addr a = addr("10.0.0.1"), b = addr("2001:db8::1"), c = addr("2001:db8::2:3");
  int i;
  limits_init(&l);
  for (i = 0; i < 5; i++) TRY(limits_connect(&l, &a, 10, 5, 100000), done);
  CHECK(limits_connect(&l, &a, 10, 5, 100000) == ERR_DENIED);
  limits_closed(&l, &a);
  for (i = 0; i < 5; i++) { CHECK_OK(limits_connect(&l, &a, 10, 5, 100001)); limits_closed(&l, &a); }
  CHECK(limits_connect(&l, &a, 10, 5, 100001) == ERR_DENIED);          /* ten this minute */
  CHECK_OK(limits_connect(&l, &a, 10, 5, 160000));
  /* A /64 network counts as one address. */
  TRY(limits_connect(&l, &b, 10, 1, 1), done);
  CHECK(limits_connect(&l, &c, 10, 1, 1) == ERR_DENIED);
  limits_closed(&l, &c);
  limits_closed(&l, &c);
  limits_closed(&l, &c);
  CHECK_OK(limits_connect(&l, &b, 10, 1, 1));
  limits_failed(&l, &a, 160000);
  limits_failed(&l, &a, 160000);
  CHECK_U(limits_failures(&l, &a, 160001), 2);
  CHECK_U(limits_failures(&l, &a, 160000 + 7199999), 2);
  CHECK_U(limits_failures(&l, &a, 160000 + 7200000), 0);
  limits_closed(&l, &b);
  limits_tidy(&l, 160000 + 7200000);
  CHECK_U(l.entries, 1);                               /* a is still connected */
done:
  limits_free(&l);
}

static void t_limits_many(void)
{
  limits l;
  uint32_t i;
  limits_init(&l);
  for (i = 0; i < 70000; i++) {
    net_addr a;
    memset(&a, 0, sizeof a);
    a.family = 4;
    memcpy(a.bytes, &i, 4);
    if (i == 7) { int k; for (k = 0; k < 5; k++) limits_failed(&l, &a, 0); }
    /* The table makes room for new addresses, and nobody is turned away. */
    CHECK_OK(limits_connect(&l, &a, 10, 5, 0));
    limits_closed(&l, &a);
    CHECK(l.entries <= LIMITS_ENTRIES_MAX);
    if (i == 69999) { a.bytes[0] = 7; a.bytes[1] = a.bytes[2] = a.bytes[3] = 0; CHECK_U(limits_failures(&l, &a, 0), 5); }
  }
  limits_tidy(&l, 70000);
  CHECK_U(l.entries, 1);                               /* the one with the failures */
  limits_free(&l);
}

/* Five are free, then 1, 2, 4 ... 60 minutes. */
static void t_failures(void)
{
  static const unsigned minutes[] = { 0, 0, 0, 0, 0, 1, 2, 4, 8, 16, 32, 60, 60, 60 };
  limits l;
  net_addr a = addr("10.0.0.1"), b = addr("10.0.0.2");
  uint64_t now = 1000000;
  unsigned i;
  for (i = 0; i < ARRAY_LEN(minutes); i++) CHECK_U(failure_wait(i, now, now), minutes[i] * 60000u);
  CHECK_U(failure_wait(4000000000u, now, now), 3600000);
  CHECK_U(failure_wait(5, now, now + 59999), 1);
  CHECK_U(failure_wait(5, now, now + 60000), 0);
  limits_init(&l);
  for (i = 0; i < 40; i++) {                           /* somebody who tries again as soon as they may */
    now += limits_wait(&l, &a, now);
    limits_failed(&l, &a, now);
  }
  CHECK(now > (uint64_t)28 * 3600000u);                /* it never becomes cheap again */
  CHECK(limits_wait(&l, &b, now) == 0 && l.entries == 1);
  CHECK_U(limits_wait(&l, &a, now + 7200000), 0);
  for (i = 0; i < 5; i++) limits_signed_up(&l, &b, now + i * 60000u);
  CHECK_U(limits_signups(&l, &b, now + 3599999), 5);
  CHECK_U(limits_signups(&l, &b, now + 3600000), 0);
  CHECK_U(limits_signups(&l, &a, now), 0);
  limits_free(&l);
}

static void t_bans(void)
{
  limits l;
  ban b;
  net_addr in = addr("10.1.2.3"), out = addr("11.1.2.3");
  limits_init(&l);
  memset(&b, 0, sizeof b);
  CHECK(net_range_parse("10.0.0.0/8", 10, &b.base, &b.bits));
  ban_text(&b);
  b.until = 1000;
  TRY(ban_set(&l, &b), done);
  CHECK(ban_find(&l, &in, 999) && !ban_find(&l, &out, 999) && !ban_find(&l, &in, 1000));
  b.until = -1;
  CHECK_OK(ban_set(&l, &b));
  CHECK(l.ban_count == 1 && ban_find(&l, &in, 5000));
  CHECK(ban_clear(&l, "10.0.0.0/9", 10) == ERR_NOT_FOUND);
  CHECK_OK(ban_clear(&l, "10.0.0.0/8", 10));
  CHECK(!ban_find(&l, &in, 0));
done:
  limits_free(&l);
}

/* The echo server ---------------------------------------------------------- */

typedef struct echo {
  network n;
  config cfg;
  wake_pipe wake;
  unsigned lines, opened, closed;
  int slow_ms;
} echo;

static void echo_open(void *ctx, session *s)
{
  echo *e = ctx;
  e->opened++;
  session_set_state(s, SESS_LOGIN, time_mono_ms());
  session_tell_z(s, "Welcome.");
}

static void echo_line(void *ctx, session *s, const char *p, size_t n)
{
  echo *e = ctx;
  buffer b;
  e->lines++;
  if (n == 4 && memcmp(p, "quit", 4) == 0) { session_close(s, "Goodbye.", time_mono_ms()); return; }
  if (e->slow_ms && n == 4 && memcmp(p, "slow", 4) == 0) time_test_advance_ms((uint64_t)e->slow_ms);
  if (n == 5 && memcmp(p, "flood", 5) == 0) {
    int i;
    for (i = 0; i < 100; i++) session_tell_z(s, "{red}All work and no play makes Jack a dull boy.{/}");
    return;
  }
  buf_init(&b, MEM_GENERAL, 0);
  text_escape(&b, p, n);
  session_tell(s, b.data, b.len);
  buf_free(&b);
}

static void echo_prompt(void *ctx, session *s) { (void)ctx; session_prompt(s, "> ", 2); }
static void echo_closed(void *ctx, session *s) { (void)s; ((echo *)ctx)->closed++; }

static err echo_start(echo *e)
{
  err r;
  memset(e, 0, sizeof *e);
  config_defaults(&e->cfg);
  e->cfg.v[CFG_NET_PORT] = e->cfg.v[CFG_NET_PROXY_PORT] = 0;
  e->cfg.v[CFG_RATE_CONN_PER_IP_MIN] = 100000;
  e->cfg.v[CFG_RATE_SESSIONS_PER_IP] = 4000;
  r = wake_open(&e->wake);
  if (r != ERR_OK) return r;
  r = process_init();                     /* SIGPIPE is ignored, as in the server */
  if (r == ERR_OK) r = net_open(&e->n, &e->cfg, &e->wake);
  if (r != ERR_OK) { wake_close(&e->wake); log_close(); return r; }
  e->n.ctx = e;
  e->n.on_open = echo_open;
  e->n.on_line = echo_line;
  e->n.on_prompt = echo_prompt;
  e->n.on_close = echo_closed;
  return ERR_OK;
}

static void echo_stop(echo *e)
{
  net_close_all(&e->n);
  net_free(&e->n);
  wake_close(&e->wake);
  log_close();
}

static void echo_round(echo *e, int wait_ms)
{
  uint64_t now;
  (void)net_wait(&e->n, wait_ms);
  (void)net_run_lines(&e->n, 50000);
  now = time_mono_ms();
  net_tick(&e->n, now);
  net_flush(&e->n, now);
}

/* Pumps until the client has seen the text, or gives up. */
static int wait_for(echo *e, client *c, const char *z)
{
  int i;
  for (i = 0; i < 400; i++) {
    echo_round(e, 5);
    client_read(c);
    if (client_saw(c, z)) return 1;
    if (c->eof) return 0;
  }
  return 0;
}

static int wait_eof(echo *e, client *c)
{
  int i;
  for (i = 0; i < 400 && !c->eof; i++) { echo_round(e, 5); client_read(c); }
  return c->eof;
}

static void t_echo(void)
{
  echo e;
  client c;
  TRY(echo_start(&e), out);
  TRY(client_open(&c, e.n.port), done);
  SETTLE(&c);
  if (!wait_for(&e, &c, "Welcome.\r\n> ")) { CHECK(test_sweeping()); goto done; }
  SEND(&c, "hello {red}there\r\n");
  if (!wait_for(&e, &c, "hello {red}there\r\n> ")) { CHECK(test_sweeping()); goto done; }
  /* A tell while the player looks at a prompt starts on its own line. */
  session_tell_z(e.n.sessions[0], "The door opens.");
  if (!wait_for(&e, &c, "> \r\nThe door opens.\r\n> ")) CHECK(test_sweeping());
  SEND(&c, "quit\r\nnever seen\r\n");
  if (!wait_eof(&e, &c)) CHECK(test_sweeping());
  CHECK(!client_saw(&c, "never seen"));
done:
  client_close(&c);
  echo_stop(&e);
out:
  return;
}

static void t_negotiation_ends(void)
{
  echo e;
  client c;
  int i;
  CHECK_OK(echo_start(&e));
  CHECK_OK(client_open(&c, e.n.port));
  SEND(&c, "too early\r\n");
  for (i = 0; i < 20; i++) echo_round(&e, 2);
  CHECK_U(e.opened, 0);
  time_test_advance_ms(2000);
  CHECK(wait_for(&e, &c, "Welcome."));
  CHECK_U(e.lines, 0);
  client_close(&c);
  echo_stop(&e);
}

static void t_proxy_port(void)
{
  static const char *const bad[] = { "hello\r\n", "\r\n", "PROXY TCP4 1.2.3.4\r\n" };
  echo e;
  client c;
  size_t i;
  CHECK_OK(echo_start(&e));
  CHECK_OK(client_open(&c, e.n.proxy_port));
  SEND(&c, "PROXY TCP4 203.0.113.9 ");
  for (i = 0; i < 5; i++) echo_round(&e, 2);
  SEND(&c, "127.0.0.1 5 6\r\n\377\374\037\377\374\030hi\r\n");
  CHECK(wait_for(&e, &c, "Welcome."));
  CHECK(strcmp(e.n.sessions[0]->addr_text, "203.0.113.9") == 0 && e.n.sessions[0]->secure);
  SEND(&c, "yes\r\n");
  CHECK(wait_for(&e, &c, "yes\r\n"));
  client_close(&c);
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    CHECK_OK(client_open(&c, e.n.proxy_port));
    client_send(&c, bad[i], strlen(bad[i]));
    CHECK(wait_eof(&e, &c));
    CHECK_U(c.in.len, 0);
    client_close(&c);
  }
  /* Silent ones are cut off. */
  CHECK_OK(client_open(&c, e.n.proxy_port));
  SEND(&c, "PROXY");
  for (i = 0; i < 5; i++) echo_round(&e, 2);
  time_test_advance_ms(5001);
  CHECK(wait_eof(&e, &c));
  client_close(&c);
  /* On the plain port it is only a strange line. */
  CHECK_OK(client_open(&c, e.n.port));
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  SEND(&c, "PROXY TCP4 9.9.9.9 1.1.1.1 1 1\r\n");
  CHECK(wait_for(&e, &c, "PROXY TCP4 9.9.9.9"));
  CHECK(strcmp(e.n.sessions[0]->addr_text, "127.0.0.1") == 0);
  client_close(&c);
  echo_stop(&e);
}

static void t_refusals(void)
{
  echo e;
  client c[4];
  ban b;
  int i;
  CHECK_OK(echo_start(&e));
  e.cfg.v[CFG_RATE_SESSIONS_PER_IP] = 3;
  for (i = 0; i < 4; i++) CHECK_OK(client_open(&c[i], e.n.port));
  for (i = 0; i < 3; i++) { SETTLE(&c[i]); CHECK(wait_for(&e, &c[i], "Welcome.")); }
  CHECK(wait_eof(&e, &c[3]) && client_saw(&c[3], "Too many connections"));
  client_close(&c[3]);
  client_close(&c[0]);
  echo_round(&e, 5);
  memset(&b, 0, sizeof b);
  CHECK(net_range_parse("127.0.0.0/8", 11, &b.base, &b.bits));
  b.until = -1;
  ban_text(&b);
  CHECK_OK(ban_set(&e.n.lim, &b));
  CHECK_OK(client_open(&c[0], e.n.port));
  CHECK(wait_eof(&e, &c[0]) && client_saw(&c[0], "may not connect"));
  for (i = 0; i < 3; i++) client_close(&c[i]);
  echo_stop(&e);
}

static void t_command_rate(void)
{
  echo e;
  client c;
  int i;
  CHECK_OK(echo_start(&e));
  CHECK_OK(client_open(&c, e.n.port));
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  /* A thousand commands in one packet: ten run, ten wait, the rest go. */
  {
    char many[2000];
    for (i = 0; i < 1000; i++) memcpy(many + i * 2, "x\n", 2);
    client_send(&c, many, sizeof many);
  }
  for (i = 0; i < 10; i++) echo_round(&e, 2);
  CHECK(e.lines >= 10 && e.lines <= 12);
  time_test_advance_ms(1000);
  echo_round(&e, 2);
  CHECK(e.lines >= 14 && e.lines <= 17);
  time_test_advance_ms(60000);
  for (i = 0; i < 40; i++) { time_test_advance_ms(1000); echo_round(&e, 1); }
  CHECK_U(e.lines, 20);
  client_close(&c);
  echo_stop(&e);
}

static void t_byte_rate(void)
{
  echo e;
  client c;
  char block[4096];
  long sent = 0;
  int i;
  CHECK_OK(echo_start(&e));
  CHECK_OK(client_open(&c, e.n.port));
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  memset(block, 'z', sizeof block);
  for (i = 0; i < 20000; i++) {
    long w = net_write(c.fd, block, sizeof block);
    if (w > 0) sent += w;
    else if (w == NET_WOULD_BLOCK && i > 2000) break;
    if (i % 100 == 0) echo_round(&e, 0);
  }
  /* TCP slowed the sender; nothing here grew. */
  CHECK(sent < 60000000);
  CHECK(mem_used(MEM_SESSION) < 200000);
  client_close(&c);
  echo_stop(&e);
}

static void t_never_reads(void)
{
  echo e;
  client c;
  int i;
  CHECK_OK(echo_start(&e));
  CHECK_OK(client_open(&c, e.n.port));
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  for (i = 0; i < 20000 && e.n.count; i++) {
    SEND(&c, "flood\r\nflood\r\n");
    time_test_advance_ms(500);
    echo_round(&e, 0);
    if (e.n.count) CHECK(e.n.sessions[0]->out.len <= 65536);
  }
  CHECK_U(e.n.count, 0);
  client_close(&c);
  echo_stop(&e);
}

static void t_bad_characters(void)
{
  echo e;
  client c;
  char noise[60];
  int i;
  CHECK_OK(echo_start(&e));
  CHECK_OK(client_open(&c, e.n.port));
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  memset(noise, 27, sizeof noise);
  client_send(&c, noise, sizeof noise);
  CHECK(wait_for(&e, &c, "cannot be used here"));
  CHECK(!c.eof);
  client_send(&c, noise, sizeof noise);
  CHECK(wait_eof(&e, &c));
  client_close(&c);
  /* Fifty a minute is allowed, for ever. */
  CHECK_OK(client_open(&c, e.n.port));
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  for (i = 0; i < 20; i++) {
    int k;
    client_send(&c, noise, 50);
    for (k = 0; k < 5; k++) echo_round(&e, 1);
    time_test_advance_ms(60000);
  }
  client_read(&c);
  CHECK(!client_saw(&c, "cannot be used") && !c.eof);
  client_close(&c);
  echo_stop(&e);
}

static void t_holds(void)
{
  echo e;
  client c, d;
  int i;
  unsigned before;
  CHECK_OK(echo_start(&e));
  e.slow_ms = 260;
  CHECK_OK(client_open(&c, e.n.port));
  CHECK_OK(client_open(&d, e.n.port));
  SETTLE(&c);
  SETTLE(&d);
  CHECK(wait_for(&e, &c, "Welcome.") && wait_for(&e, &d, "Welcome."));
  SEND(&c, "slow\r\nnot yet\r\n");
  CHECK(wait_for(&e, &c, "Please wait 10 seconds."));
  before = e.lines;
  time_test_advance_ms(9000);
  for (i = 0; i < 5; i++) echo_round(&e, 1);
  CHECK_U(e.lines, before);
  SEND(&d, "others go on\r\n");
  CHECK(wait_for(&e, &d, "others go on"));
  time_test_advance_ms(1100);
  CHECK(wait_for(&e, &c, "You may go on.") && wait_for(&e, &c, "not yet"));
  SEND(&c, "slow\r\n");
  CHECK(wait_for(&e, &c, "Please wait 20 seconds."));
  time_test_advance_ms(20001);
  SEND(&c, "slow\r\n");
  CHECK(wait_for(&e, &c, "Please wait 40 seconds."));
  time_test_advance_ms(40001);
  SEND(&c, "slow\r\n");
  CHECK(wait_eof(&e, &c));
  client_close(&c);
  client_close(&d);
  echo_stop(&e);
}

static void t_hidden_typing(void)
{
  echo e;
  client c;
  session *s;
  int i;
  CHECK_OK(echo_start(&e));
  CHECK_OK(client_open(&c, e.n.port));
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  s = e.n.sessions[0];
  session_hide_typing(s, 1);
  session_hide_typing(s, 1);
  SEND(&c, "\377\375\001");              /* DO ECHO, which it agrees with */
  CHECK(wait_for(&e, &c, "\377\373\001"));
  session_hide_typing(s, 0);
  CHECK(wait_for(&e, &c, "\377\374\001"));
  for (i = 0; i < 20; i++) { SEND(&c, "\377\375\001\377\376\001"); echo_round(&e, 1); }
  client_read(&c);
  CHECK(c.in.len < 100);
  client_close(&c);
  echo_stop(&e);
}

/* Section 19, step 3: 500 hostile clients, and one honest one that must be
 * served all the while. */
enum { CROWD = 500 };

static void hostile_act(client *c, int kind, unsigned step)
{
  char b[700];
  size_t i, n = 0;
  switch (kind % 12) {
    case 0: n = 1; b[0] = 'a'; break;                                   /* a byte at a time */
    case 1: n = sizeof b; memset(b, 'q', n); break;                     /* no line end */
    case 2: for (i = 0; i < 340; i++) { b[n++] = 'x'; b[n++] = '\n'; } break;
    case 3: for (i = 0; i < 200; i++) { b[n++] = '\377'; b[n++] = (char)(unsigned char)(251 + i % 4); b[n++] = (char)(unsigned char)test_below(256); } break;
    case 4: memcpy(b, "\377\372\030\000", 4); memset(b + 4, 'T', 600); n = 604; break;
    case 5: memcpy(b, "flood\r\n", 7); n = 7; break;                    /* and never reads */
    case 6: n = test_below(sizeof b); for (i = 0; i < n; i++) b[i] = (char)(unsigned char)test_below(256); break;
    case 7: b[0] = (step & 1) ? '\372' : '\377'; n = 1; break;          /* half a command */
    case 8: return;                                                     /* silent */
    case 9: memcpy(b, "{{{red}{on_blue}\x1b[2J{/}{/}{reset\r\n", 34); n = 34; break;
    case 10: if (step % 7 == 6) { net_shutdown_write(c->fd); return; } memcpy(b, "hello\r\n", 7); n = 7; break;
    default: memcpy(b, "\377\372\037\377\377\377\377\377\377\377\377\377\360quit\n", 18); n = 18; break;
  }
  client_send(c, b, n);
}

static void t_hostile_crowd(void)
{
  static client crowd[CROWD];
  echo e;
  client good;
  unsigned step, answered = 0, reopened = 0;
  int i;
  uint64_t used;
  CHECK_OK(echo_start(&e));
  e.cfg.v[CFG_BUDGET_CPU_MS] = 600000;     /* the clock jumps in this test */
  used = mem_used(MEM_SESSION);
  CHECK_OK(client_open(&good, e.n.port));
  SETTLE(&good);
  CHECK(wait_for(&e, &good, "Welcome."));
  for (i = 0; i < CROWD - 1; i++) {
    CHECK_OK(client_open(&crowd[i], i % 9 == 8 ? e.n.proxy_port : e.n.port));
    if (i % 3) SETTLE(&crowd[i]);
    if (i % 60 == 59) echo_round(&e, 0);
  }
  for (step = 0; step < 60; step++) {
    char word[32];
    int len;
    for (i = 0; i < CROWD - 1; i++) {
      client *c = &crowd[i];
      if (c->fd < 0) continue;
      hostile_act(c, i, step);
      if (i % 12 != 5) client_read(c);
      buf_clear(&c->in);
      if (c->eof || test_below(200) == 0) {     /* gone; another takes its place */
        client_close(c);
        if (client_open(c, e.n.port) == ERR_OK) reopened++;
        if (test_below(2)) SETTLE(c);
      }
    }
    len = sprintf(word, "honest %u\r\n", step);
    client_send(&good, word, (size_t)len);
    word[len - 2] = 0;
    if (wait_for(&e, &good, word)) answered++;
    time_test_advance_ms(500);
    CHECK(e.n.count <= e.n.max);
    CHECK(mem_used(MEM_SESSION) - used < (uint64_t)CROWD * 100000u);
  }
  CHECK_U(answered, 60);
  CHECK(reopened > 0 && e.lines > 1000);
  for (i = 0; i < CROWD - 1; i++) client_close(&crowd[i]);
  client_close(&good);
  for (i = 0; i < 50 && e.n.count; i++) { time_test_advance_ms(1000); echo_round(&e, 1); }
  CHECK_U(e.n.count, 0);
  CHECK_U(e.opened <= e.closed ? 1 : 0, 1);
  echo_stop(&e);
}

/* A second server finds the port taken. It gives everything back, and the first
 * one goes on. */
static void t_port_taken(void)
{
  const size_t row = test_row();
  echo a, b;
  client c;
  err r;
  uint64_t used;
  CHECK_OK(echo_start(&a));
  used = mem_used(MEM_SESSION);
  memset(&b, 0, sizeof b);
  config_defaults(&b.cfg);
  CHECK_OK(wake_open(&b.wake));
  b.cfg.v[CFG_NET_PORT] = (int64_t)(row == 0 || row == 2 ? a.n.port : row == 3 ? a.n.proxy_port : 0);
  b.cfg.v[CFG_NET_PROXY_PORT] = (int64_t)(row == 1 || row == 2 ? a.n.proxy_port : row == 4 ? a.n.port : 0);
  r = net_open(&b.n, &b.cfg, &b.wake);
  if (row < 3) CHECK(r == ERR_BUSY);
  /* A port on one address and the same port on all of them: macOS allows it. */
  if (r == ERR_OK) { net_close_all(&b.n); net_free(&b.n); }
  wake_close(&b.wake);
  CHECK_U(mem_used(MEM_SESSION), used);
  CHECK_OK(client_open(&c, a.n.port));
  SETTLE(&c);
  CHECK(wait_for(&a, &c, "Welcome."));
  SEND(&c, "still here\r\n");
  CHECK(wait_for(&a, &c, "still here\r\n> "));
  client_close(&c);
  echo_stop(&a);
}

/* The server asks for as many open files as its sessions need. */
static void t_file_limit(void)
{
  static const unsigned long soft[] = { 64, 100, 256, 500, 563, 564, 565, 700 };
  const unsigned long cur = soft[test_row() / 2];
  const int fixed = test_row() % 2;
  struct rlimit r, now;
  echo e;
  CHECK(getrlimit(RLIMIT_NOFILE, &r) == 0);
  r.rlim_cur = cur;
  if (fixed) r.rlim_max = cur;
  CHECK(setrlimit(RLIMIT_NOFILE, &r) == 0);
  CHECK_OK(echo_start(&e));
  CHECK(getrlimit(RLIMIT_NOFILE, &now) == 0);
  CHECK_U(now.rlim_cur, fixed || cur > 564 ? cur : 564);
  echo_stop(&e);
}

/* An address of version 6, where there is one. */
static void t_version_6(void)
{
  echo e;
  client c;
  struct sockaddr_in6 a;
  char text[NET_ADDR_TEXT];
  CHECK_OK(echo_start(&e));
  memset(&c, 0, sizeof c);
  buf_init(&c.in, MEM_GENERAL, 0);
  memset(&a, 0, sizeof a);
  a.sin6_family = AF_INET6;
  a.sin6_port = htons((uint16_t)e.n.port);
  a.sin6_addr = in6addr_loopback;
  c.fd = socket(AF_INET6, SOCK_STREAM, 0);
  if (c.fd < 0 || connect(c.fd, (struct sockaddr *)&a, (socklen_t)sizeof a) != 0) {
    if (c.fd >= 0) (void)close(c.fd);
    buf_free(&c.in);
    echo_stop(&e);                                         /* this machine has none */
    return;
  }
  CHECK(fcntl(c.fd, F_SETFL, O_NONBLOCK) == 0);
  SEND(&c, "\377\374\037\377\374\030");
  CHECK(wait_for(&e, &c, "Welcome."));
  net_addr_format(&e.n.sessions[0]->addr, text);
  CHECK(strcmp(text, "::1") == 0 && net_addr_is_loopback(&e.n.sessions[0]->addr) && e.n.sessions[0]->secure);
  client_close(&c);
  CHECK_OK(client_open(&c, e.n.port));                     /* and version 4 on the same port */
  SETTLE(&c);
  CHECK(wait_for(&e, &c, "Welcome."));
  net_addr_format(&e.n.sessions[e.n.count - 1]->addr, text);
  CHECK(strcmp(text, "127.0.0.1") == 0);
  client_close(&c);
  echo_stop(&e);
}

const test_case suite_net[] = {
  { "port_taken", t_port_taken, T_ROWS(5) },
  { "file_limit", t_file_limit, T_ROWS(16) },
  { "version_6", t_version_6, T_PLAIN },
  { "telnet_options", t_telnet_options, 0 },
  { "telnet_no_loops", t_telnet_no_loops, 0 },
  { "telnet_bad_sub", t_telnet_bad_sub, 0 },
  { "telnet_random", t_telnet_random, 0 },
  { "line_ends", t_line_ends, 0 },
  { "line_bytes", t_line_bytes, 0 },
  { "line_long", t_line_long, 0 },
  { "proxy_line", t_proxy, 0 },
  { "bucket", t_bucket, 0 },
  { "limits", t_limits, T_SWEEP },
  { "limits_model", t_limits_model, T_ROWS(20) },
  { "failures", t_failures, T_PLAIN },
  { "limits_many", t_limits_many, 0 },
  { "bans", t_bans, T_SWEEP },
  { "echo", t_echo, T_SWEEP },
  { "negotiation_ends", t_negotiation_ends, 0 },
  { "proxy_port", t_proxy_port, 0 },
  { "refusals", t_refusals, 0 },
  { "command_rate", t_command_rate, 0 },
  { "byte_rate", t_byte_rate, 0 },
  { "never_reads", t_never_reads, 0 },
  { "bad_characters", t_bad_characters, 0 },
  { "holds", t_holds, 0 },
  { "hidden_typing", t_hidden_typing, 0 },
  { "telnet_echo", t_telnet_echo, T_ROWS(ARRAY_LEN(echoes)) },
  { "hostile_crowd", t_hostile_crowd, 0 },
  { NULL, NULL, 0 }
};
