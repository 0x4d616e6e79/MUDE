/* SPDX-License-Identifier: GPL-2.0-only */
#include "memory.h"

#include <stdlib.h>
#include <string.h>

#include "error.h"
#include "fault.h"
#include "platform_thread.h"

#define MAGIC 0x6d756421u
#define MAGIC_FREED 0xdeadbeefu

typedef struct header {
  size_t size;
  uint32_t area;
  uint32_t magic;
} header;

/* Blocks must be aligned for any type; two words keep 16-byte alignment. */
typedef char header_is_16_bytes[sizeof(header) == 16 ? 1 : -1];

static volatile uint64_t used[MEM_AREAS];
static volatile uint64_t peak[MEM_AREAS];
static volatile uint64_t blocks;
static uint64_t limits[MEM_AREAS];

static int account(mem_area area, size_t n)
{
  uint64_t now = atomic_add(&used[area], n);
  if (limits[area] && now > limits[area]) {
    (void)atomic_sub(&used[area], n);
    return 0;
  }
  atomic_raise(&peak[area], now);
  return 1;
}

void *mem_alloc(mem_area area, size_t n)
{
  header *h;
  if (n > SIZE_MAX / 2 || fault_hit(FAULT_ALLOC)) return NULL;
  if (!account(area, n)) return NULL;
  h = malloc(sizeof *h + n);
  if (!h) { (void)atomic_sub(&used[area], n); return NULL; }
  h->size = n;
  h->area = (uint32_t)area;
  h->magic = MAGIC;
  (void)atomic_add(&blocks, 1);
  return h + 1;
}

void *mem_zalloc(mem_area area, size_t n)
{
  void *p = mem_alloc(area, n);
  if (p) memset(p, 0, n);
  return p;
}

void *mem_resize(mem_area area, void *p, size_t n)
{
  header *h, *g;
  size_t old;
  if (!p) return mem_alloc(area, n);
  h = (header *)p - 1;
  ASSERT(h->magic == MAGIC && h->area == (uint32_t)area);
  old = h->size;
  if (n > SIZE_MAX / 2 || fault_hit(FAULT_ALLOC)) return NULL;
  if (n > old && !account(area, n - old)) return NULL;
  g = realloc(h, sizeof *h + n);
  if (!g) {
    if (n > old) (void)atomic_sub(&used[area], n - old);
    return NULL;
  }
  if (n < old) (void)atomic_sub(&used[area], old - n);
  g->size = n;
  return g + 1;
}

void mem_free(void *p)
{
  header *h;
  if (!p) return;
  h = (header *)p - 1;
  ASSERT(h->magic == MAGIC);
  h->magic = MAGIC_FREED;
  (void)atomic_sub(&used[h->area], h->size);
  (void)atomic_sub(&blocks, 1);
  free(h);
}

void *mem_raw_resize(mem_area area, void *p, size_t old_n, size_t new_n)
{
  void *q;
  if (new_n == 0) {
    if (p) {
      free(p);
      (void)atomic_sub(&used[area], old_n);
      (void)atomic_sub(&blocks, 1);
    }
    return NULL;
  }
  if (!p) old_n = 0;
  if (p && new_n <= old_n) {           /* cannot fail: Lua relies on it, and a block that stays too large does no harm */
    q = fault_hit(FAULT_ALLOC) ? NULL : realloc(p, new_n);
    (void)atomic_sub(&used[area], old_n - new_n);
    return q ? q : p;
  }
  if (fault_hit(FAULT_ALLOC) || !account(area, new_n - old_n)) return NULL;
  q = realloc(p, new_n);
  if (!q) { (void)atomic_sub(&used[area], new_n - old_n); return NULL; }
  if (!p) (void)atomic_add(&blocks, 1);
  return q;
}

void mem_set_limit(mem_area area, uint64_t bytes) { limits[area] = bytes; }
uint64_t mem_limit(mem_area area) { return limits[area]; }
uint64_t mem_used(mem_area area) { return atomic_get(&used[area]); }
uint64_t mem_peak(mem_area area) { return atomic_get(&peak[area]); }
uint64_t mem_blocks(void) { return atomic_get(&blocks); }

const char *mem_area_name(mem_area area)
{
  static const char *const names[MEM_AREAS] = {
    "general", "lua", "world", "sessions", "undo", "database"
  };
  return names[area];
}
