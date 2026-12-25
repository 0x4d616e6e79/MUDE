/* SPDX-License-Identifier: GPL-2.0-only */
/* Sockets, poll and the wake-up pipe. */
#ifndef MUD_PLATFORM_NET_H
#define MUD_PLATFORM_NET_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"

typedef struct net_addr {
  uint8_t family;       /* 4, 6, or 0 for unknown */
  uint8_t bytes[16];    /* 4 bytes for IPv4; an IPv4-mapped address becomes IPv4 */
} net_addr;

#define NET_ADDR_TEXT 48

/* Results of net_read and net_write that are not a byte count. */
enum { NET_WOULD_BLOCK = -1, NET_ERROR = -2, NET_EOF = 0 };

enum { NET_IN = 1, NET_OUT = 2, NET_HUP = 4 };

typedef struct net_poll_item {
  int fd;
  int want;      /* NET_IN, NET_OUT */
  int got;       /* NET_IN, NET_OUT, NET_HUP */
} net_poll_item;

/* Port 0 picks a free one. *port receives the port in use. ERR_BUSY: another
 * program has it. */
err net_listen(unsigned *port, int loopback_only, int *fd);
/* ERR_BUSY when nobody is waiting. */
err net_accept(int listen_fd, int *fd, net_addr *addr);
err net_connect_loopback(unsigned port, int *fd);
long net_read(int fd, char *buf, size_t n);
long net_write(int fd, const char *buf, size_t n);
void net_shutdown_write(int fd);
void net_close(int fd);
/* Returns how many are ready; an interrupted wait returns 0. */
int net_poll(net_poll_item *items, size_t n, int timeout_ms);
/* Raises the limit on open files if it can. Returns the limit in force. */
size_t net_raise_fd_limit(size_t want);

void net_addr_format(const net_addr *a, char out[NET_ADDR_TEXT]);
int net_addr_parse(const char *s, size_t n, net_addr *out);
int net_addr_is_loopback(const net_addr *a);
int net_addr_equal(const net_addr *a, const net_addr *b);
/* "10.0.0.0/8", or a single address. */
int net_range_parse(const char *s, size_t n, net_addr *base, unsigned *bits);
int net_range_has(const net_addr *base, unsigned bits, const net_addr *a);

typedef struct wake_pipe { int fds[2]; } wake_pipe;
err wake_open(wake_pipe *w);
void wake_close(wake_pipe *w);
void wake_signal(wake_pipe *w);   /* safe in any thread and in signal handlers */
void wake_drain(wake_pipe *w);

#endif
