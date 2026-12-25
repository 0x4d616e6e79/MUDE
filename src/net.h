/* SPDX-License-Identifier: GPL-2.0-only */
/* Listening, polling, reading and writing for every session. */
#ifndef MUD_NET_H
#define MUD_NET_H

#include "session.h"

typedef struct network {
  const config *cfg;
  wake_pipe *wake;
  int listen_fd, proxy_fd;
  unsigned port, proxy_port;
  session **sessions;              /* in order of connection */
  size_t count, max;
  uint64_t next_id;
  size_t turn;                     /* who runs first next time */
  net_poll_item *items;
  char *line;                      /* the line being run */
  limits lim;
  uint64_t accept_pause_ms, tidy_ms;
  int accepting;

  void *ctx;                       /* the layer above */
  void (*on_open)(void *ctx, session *s);           /* negotiation is over */
  void (*on_line)(void *ctx, session *s, const char *p, size_t n);
  void (*on_prompt)(void *ctx, session *s);         /* write a prompt if one is due */
  void (*on_close)(void *ctx, session *s);          /* the session is about to go */
} network;

err net_open(network *n, const config *cfg, wake_pipe *wake);
/* Closes every connection and port. What the network remembers, such as bans,
 * stays until net_free: answers of the database may still come. */
void net_close_all(network *n);
void net_free(network *n);
/* Waits up to timeout_ms, then accepts and reads whatever is ready. Returns 1
 * if the wake-up pipe had something. */
int net_wait(network *n, int timeout_ms);
/* Runs waiting lines, one per session per round, until there are none that
 * may run or the slice is used. Returns how many ran. */
unsigned net_run_lines(network *n, uint64_t slice_us);
void net_tick(network *n, uint64_t now_ms);
void net_flush(network *n, uint64_t now_ms);
int net_lines_ready(network *n, uint64_t now_ms);
session *net_session(network *n, uint64_t id);

#endif
