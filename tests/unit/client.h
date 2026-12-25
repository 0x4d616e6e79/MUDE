/* SPDX-License-Identifier: GPL-2.0-only */
/* A telnet client for tests that talk to a server in the same process. */
#ifndef MUD_TEST_CLIENT_H
#define MUD_TEST_CLIENT_H

#include "buffer.h"
#include "test.h"

typedef struct client {
  int fd;
  buffer in;       /* everything received */
  int eof;
  int plain;       /* leave out color codes */
  int in_code;
} client;

err client_open(client *c, unsigned port);
void client_close(client *c);
void client_read(client *c);
void client_send(client *c, const char *p, size_t n);
int client_saw(const client *c, const char *z);

#define SEND(c, lit) client_send((c), (lit), sizeof(lit) - 1)
/* Answers every question, so negotiation is over at once. */
#define SETTLE(c) SEND(c, "\377\374\037\377\374\030")

#endif
