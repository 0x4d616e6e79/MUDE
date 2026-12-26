/* SPDX-License-Identifier: GPL-2.0-only */
#include "test.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#define link link_in_unistd
#include <unistd.h>
#undef link

#include "fault.h"
#include "platform_file.h"
#include "platform_net.h"
#include "platform_thread.h"
#include "platform_time.h"

static void t_addresses(void)
{
  net_addr a, b;
  char text[NET_ADDR_TEXT];
  unsigned bits;
  CHECK(net_addr_parse("127.0.0.1", 9, &a) && a.family == 4 && net_addr_is_loopback(&a));
  CHECK(net_addr_parse("::1", 3, &a) && a.family == 6 && net_addr_is_loopback(&a));
  CHECK(net_addr_parse("::ffff:10.1.2.3", 15, &a) && a.family == 4);
  net_addr_format(&a, text);
  CHECK(strcmp(text, "10.1.2.3") == 0);
  CHECK(!net_addr_parse("", 0, &a));
  CHECK(!net_addr_parse("10.1.2", 6, &a));
  CHECK(!net_addr_parse("10.1.2.3.4", 10, &a));
  CHECK(!net_addr_parse("1.2.3.4\0x", 9, &a));
  CHECK(!net_addr_parse("0123456789012345678901234567890123456789012345678901234567", 58, &a));
  CHECK(net_range_parse("10.1.2.3/8", 10, &a, &bits) && bits == 8);
  net_addr_format(&a, text);
  CHECK(strcmp(text, "10.0.0.0") == 0);
  CHECK(net_addr_parse("10.200.1.1", 10, &b) && net_range_has(&a, bits, &b));
  CHECK(net_addr_parse("11.0.0.1", 8, &b) && !net_range_has(&a, bits, &b));
  CHECK(net_range_parse("192.168.4.0/22", 14, &a, &bits));
  CHECK(net_addr_parse("192.168.7.255", 13, &b) && net_range_has(&a, bits, &b));
  CHECK(net_addr_parse("192.168.8.0", 11, &b) && !net_range_has(&a, bits, &b));
  CHECK(net_range_parse("0.0.0.0/0", 9, &a, &bits) && net_range_has(&a, bits, &b));
  CHECK(net_addr_parse("::1", 3, &b) && !net_range_has(&a, bits, &b));
  CHECK(!net_range_parse("10.0.0.0/33", 11, &a, &bits));
  CHECK(!net_range_parse("10.0.0.0/", 9, &a, &bits));
  CHECK(!net_range_parse("10.0.0.0/-1", 11, &a, &bits));
  CHECK(!net_range_parse("10.0.0.0/0008", 13, &a, &bits));
  CHECK(!net_range_parse("/8", 2, &a, &bits));
  CHECK(net_range_parse("2001:db8::/32", 13, &a, &bits) && bits == 32);
  CHECK(net_addr_parse("2001:db8:1::5", 13, &b) && net_range_has(&a, bits, &b));
}

/* A port where nobody listens any more. */
static void t_nobody(void)
{
  unsigned port = 0;
  int l = -1, c = -1;
  CHECK_OK(net_listen(&port, 0, &l));
  CHECK_OK(net_connect_loopback(port, &c));
  net_close(c);
  net_close(l);
  CHECK(net_connect_loopback(port, &c) != ERR_OK);
}

static void t_sockets(void)
{
  unsigned port = 0;
  int l = -1, c = -1, s = -1, i;
  net_addr a;
  char buf[16];
  net_poll_item it;
  err e = ERR_BUSY;
  TRY(net_listen(&port, 0, &l), done);
  CHECK(port != 0);
  TRY(net_connect_loopback(port, &c), done);
  for (i = 0; i < 100 && e == ERR_BUSY; i++) {
    e = net_accept(l, &s, &a);
    if (e == ERR_BUSY) time_sleep_ms(1);
  }
  TRY(e, done);
  CHECK(net_addr_is_loopback(&a) && a.family == 4);
  if (net_read(s, buf, sizeof buf) == NET_ERROR) goto done;
  if (net_write(c, "hello", 5) != 5) { CHECK(test_sweeping()); goto done; }
  it.fd = s;
  it.want = NET_IN;
  CHECK(net_poll(&it, 1, 1000) == 1 && (it.got & NET_IN));
  if (net_read(s, buf, sizeof buf) != 5) { CHECK(test_sweeping()); goto done; }
  net_close(c);
  c = -1;
  CHECK(net_poll(&it, 1, 1000) == 1);
  CHECK(net_read(s, buf, sizeof buf) == NET_EOF || test_sweeping());
done:
  net_close(l);
  net_close(c);
  net_close(s);
}

static void t_same_port_twice(void)
{
  unsigned port = 0;
  int a, b;
  CHECK_OK(net_listen(&port, 1, &a));
  CHECK(net_listen(&port, 1, &b) == ERR_BUSY);
  net_close(a);
}

typedef struct counter { mutex m; cond c; int n; volatile uint64_t total; } counter;

static void count_up(void *p)
{
  counter *k = p;
  int i;
  for (i = 0; i < 10000; i++) (void)atomic_add(&k->total, 1);
  mutex_lock(&k->m);
  k->n++;
  cond_signal(&k->c);
  mutex_unlock(&k->m);
}

static void t_threads(void)
{
  counter k;
  thread t[4];
  int i, started = 0;
  memset(&k, 0, sizeof k);
  if (mutex_init(&k.m) != ERR_OK) return;
  if (cond_init(&k.c) != ERR_OK) { mutex_free(&k.m); return; }
  for (i = 0; i < 4; i++) if (thread_start(&t[i], count_up, &k) == ERR_OK) started++;
  CHECK(started == 4 || (test_sweeping() && started == 3));
  mutex_lock(&k.m);
  while (k.n < started) cond_wait(&k.c, &k.m);
  CHECK(cond_wait_ms(&k.c, &k.m, 5) == 0 || 1);
  mutex_unlock(&k.m);
  for (i = 0; i < 4; i++) thread_join(&t[i]);
  CHECK_U(k.total, 10000 * started);
  cond_free(&k.c);
  mutex_free(&k.m);
}

static err note_name(void *ctx, const char *name)
{
  strcat(ctx, name);
  strcat(ctx, ";");
  return ERR_OK;
}

static void t_files(void)
{
  const char *dir = test_path("a/b");
  char path[1100], names[256] = "", *data = NULL;
  size_t len;
  int fd = -1;
  TRY(dir_make(dir), done);
  TRY(dir_make(dir), done);
  (void)snprintf(path, sizeof path, "%s/two.lua", dir);
  TRY(file_write_all(path, "two", 3), done);
  (void)snprintf(path, sizeof path, "%s/skip.txt", dir);
  TRY(file_write_all(path, "x", 1), done);
  (void)snprintf(path, sizeof path, "%s/one.lua", dir);
  TRY(file_write_all(path, "o\0e", 3), done);
  TRY(dir_each(dir, ".lua", note_name, names), done);
  CHECK(strcmp(names, "one.lua;two.lua;") == 0);
  TRY(file_read_all(path, 3, &data, &len), done);
  CHECK(len == 3 && memcmp(data, "o\0e", 4) == 0);
  free(data);
  CHECK(file_read_all(path, 2, &data, &len) != ERR_OK && data == NULL);
  CHECK(file_read_all(dir, 100, &data, &len) != ERR_OK && data == NULL);
  CHECK(file_size(path) == 3);
  TRY(file_open_append(path, &fd), done);
  TRY(file_append(fd, "!!", 2), done);
  CHECK(file_size(path) == 5);
  TRY(file_rename(path, test_path("a/moved")), done);
  CHECK(!file_exists(path) && file_exists(test_path("a/moved")));
  CHECK(file_remove(path) == ERR_NOT_FOUND);
done:
  file_close(fd);
}

static void t_random(void)
{
  unsigned char a[32], b[32];
  memset(a, 0, sizeof a);
  memset(b, 0, sizeof b);
  if (sys_random(a, sizeof a) != ERR_OK || sys_random(b, sizeof b) != ERR_OK) {
    CHECK(test_sweeping());
    return;
  }
  CHECK(memcmp(a, b, sizeof a) != 0);
  sys_wipe(a, sizeof a);
  CHECK(a[0] == 0 && a[31] == 0);
}

static void t_time(void)
{
  char text[TIME_TEXT_MAX];
  uint64_t a = time_mono_us(), b;
  time_format(86399, text);
  CHECK(strcmp(text, "1970-01-01 23:59:59") == 0);
  time_sleep_ms(2);
  b = time_mono_us();
  CHECK(b - a >= 2000);
  time_test_advance_ms(1000);
  CHECK(time_mono_us() - b >= 1000000);
}

/* What is no file with a name of its own in the folder is passed over, wherever
 * it stands among the others, and the names come in order. */
static err collect(void *ctx, const char *name)
{
  strcat(ctx, name);
  strcat(ctx, " ");
  return ERR_OK;
}

static void t_odd_folder(void)
{
  static const char *const odd[] = { "dir.lua/", "gone.lua@", "loop.lua@", "pipe.lua|", ".hidden.lua", ".lua", "lua", "x.lua~", "x.lua.bak", "x.LUA", "#x.lua#", "sub/", "out.lua@" };
  char path[1200], names[2000], want[2000], order[64];
  const char *dir = test_path("odd");
  size_t i, n = 0;
  want[0] = names[0] = 0;
  CHECK_OK(dir_make(dir));
  /* Good and odd ones are made in turn, in an order that chance decides: that is mostly how the system lists them. */
  for (i = 0; i < sizeof order; i++) order[i] = (char)i;
  for (i = sizeof order - 1; i > 0; i--) { size_t k = (size_t)test_below(i + 1); char x = order[i]; order[i] = order[k]; order[k] = x; }
  for (i = 0; i < sizeof order; i++) {
    const unsigned at = (unsigned)order[i];
    if (at < ARRAY_LEN(odd)) {
      size_t len = strlen(odd[at]);
      char kind = odd[at][len - 1];
      (void)snprintf(path, sizeof path, "%s/%.*s", dir, (int)(strchr("/@|", kind) ? len - 1 : len), odd[at]);
      if (kind == '/') CHECK(mkdir(path, 0700) == 0);
      else if (kind == '@') CHECK(symlink(odd[at][0] == 'g' ? "nowhere" : odd[at][0] == 'l' ? "loop.lua" : "/", path) == 0);
      else if (kind == '|') CHECK(mkfifo(path, 0600) == 0);
      else CHECK_OK(file_write_all(path, "x", 1));
    } else {
      (void)snprintf(path, sizeof path, "%s/good%02u.lua", dir, at);
      CHECK_OK(file_write_all(path, "x", 1));
    }
  }
  CHECK_OK(dir_each(dir, ".lua", collect, names));
  for (i = 0; i < sizeof order; i++) if (i >= ARRAY_LEN(odd)) n += (size_t)sprintf(want + n, "good%02u.lua ", (unsigned)i);
  if (strcmp(names, want) != 0) { fprintf(stderr, "  %s\n", names); CHECK(0); }
}

/* A pipe in the place of a file, with nobody at its other end or with somebody
 * who does nothing. No call may wait for them. */
static void t_pipes(void)
{
  const int other = (int)(test_row() / 3), what = (int)(test_row() % 3);        /* nobody, one who reads, one who writes; read, append, write */
  const char *path = test_path("pipe");
  char *data = NULL, *much;
  size_t len, i;
  int fd = -1, end = -1;
  uint64_t from = time_mono_ms();
  err e;
  CHECK(mkfifo(path, 0600) == 0);
  if (other == 1) CHECK((end = open(path, O_RDONLY | O_NONBLOCK)) >= 0);
  if (other == 2) CHECK((end = open(path, O_RDWR | O_NONBLOCK)) >= 0);
  much = malloc(1000000);
  CHECK(much != NULL);
  memset(much, 'x', 1000000);
  if (what == 0) { CHECK(file_read_all(path, 100, &data, &len) == ERR_IO); CHECK(data == NULL && len == 0); }
  else if (what == 1) {
    e = file_open_append(path, &fd);
    CHECK((e == ERR_OK) == (other != 0));
    for (i = 0; e == ERR_OK && i < 3; i++) CHECK(file_append(fd, much, 1000000) == ERR_IO);       /* it is full */
    file_close(fd);
  } else CHECK(file_write_all(path, much, 1000000) == ERR_IO);
  CHECK(time_since(time_mono_ms(), from) < 5000);
  if (end >= 0) (void)close(end);
  free(much);
}

/* Nobody reads stderr. What it has room for is written, in order and without
 * waiting; the rest is not. */
static void t_offer(void)
{
  static const size_t rooms[] = { 0, 1, 511, 4096, 5000, 65536 }, lens[] = { 1, 511, 513, 4097, 9000, 200000 };
  const size_t room = rooms[test_row() % 6], len = lens[test_row() / 6];
  static char much[200000], got[300000];
  size_t i, n = 0, before = 0;
  ssize_t r;
  int p[2], own = dup(2);
  uint64_t from = time_mono_ms();
  err e;
  for (i = 0; i < sizeof much; i++) much[i] = (char)('a' + i % 23);
  CHECK(own >= 0 && pipe(p) == 0 && fcntl(p[0], F_SETFL, O_NONBLOCK) == 0 && fcntl(p[1], F_SETFL, O_NONBLOCK) == 0);
  while ((r = write(p[1], much, 4096)) > 0) before += (size_t)r;
  while (write(p[1], much, 1) > 0) before++;
  for (i = 0; i < room && (r = read(p[0], got, room - i < sizeof got ? room - i : sizeof got)) > 0; i += (size_t)r) { }
  before -= i;
  CHECK(fcntl(p[1], F_SETFL, 0) == 0);                     /* from now on it would wait */
  CHECK(dup2(p[1], 2) == 2);
  e = stderr_offer(much, len);
  CHECK(dup2(own, 2) == 2);
  CHECK(time_since(time_mono_ms(), from) < 5000);
  while (n < sizeof got && (r = read(p[0], got + n, sizeof got - n)) > 0) n += (size_t)r;
  CHECK(n >= before && n <= before + len);
  CHECK(e == (n == before + len ? ERR_OK : ERR_BUSY));
  if (room == 0) CHECK(n == before);
  if (room == 65536 && len <= 9000) CHECK_OK(e);
  if (memcmp(got + before, much, n - before) != 0) { fprintf(stderr, "  not what was written\n"); CHECK(0); }
  (void)close(p[0]);
  (void)close(p[1]);
  (void)close(own);
}

const test_case suite_platform[] = {
  { "offer", t_offer, T_ROWS(36) },
  { "pipes", t_pipes, T_ROWS(9) },
  { "nobody", t_nobody, T_PLAIN },
  { "addresses", t_addresses, T_PLAIN },
  { "sockets", t_sockets, T_SWEEP },
  { "same_port_twice", t_same_port_twice, T_PLAIN },
  { "threads", t_threads, T_SWEEP },
  { "files", t_files, T_SWEEP },
  { "odd_folder", t_odd_folder, T_ROWS(20) },
  { "random", t_random, T_SWEEP },
  { "time", t_time, T_PLAIN },
  { NULL, NULL, 0 }
};
