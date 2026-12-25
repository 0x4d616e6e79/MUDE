/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Counted memory. Every block belongs to an area; an area can have a limit.
 * Allocation returns NULL when the system or the area has no more.
 */
#ifndef MUD_MEMORY_H
#define MUD_MEMORY_H

#include <stddef.h>
#include <stdint.h>

typedef enum mem_area {
  MEM_GENERAL,
  MEM_LUA,
  MEM_WORLD,
  MEM_SESSION,
  MEM_UNDO,
  MEM_DB,
  MEM_AREAS
} mem_area;

void *mem_alloc(mem_area area, size_t n);     /* contents undefined */
void *mem_zalloc(mem_area area, size_t n);    /* zeroed */
void *mem_resize(mem_area area, void *p, size_t n);  /* p may be NULL; on failure p is untouched */
void mem_free(void *p);                       /* NULL is fine */

/* Raw blocks for callers that know their sizes, such as Lua. */
void *mem_raw_resize(mem_area area, void *p, size_t old_n, size_t new_n);

void mem_set_limit(mem_area area, uint64_t bytes);   /* 0 = none */
uint64_t mem_limit(mem_area area);
uint64_t mem_used(mem_area area);
uint64_t mem_peak(mem_area area);
uint64_t mem_blocks(void);                    /* live blocks in all areas */
const char *mem_area_name(mem_area area);

#endif
