/* SPDX-License-Identifier: GPL-2.0-only */
#include "blob.h"

#include <string.h>

#include "codec.h"

enum { KIND_CONTAINER = 1, KIND_CHUNK = 2 };
enum { HAS_COUNT = 1, HAS_SPAWNED = 2, HAS_OWNS = 4, HAS_SPAWNER = 8, HAS_TIMER = 16, HAS_MODS = 32, IS_TERRAIN = 64, HAS_ALL = 127 };
#define DEPTH_MAX 40u                          /* no configuration allows more */

/* Writing ------------------------------------------------------------------ */

static void put_ref(enc *e, const ref *r)
{
  unsigned has = (r->count != 1 ? HAS_COUNT : 0u) | (r->spawned ? HAS_SPAWNED : 0u) | (r->owns ? HAS_OWNS : 0u) |
                 (r->spawner_id ? HAS_SPAWNER : 0u) | (r->due_ms ? HAS_TIMER : 0u) | (r->mods ? HAS_MODS : 0u) | (r->terrain ? IS_TERRAIN : 0u);
  buffer *b = &e->body;
  buf_add_u8(b, has);
  buf_add_u64(b, r->by_id.id);
  buf_add_u32(b, (uint32_t)r->obj->by_id.id);
  if (has & HAS_COUNT) buf_add_u32(b, r->count);
  if (has & HAS_SPAWNED) buf_add_u32(b, r->spawned);
  if (has & HAS_OWNS) buf_add_u64(b, r->owns->by_id.id);
  if (has & HAS_SPAWNER) { buf_add_u64(b, r->spawner_id); buf_add_u64(b, r->spawner_location); }
  if (has & HAS_TIMER) { buf_add_u64(b, r->due_ms); buf_add_u64(b, r->timer_by); }
  if (has & HAS_MODS) enc_table(e, r->mods);
}

static void put_refs(enc *e, const container *c)
{
  const ref *r;
  buf_add_u32(&e->body, c->refs + (c->terrain ? 1u : 0u));
  if (c->terrain) put_ref(e, c->terrain);
  for (r = c->first; r; r = r->next) put_ref(e, r);
}

err blob_put_container(const container *c, buffer *out)
{
  enc e;
  err r;
  enc_init(&e);
  buf_add_u64(&e.body, c->by_id.id);
  buf_add_u64(&e.body, c->player ? c->player->left_ms : 0);
  put_refs(&e, c);
  r = enc_finish(&e, KIND_CONTAINER, out);
  enc_free(&e);
  return r;
}

/* Most locations are like their neighbors, so runs are short work. */
static void put_runs(enc *e, const uint32_t *v)
{
  unsigned i = 0, n;
  while (i < CHUNK_LOCATIONS) {
    for (n = 1; i + n < CHUNK_LOCATIONS && v[i + n] == v[i]; n++) {}
    buf_add_u16(&e->body, n);
    buf_add_u32(&e->body, v[i]);
    i += n;
  }
}

err blob_put_chunk(const chunk *c, buffer *out)
{
  enc e;
  err r;
  unsigned i, used = 0;
  enc_init(&e);
  buf_add_u32(&e.body, (uint32_t)c->cx);
  buf_add_u32(&e.body, (uint32_t)c->cy);
  buf_add_u32(&e.body, (uint32_t)c->cz);
  put_runs(&e, c->terrain);
  put_runs(&e, c->region);
  for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->at[i] && (c->at[i]->first || c->at[i]->terrain)) used++;
  buf_add_u16(&e.body, used);
  for (i = 0; i < CHUNK_LOCATIONS; i++) {
    if (!c->at[i] || !(c->at[i]->first || c->at[i]->terrain)) continue;
    buf_add_u16(&e.body, i);
    put_refs(&e, c->at[i]);
  }
  r = enc_finish(&e, KIND_CHUNK, out);
  enc_free(&e);
  return r;
}

/* Reading ------------------------------------------------------------------ */

static err get_ref(dec *d, stored_ref *r)
{
  unsigned has = dec_u8(d);
  uint32_t i;
  err e;
  memset(r, 0, sizeof *r);
  if (has & ~(unsigned)HAS_ALL) return ERR_CORRUPT;
  r->id = dec_u64(d);
  r->obj = dec_u32(d);
  r->count = has & HAS_COUNT ? dec_u32(d) : 1;
  if (has & HAS_SPAWNED) r->spawned = dec_u32(d);
  if (has & HAS_OWNS) r->owns = dec_u64(d);
  if (has & HAS_SPAWNER) { r->spawner_id = dec_u64(d); r->spawner_location = dec_u64(d); }
  if (has & HAS_TIMER) { r->due_ms = dec_u64(d); r->timer_by = dec_u64(d); }
  r->terrain = (has & IS_TERRAIN) != 0;
  if (d->bad || r->id == 0 || r->obj == 0 || r->count == 0) return ERR_CORRUPT;
  if ((has & HAS_OWNS) && (r->owns == 0 || ID_KIND(r->owns) != ID_REAL)) return ERR_CORRUPT;
  if ((has & HAS_TIMER) && r->due_ms == 0) return ERR_CORRUPT;
  /* A stack has nothing of its own. */
  if (r->count > 1 && (r->owns || r->due_ms || r->spawner_id || r->spawned)) return ERR_CORRUPT;
  if (r->terrain && (r->count != 1 || r->owns || ID_KIND(r->id) != ID_TERRAIN)) return ERR_CORRUPT;
  if (!r->terrain && ID_KIND(r->id) != ID_REAL) return ERR_CORRUPT;
  if (!(has & HAS_MODS)) return ERR_OK;
  e = dec_table(d, &r->mods);
  for (i = 0; e == ERR_OK && r->mods && i < r->mods->count; i++) if (r->mods->e[i].key.kind != VAL_STR) e = ERR_CORRUPT;
  if (e != ERR_OK) { vtable_unref(r->mods); r->mods = NULL; }
  return e;
}

static err get_refs(dec *d, unsigned loc, int on_map, blob_ref_fn fn, void *ctx)
{
  uint32_t n = dec_u32(d), i;
  err e = ERR_OK;
  if (d->bad || n > dec_left(d) / 13) return ERR_CORRUPT; /* the smallest reference */
  for (i = 0; i < n && e == ERR_OK; i++) {
    stored_ref r;
    e = get_ref(d, &r);
    if (e != ERR_OK) return e;
    if (r.terrain && (!on_map || i > 0)) e = ERR_CORRUPT;
    if (e == ERR_OK) e = fn(ctx, loc, &r);
    vtable_unref(r.mods);
  }
  return e;
}

err blob_get_container(const void *data, size_t n, uint64_t id, uint64_t *left_ms, blob_ref_fn fn, void *ctx)
{
  dec d;
  err e = dec_init(&d, data, n, KIND_CONTAINER, DEPTH_MAX);
  if (e != ERR_OK) return e;
  if (dec_u64(&d) != id) e = ERR_CORRUPT;
  *left_ms = dec_u64(&d);
  if (e == ERR_OK) e = get_refs(&d, 0, 0, fn, ctx);
  if (e == ERR_OK && (d.bad || dec_left(&d) > 0)) e = ERR_CORRUPT;
  dec_free(&d);
  return e;
}

static err get_runs(dec *d, uint32_t *v)
{
  unsigned i = 0, n;
  while (i < CHUNK_LOCATIONS) {
    uint32_t id;
    n = dec_u16(d);
    id = dec_u32(d);
    if (d->bad || n == 0 || n > CHUNK_LOCATIONS - i) return ERR_CORRUPT;
    while (n--) v[i++] = id;
  }
  return ERR_OK;
}

err blob_get_chunk(const void *data, size_t n, int32_t cx, int32_t cy, int32_t cz, uint32_t *terrain, uint32_t *region,
                   blob_ref_fn fn, void *ctx)
{
  dec d;
  unsigned used, i;
  int last = -1;
  err e = dec_init(&d, data, n, KIND_CHUNK, DEPTH_MAX);
  if (e != ERR_OK) return e;
  if ((int32_t)dec_u32(&d) != cx || (int32_t)dec_u32(&d) != cy || (int32_t)dec_u32(&d) != cz) e = ERR_CORRUPT;
  if (e == ERR_OK) e = get_runs(&d, terrain);
  if (e == ERR_OK) e = get_runs(&d, region);
  used = dec_u16(&d);
  for (i = 0; i < used && e == ERR_OK; i++) {
    int loc = (int)dec_u16(&d);
    if (d.bad || loc <= last || loc >= CHUNK_LOCATIONS) { e = ERR_CORRUPT; break; }
    last = loc;
    e = get_refs(&d, (unsigned)loc, 1, fn, ctx);
  }
  if (e == ERR_OK && (d.bad || dec_left(&d) > 0)) e = ERR_CORRUPT;
  dec_free(&d);
  return e;
}
