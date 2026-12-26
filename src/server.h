/* SPDX-License-Identifier: GPL-2.0-only */
/* Everything together: the main loop, and what a line of input means. */
#ifndef MUD_SERVER_H
#define MUD_SERVER_H

#include "admin.h"
#include "config.h"
#include "net.h"
#include "script.h"
#include "store.h"

typedef struct server server;

/* How much memory the world, the sessions and the undo of one command may use. */
void server_limits(const config *cfg);
/* Opens everything in order. When a step fails the earlier ones are undone and
 * why says what is wrong. The configuration is copied. */
err server_open(server **out, const config *cfg, buffer *why);
void server_close(server *v);
/* Runs until it is told to stop. */
void server_run(server *v);
int server_exit_code(const server *v);     /* once it has stopped: 75 asks for a new start */
/* One round of the main loop, waiting at most this long. */
void server_round(server *v, int wait_ms);

unsigned server_port(const server *v);
world *server_world(server *v);
network *server_net(server *v);
wake_pipe *server_wake(server *v);
store *server_store(server *v);
admin *server_admin(server *v);

#endif
