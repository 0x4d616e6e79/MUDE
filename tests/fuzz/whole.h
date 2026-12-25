/* SPDX-License-Identifier: GPL-2.0-only */
/* A whole server for the fuzzer, with one player on it. */
#ifndef MUD_FUZZ_WHOLE_H
#define MUD_FUZZ_WHOLE_H

#include "../unit/game.h"

typedef struct whole { game g; client c; unsigned long inputs, news; int admin; } whole;

/* A new server with an empty database, and somebody who plays on it. */
void whole_new(whole *w, int admin);
/* Lets the server read all of it and answer. 0 when the connection is over. */
int whole_type(whole *w, const char *p, size_t n);
/* Closes the server, if there is one. */
void whole_end(void);
extern unsigned long whole_worlds;               /* how many there were */
/* After every input: looks for damage, and begins anew now and then. */
void whole_check(whole *w, int alive);

#endif
