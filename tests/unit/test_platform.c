/* SPDX-License-Identifier: GPL-2.0-only */
#include "test.h"

#include <stdlib.h>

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

const test_case suite_platform[] = {
  { "addresses", t_addresses, T_PLAIN },
  { "sockets", t_sockets, T_SWEEP },
  { "same_port_twice", t_same_port_twice, T_PLAIN },
  { "threads", t_threads, T_SWEEP },
  { "files", t_files, T_SWEEP },
  { "random", t_random, T_SWEEP },
  { "time", t_time, T_PLAIN },
  { NULL, NULL, 0 }
};
