/* SPDX-License-Identifier: GPL-2.0-only */
/* Rate limits, per-address counts and address bans. */
#ifndef MUD_RATELIMIT_H
#define MUD_RATELIMIT_H

#include "error.h"
#include "platform_net.h"

/* A token bucket: burst at once, then rate a second. */
typedef struct bucket { double tokens; uint64_t at_ms; int started; } bucket;
int bucket_take(bucket *b, double rate, double burst, double amount, uint64_t now_ms);
double bucket_left(bucket *b, double rate, double burst, uint64_t now_ms);
void bucket_spend(bucket *b, double amount);   /* may go below zero */

typedef struct addr_entry {
  struct addr_entry *next;
  net_addr addr;                 /* IPv6 is counted by its /64 network */
  unsigned sessions;
  unsigned connects;             /* since the window began */
  uint64_t window_ms;
  unsigned failures, signups;    /* failed sign-ins and new accounts */
  uint64_t failures_ms, signups_ms;
} addr_entry;

typedef struct ban {
  net_addr base;
  unsigned bits;
  int64_t until;                 /* wall seconds, -1 forever */
  char text[NET_ADDR_TEXT + 4];
  char reason[160];
  char by[20];
} ban;

typedef struct limits {
  addr_entry *slots[1024];
  size_t entries;
  ban *bans;
  size_t ban_count, ban_cap;
} limits;

#define LIMITS_ENTRIES_MAX 65536u

void limits_init(limits *l);
void limits_free(limits *l);

/* Counts a new connection. ERR_DENIED if it is over a limit. Pair each ERR_OK
 * with limits_closed. */
err limits_connect(limits *l, const net_addr *a, unsigned per_min, unsigned at_once, uint64_t now_ms);
void limits_closed(limits *l, const net_addr *a);
/* After five failed sign-ins a minute must pass, then twice as long each time,
 * up to an hour. How long is left when the last failure was at last_ms? */
uint64_t failure_wait(unsigned failures, uint64_t last_ms, uint64_t now_ms);
/* The same for all sign-ins from one address. */
unsigned limits_failures(limits *l, const net_addr *a, uint64_t now_ms);
void limits_failed(limits *l, const net_addr *a, uint64_t now_ms);
uint64_t limits_wait(limits *l, const net_addr *a, uint64_t now_ms);
/* New accounts from one address in the last hour. */
unsigned limits_signups(limits *l, const net_addr *a, uint64_t now_ms);
void limits_signed_up(limits *l, const net_addr *a, uint64_t now_ms);
void limits_tidy(limits *l, uint64_t now_ms);

err ban_set(limits *l, const ban *b);          /* replaces one with the same range */
err ban_clear(limits *l, const char *text, size_t n);
const ban *ban_find(const limits *l, const net_addr *a, int64_t wall_now);
void ban_tidy(limits *l, int64_t wall_now);
void ban_text(ban *b);                         /* fills text from base and bits */

#endif
