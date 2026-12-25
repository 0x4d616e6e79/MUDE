/* SPDX-License-Identifier: GPL-2.0-only */
#include "ratelimit.h"

#include <stdio.h>
#include <string.h>

#include "memory.h"
#include "platform_time.h"
#include "random.h"

double bucket_left(bucket *b, double rate, double burst, uint64_t now_ms)
{
  if (!b->started) { b->tokens = burst; b->started = 1; }
  else if (now_ms > b->at_ms) b->tokens += (double)(now_ms - b->at_ms) * rate / 1000.0;
  if (b->tokens > burst) b->tokens = burst;
  b->at_ms = now_ms;
  return b->tokens;
}

void bucket_spend(bucket *b, double amount) { b->tokens -= amount; }

int bucket_take(bucket *b, double rate, double burst, double amount, uint64_t now_ms)
{
  if (bucket_left(b, rate, burst, now_ms) < amount) return 0;
  bucket_spend(b, amount);
  return 1;
}

void limits_init(limits *l) { memset(l, 0, sizeof *l); }

void limits_free(limits *l)
{
  size_t i;
  for (i = 0; i < ARRAY_LEN(l->slots); i++) {
    addr_entry *e = l->slots[i];
    while (e) { addr_entry *next = e->next; mem_free(e); e = next; }
  }
  mem_free(l->bans);
  limits_init(l);
}

static net_addr counted_as(const net_addr *a)
{
  net_addr k = *a;
  if (k.family == 6) memset(k.bytes + 8, 0, 8);
  return k;
}

static addr_entry **slot_of(limits *l, const net_addr *k)
{
  return &l->slots[hash_bytes(k, sizeof *k) % ARRAY_LEN(l->slots)];
}

static void drop_idle(limits *l, uint64_t now_ms, int hard);

/* make: a new one if there is none; now_ms matters only then. */
static addr_entry *entry(limits *l, const net_addr *a, int make, uint64_t now_ms)
{
  net_addr k = counted_as(a);
  addr_entry **slot = slot_of(l, &k), *e;
  for (e = *slot; e; e = e->next) if (net_addr_equal(&e->addr, &k)) return e;
  if (!make) return NULL;
  if (l->entries >= LIMITS_ENTRIES_MAX) drop_idle(l, now_ms, 1);
  if (l->entries >= LIMITS_ENTRIES_MAX) return NULL;
  e = mem_zalloc(MEM_SESSION, sizeof *e);
  if (!e) return NULL;
  e->addr = k;
  e->next = *slot;
  *slot = e;
  l->entries++;
  return e;
}

err limits_connect(limits *l, const net_addr *a, unsigned per_min, unsigned at_once, uint64_t now_ms)
{
  addr_entry *e = entry(l, a, 1, now_ms);
  if (!e) return ERR_NOMEM;
  if (time_since(now_ms, e->window_ms) >= 60000u || e->connects == 0) { e->window_ms = now_ms; e->connects = 0; }
  if (e->connects >= per_min || e->sessions >= at_once) return ERR_DENIED;
  e->connects++;
  e->sessions++;
  return ERR_OK;
}

void limits_closed(limits *l, const net_addr *a)
{
  addr_entry *e = entry(l, a, 0, 0);
  if (e && e->sessions > 0) e->sessions--;
}

/* Longer than the longest wait, or the count would begin again just then. */
#define FAILURES_FORGET_MS 7200000u
#define FAILURES_FREE 5u
#define SIGNUPS_FORGET_MS 3600000u

uint64_t failure_wait(unsigned failures, uint64_t last_ms, uint64_t now_ms)
{
  uint64_t wait;
  if (failures < FAILURES_FREE) return 0;
  wait = failures - FAILURES_FREE >= 6 ? 3600000u : (uint64_t)60000u << (failures - FAILURES_FREE);
  return time_since(now_ms, last_ms) >= wait ? 0 : wait - time_since(now_ms, last_ms);
}

unsigned limits_failures(limits *l, const net_addr *a, uint64_t now_ms)
{
  addr_entry *e = entry(l, a, 0, 0);
  if (!e || time_since(now_ms, e->failures_ms) >= FAILURES_FORGET_MS) return 0;
  return e->failures;
}

uint64_t limits_wait(limits *l, const net_addr *a, uint64_t now_ms)
{
  const addr_entry *e = entry(l, a, 0, 0);
  return e ? failure_wait(limits_failures(l, a, now_ms), e->failures_ms, now_ms) : 0;
}

void limits_failed(limits *l, const net_addr *a, uint64_t now_ms)
{
  addr_entry *e = entry(l, a, 1, now_ms);
  if (!e) return;
  if (time_since(now_ms, e->failures_ms) >= FAILURES_FORGET_MS) e->failures = 0;
  if (e->failures < 1000000u) e->failures++;
  e->failures_ms = now_ms;
}

unsigned limits_signups(limits *l, const net_addr *a, uint64_t now_ms)
{
  const addr_entry *e = entry(l, a, 0, 0);
  return e && time_since(now_ms, e->signups_ms) < SIGNUPS_FORGET_MS ? e->signups : 0;
}

void limits_signed_up(limits *l, const net_addr *a, uint64_t now_ms)
{
  addr_entry *e = entry(l, a, 1, now_ms);
  if (!e) return;
  if (e->signups == 0 || time_since(now_ms, e->signups_ms) >= SIGNUPS_FORGET_MS) { e->signups = 0; e->signups_ms = now_ms; }
  e->signups++;
}

/* With hard set, a few failures are forgotten too, to make room. */
static void drop_idle(limits *l, uint64_t now_ms, int hard)
{
  size_t i;
  for (i = 0; i < ARRAY_LEN(l->slots); i++) {
    addr_entry **at = &l->slots[i];
    while (*at) {
      addr_entry *e = *at;
      int failures = e->failures > 0 && time_since(now_ms, e->failures_ms) < FAILURES_FORGET_MS;
      int signups = e->signups > 0 && time_since(now_ms, e->signups_ms) < SIGNUPS_FORGET_MS;
      int connects = time_since(now_ms, e->window_ms) < 60000u;
      if (e->sessions == 0 && (hard ? !(failures && e->failures >= FAILURES_FREE) : !failures && !signups && !connects)) {
        *at = e->next;
        mem_free(e);
        l->entries--;
      } else at = &e->next;
    }
  }
}

void limits_tidy(limits *l, uint64_t now_ms) { drop_idle(l, now_ms, 0); }

/* Bans --------------------------------------------------------------------- */

void ban_text(ban *b)
{
  char a[NET_ADDR_TEXT];
  net_addr_format(&b->base, a);
  if (b->bits == (b->base.family == 4 ? 32u : 128u)) (void)snprintf(b->text, sizeof b->text, "%s", a);
  else (void)snprintf(b->text, sizeof b->text, "%.45s/%u", a, b->bits & 255u);
}

err ban_set(limits *l, const ban *b)
{
  size_t i;
  for (i = 0; i < l->ban_count; i++)
    if (strcmp(l->bans[i].text, b->text) == 0) { l->bans[i] = *b; return ERR_OK; }
  if (l->ban_count == l->ban_cap) {
    size_t cap = l->ban_cap ? l->ban_cap * 2 : 16;
    ban *grown = mem_resize(MEM_SESSION, l->bans, cap * sizeof *grown);
    if (!grown) return ERR_NOMEM;
    l->bans = grown;
    l->ban_cap = cap;
  }
  l->bans[l->ban_count++] = *b;
  return ERR_OK;
}

err ban_clear(limits *l, const char *text, size_t n)
{
  size_t i;
  for (i = 0; i < l->ban_count; i++) {
    if (strlen(l->bans[i].text) != n || memcmp(l->bans[i].text, text, n) != 0) continue;
    memmove(&l->bans[i], &l->bans[i + 1], (l->ban_count - i - 1) * sizeof l->bans[0]);
    l->ban_count--;
    return ERR_OK;
  }
  return ERR_NOT_FOUND;
}

const ban *ban_find(const limits *l, const net_addr *a, int64_t wall_now)
{
  size_t i;
  for (i = 0; i < l->ban_count; i++) {
    const ban *b = &l->bans[i];
    if (b->until >= 0 && b->until <= wall_now) continue;
    if (net_range_has(&b->base, b->bits, a)) return b;
  }
  return NULL;
}

void ban_tidy(limits *l, int64_t wall_now)
{
  size_t i = 0;
  while (i < l->ban_count) {
    if (l->bans[i].until >= 0 && l->bans[i].until <= wall_now) {
      memmove(&l->bans[i], &l->bans[i + 1], (l->ban_count - i - 1) * sizeof l->bans[0]);
      l->ban_count--;
    } else i++;
  }
}
