/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Containers and chunks as bytes for the database, and back. Reading trusts
 * nothing: every length, number and name is checked, and whatever is wrong is
 * ERR_CORRUPT. DESIGN.md section 14.
 */
#ifndef MUD_BLOB_H
#define MUD_BLOB_H

#include "buffer.h"
#include "world.h"

/* A reference as it is stored: numbers instead of pointers. */
typedef struct stored_ref {
  uint64_t id, owns, spawner_id, spawner_location, due_ms, timer_by;
  uint32_t obj, count, spawned;
  uint8_t terrain;
  vtable *mods;                        /* belongs to the reader */
} stored_ref;

/* loc is the index in the chunk, 0 for a container. An error stops the reading. */
typedef err (*blob_ref_fn)(void *ctx, unsigned loc, const stored_ref *r);

err blob_put_container(const container *c, buffer *out);
err blob_put_chunk(const chunk *c, buffer *out);

/* left_ms is the world time when the character left, 0 if it was here. */
err blob_get_container(const void *data, size_t n, uint64_t id, uint64_t *left_ms, blob_ref_fn fn, void *ctx);
/* terrain and region have room for CHUNK_LOCATIONS numbers. */
err blob_get_chunk(const void *data, size_t n, int32_t cx, int32_t cy, int32_t cz, uint32_t *terrain, uint32_t *region,
                   blob_ref_fn fn, void *ctx);

#endif
