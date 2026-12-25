#include "ratelimit.h"

#include <stdio.h>
#include <string.h>

#include "memory.h"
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

static addr_entry *entry(limits *l, const net_addr *a, int make)
{
  net_addr k = counted_as(a);
  addr_entry **slot = slot_of(l, &k), *e;
  for (e = *slot; e; e = e->next) if (net_addr_equal(&e->addr, &k)) return e;
  if (!make || l->entries >= LIMITS_ENTRIES_MAX) return NULL;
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
  addr_entry *e = entry(l, a, 1);
  if (!e) return ERR_NOMEM;
  if (now_ms - e->window_ms >= 60000u || e->connects == 0) { e->window_ms = now_ms; e->connects = 0; }
  if (e->connects >= per_min || e->sessions >= at_once) return ERR_DENIED;
  e->connects++;
  e->sessions++;
  return ERR_OK;
}

void limits_closed(limits *l, const net_addr *a)
{
  addr_entry *e = entry(l, a, 0);
  if (e && e->sessions > 0) e->sessions--;
}

#define FAILURES_FORGET_MS 3600000u

unsigned limits_failures(limits *l, const net_addr *a, uint64_t now_ms)
{
  addr_entry *e = entry(l, a, 0);
  if (!e || now_ms - e->failures_ms >= FAILURES_FORGET_MS) return 0;
  return e->failures;
}

void limits_failed(limits *l, const net_addr *a, uint64_t now_ms)
{
  addr_entry *e = entry(l, a, 1);
  if (!e) return;
  if (now_ms - e->failures_ms >= FAILURES_FORGET_MS) e->failures = 0;
  e->failures++;
  e->failures_ms = now_ms;
}

void limits_tidy(limits *l, uint64_t now_ms)
{
  size_t i;
  for (i = 0; i < ARRAY_LEN(l->slots); i++) {
    addr_entry **at = &l->slots[i];
    while (*at) {
      addr_entry *e = *at;
      if (e->sessions == 0 && now_ms - e->window_ms >= 60000u &&
          (e->failures == 0 || now_ms - e->failures_ms >= FAILURES_FORGET_MS)) {
        *at = e->next;
        mem_free(e);
        l->entries--;
      } else at = &e->next;
    }
  }
}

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
