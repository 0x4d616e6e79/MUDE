/* SPDX-License-Identifier: GPL-2.0-only */
/* Random numbers for the game, and hashing for tables in memory. */
#ifndef MUD_RANDOM_H
#define MUD_RANDOM_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"

err random_init(void);                         /* seeds both from the system */
void random_seed(uint64_t seed);               /* for tests */
uint64_t random_u64(void);
int64_t random_between(int64_t low, int64_t high);   /* both included; low <= high */
double random_unit(void);                      /* 0 <= x < 1 */

/* Not stable between runs: never store these. */
uint64_t hash_bytes(const void *p, size_t n);
uint64_t hash_u64(uint64_t v);

#endif
