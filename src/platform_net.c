/* SPDX-License-Identifier: GPL-2.0-only */
#define _DARWIN_C_SOURCE   /* macOS hides INADDR_LOOPBACK from strict POSIX */
#include "platform_net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include "fault.h"

static int prepare(int fd)
{
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return -1;
  flags = fcntl(fd, F_GETFD, 0);
  if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0) return -1;
  return 0;
}

static void set_option(int fd, int level, int name)
{
  int on = 1;
  (void)setsockopt(fd, level, name, &on, (socklen_t)sizeof on);
}

static err listen_on(int family, unsigned *port, int loopback_only, int *out)
{
  struct sockaddr_in6 a6;
  struct sockaddr_in a4;
  struct sockaddr *sa;
  socklen_t len;
  int fd = socket(family, SOCK_STREAM, 0);
  if (fd < 0) return ERR_IO;
  set_option(fd, SOL_SOCKET, SO_REUSEADDR);
  if (family == AF_INET6) {
    int off = 0;
    (void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, (socklen_t)sizeof off);
    memset(&a6, 0, sizeof a6);
    a6.sin6_family = AF_INET6;
    a6.sin6_port = htons((uint16_t)*port);
    a6.sin6_addr = in6addr_any;
    sa = (struct sockaddr *)&a6;
    len = (socklen_t)sizeof a6;
  } else {
    memset(&a4, 0, sizeof a4);
    a4.sin_family = AF_INET;
    a4.sin_port = htons((uint16_t)*port);
    a4.sin_addr.s_addr = htonl(loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
    sa = (struct sockaddr *)&a4;
    len = (socklen_t)sizeof a4;
  }
  if (prepare(fd) != 0 || bind(fd, sa, len) != 0 || listen(fd, 128) != 0 ||
      getsockname(fd, sa, &len) != 0) {
    (void)close(fd);
    return ERR_IO;
  }
  *port = ntohs(family == AF_INET6 ? a6.sin6_port : a4.sin_port);
  *out = fd;
  return ERR_OK;
}

err net_listen(unsigned *port, int loopback_only, int *fd)
{
  if (fault_hit(FAULT_SOCKET)) return ERR_IO;
  if (*port > 65535u) return ERR_ARG;
  /* One IPv6 socket serves both families where the system has IPv6. */
  if (!loopback_only && listen_on(AF_INET6, port, 0, fd) == ERR_OK) return ERR_OK;
  return listen_on(AF_INET, port, loopback_only, fd);
}

static void addr_from_sockaddr(const struct sockaddr_storage *ss, net_addr *out)
{
  memset(out, 0, sizeof *out);
  if (ss->ss_family == AF_INET) {
    struct sockaddr_in a;
    memcpy(&a, ss, sizeof a);
    out->family = 4;
    memcpy(out->bytes, &a.sin_addr, 4);
  } else if (ss->ss_family == AF_INET6) {
    struct sockaddr_in6 a;
    memcpy(&a, ss, sizeof a);
    if (IN6_IS_ADDR_V4MAPPED(&a.sin6_addr)) {
      out->family = 4;
      memcpy(out->bytes, (const uint8_t *)&a.sin6_addr + 12, 4);
    } else {
      out->family = 6;
      memcpy(out->bytes, &a.sin6_addr, 16);
    }
  }
}

err net_accept(int listen_fd, int *fd, net_addr *addr)
{
  struct sockaddr_storage ss;
  socklen_t len = (socklen_t)sizeof ss;
  int c;
  if (fault_hit(FAULT_SOCKET)) return ERR_IO;
  memset(&ss, 0, sizeof ss);
  c = accept(listen_fd, (struct sockaddr *)&ss, &len);
  if (c < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ECONNABORTED)
      return ERR_BUSY;
    return ERR_IO;
  }
  if (prepare(c) != 0) { (void)close(c); return ERR_IO; }
  set_option(c, IPPROTO_TCP, TCP_NODELAY);
  set_option(c, SOL_SOCKET, SO_KEEPALIVE);
  addr_from_sockaddr(&ss, addr);
  *fd = c;
  return ERR_OK;
}

err net_connect_loopback(unsigned port, int *fd)
{
  struct sockaddr_in a;
  int c = socket(AF_INET, SOCK_STREAM, 0);
  if (c < 0) return ERR_IO;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons((uint16_t)port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(c, (struct sockaddr *)&a, (socklen_t)sizeof a) != 0 || prepare(c) != 0) {
    (void)close(c);
    return ERR_IO;
  }
  set_option(c, IPPROTO_TCP, TCP_NODELAY);
  *fd = c;
  return ERR_OK;
}

err net_socketpair(int fds[2])
{
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return ERR_IO;
  if (prepare(fds[0]) != 0 || prepare(fds[1]) != 0) {
    (void)close(fds[0]);
    (void)close(fds[1]);
    return ERR_IO;
  }
  return ERR_OK;
}

long net_read(int fd, char *buf, size_t n)
{
  ssize_t r;
  if (fault_hit(FAULT_SOCKET)) return NET_ERROR;
  r = read(fd, buf, n);
  if (r >= 0) return (long)r;
  if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return NET_WOULD_BLOCK;
  return NET_ERROR;
}

long net_write(int fd, const char *buf, size_t n)
{
  ssize_t r;
  if (fault_hit(FAULT_SOCKET)) return NET_ERROR;
  r = write(fd, buf, n);
  if (r >= 0) return (long)r;
  if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return NET_WOULD_BLOCK;
  return NET_ERROR;
}

void net_shutdown_write(int fd) { (void)shutdown(fd, SHUT_WR); }
void net_close(int fd) { if (fd >= 0) (void)close(fd); }

int net_poll(net_poll_item *items, size_t n, int timeout_ms)
{
  /* Translated in place so that callers never see struct pollfd. The array is
   * small enough for the stack only in blocks, so poll in one static table:
   * poll is called by the main thread only. */
  static struct pollfd fds[4096];
  size_t i;
  int rc;
  if (n > ARRAY_LEN(fds)) n = ARRAY_LEN(fds);
  for (i = 0; i < n; i++) {
    fds[i].fd = items[i].fd;
    fds[i].events = (short)(((items[i].want & NET_IN) ? POLLIN : 0) |
                            ((items[i].want & NET_OUT) ? POLLOUT : 0));
    fds[i].revents = 0;
    items[i].got = 0;
  }
  rc = poll(fds, (nfds_t)n, timeout_ms);
  if (rc <= 0) return 0;
  for (i = 0; i < n; i++) {
    short r = fds[i].revents;
    if (r & POLLIN) items[i].got |= NET_IN;
    if (r & POLLOUT) items[i].got |= NET_OUT;
    if (r & (POLLHUP | POLLERR | POLLNVAL)) items[i].got |= NET_HUP;
  }
  return rc;
}

size_t net_raise_fd_limit(size_t want)
{
  struct rlimit r;
  if (getrlimit(RLIMIT_NOFILE, &r) != 0) return 0;
  if (r.rlim_cur < (rlim_t)want) {
    struct rlimit up = r;
    up.rlim_cur = (r.rlim_max == RLIM_INFINITY || r.rlim_max > (rlim_t)want)
                    ? (rlim_t)want : r.rlim_max;
    if (setrlimit(RLIMIT_NOFILE, &up) == 0) r = up;
  }
  return (size_t)r.rlim_cur;
}

/* Addresses ---------------------------------------------------------------- */

void net_addr_format(const net_addr *a, char out[NET_ADDR_TEXT])
{
  const char *ok = NULL;
  if (a->family == 4) ok = inet_ntop(AF_INET, a->bytes, out, NET_ADDR_TEXT);
  else if (a->family == 6) ok = inet_ntop(AF_INET6, a->bytes, out, NET_ADDR_TEXT);
  if (!ok) strcpy(out, "unknown");
}

int net_addr_parse(const char *s, size_t n, net_addr *out)
{
  char text[NET_ADDR_TEXT];
  uint8_t raw[16];
  static const uint8_t mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
  memset(out, 0, sizeof *out);
  if (n == 0 || n >= sizeof text || memchr(s, 0, n)) return 0;
  memcpy(text, s, n);
  text[n] = 0;
  if (inet_pton(AF_INET, text, raw) == 1) {
    out->family = 4;
    memcpy(out->bytes, raw, 4);
    return 1;
  }
  if (inet_pton(AF_INET6, text, raw) == 1) {
    if (memcmp(raw, mapped, sizeof mapped) == 0) {
      out->family = 4;
      memcpy(out->bytes, raw + 12, 4);
    } else {
      out->family = 6;
      memcpy(out->bytes, raw, 16);
    }
    return 1;
  }
  return 0;
}

int net_addr_is_loopback(const net_addr *a)
{
  static const uint8_t six[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
  if (a->family == 4) return a->bytes[0] == 127;
  if (a->family == 6) return memcmp(a->bytes, six, 16) == 0;
  return 0;
}

int net_addr_equal(const net_addr *a, const net_addr *b)
{
  return a->family == b->family && memcmp(a->bytes, b->bytes, sizeof a->bytes) == 0;
}

int net_range_parse(const char *s, size_t n, net_addr *base, unsigned *bits)
{
  const char *slash = memchr(s, '/', n);
  size_t addr_len = slash ? (size_t)(slash - s) : n;
  unsigned max, i;
  if (!net_addr_parse(s, addr_len, base)) return 0;
  max = base->family == 4 ? 32u : 128u;
  *bits = max;
  if (slash) {
    size_t left = n - addr_len - 1;
    unsigned v = 0;
    if (left == 0 || left > 3) return 0;
    for (i = 0; i < left; i++) {
      char c = slash[1 + i];
      if (c < '0' || c > '9') return 0;
      v = v * 10u + (unsigned)(c - '0');
    }
    if (v > max) return 0;
    *bits = v;
  }
  /* Clear the host part, so that equal ranges look equal. */
  for (i = *bits; i < max; i++)
    base->bytes[i / 8] = (uint8_t)(base->bytes[i / 8] & ~(0x80u >> (i % 8)));
  return 1;
}

int net_range_has(const net_addr *base, unsigned bits, const net_addr *a)
{
  unsigned whole = bits / 8, rest = bits % 8;
  if (base->family != a->family) return 0;
  if (memcmp(base->bytes, a->bytes, whole) != 0) return 0;
  if (rest) {
    unsigned mask = (0xff00u >> rest) & 0xffu;
    if ((base->bytes[whole] & mask) != (a->bytes[whole] & mask)) return 0;
  }
  return 1;
}

/* Wake-up pipe ------------------------------------------------------------- */

err wake_open(wake_pipe *w)
{
  w->fds[0] = w->fds[1] = -1;
  if (fault_hit(FAULT_SOCKET)) return ERR_IO;
  if (pipe(w->fds) != 0) return ERR_IO;
  if (prepare(w->fds[0]) != 0 || prepare(w->fds[1]) != 0) { wake_close(w); return ERR_IO; }
  return ERR_OK;
}

void wake_close(wake_pipe *w)
{
  if (w->fds[0] >= 0) (void)close(w->fds[0]);
  if (w->fds[1] >= 0) (void)close(w->fds[1]);
  w->fds[0] = w->fds[1] = -1;
}

void wake_signal(wake_pipe *w)
{
  int saved = errno;
  char c = 1;
  ssize_t r = write(w->fds[1], &c, 1);   /* a full pipe is already awake */
  (void)r;
  errno = saved;
}

void wake_drain(wake_pipe *w)
{
  char buf[256];
  while (read(w->fds[0], buf, sizeof buf) == (ssize_t)sizeof buf) { }
}
