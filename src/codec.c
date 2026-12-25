/* SPDX-License-Identifier: GPL-2.0-only */
#include "codec.h"

#include <string.h>

#include "random.h"

#define FORMAT 1u
static const char magic[4] = { 'M', 'U', 'D', 'B' };
#define HEAD_BYTES 12u     /* magic, format, kind, checksum */

uint32_t crc32_of(const void *p, size_t n)
{
  static const uint32_t t[16] = {
    0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4,
    0x4db26158, 0x5005713c, 0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
    0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
  };
  const unsigned char *b = p;
  uint32_t c = 0xffffffffu;
  while (n--) {
    c ^= *b++;
    c = (c >> 4) ^ t[c & 15u];
    c = (c >> 4) ^ t[c & 15u];
  }
  return ~c;
}

/* Writing ------------------------------------------------------------------ */

void enc_init(enc *e)
{
  memset(e, 0, sizeof *e);
  buf_init(&e->body, MEM_DB, 0);
}

void enc_free(enc *e)
{
  uint32_t i;
  for (i = 0; i < e->name_count; i++) str_unref(e->names[i]);
  mem_free(e->names);
  mem_free(e->slots);
  buf_free(&e->body);
  memset(e, 0, sizeof *e);
}

static int grow_names(enc *e)
{
  uint32_t cap = e->name_cap ? e->name_cap * 2 : 16, slots = cap * 2, i;
  str **names;
  uint32_t *table;
  names = mem_resize(MEM_DB, e->names, cap * sizeof *names);
  if (!names) return 0;
  e->names = names;
  table = mem_zalloc(MEM_DB, slots * sizeof *table);
  if (!table) return 0;
  for (i = 0; i < e->name_count; i++) {
    uint32_t at = (uint32_t)hash_bytes(names[i]->data, names[i]->len) & (slots - 1);
    while (table[at]) at = (at + 1) & (slots - 1);
    table[at] = i + 1;
  }
  mem_free(e->slots);
  e->slots = table;
  e->slot_count = slots;
  e->name_cap = cap;
  return 1;
}

void enc_name(enc *e, str *name)
{
  uint32_t at;
  if (e->body.failed != ERR_OK) return;
  if (name->len > 0xffffu) { e->body.failed = ERR_LIMIT; return; }
  if (e->name_count == e->name_cap && !grow_names(e)) { e->body.failed = ERR_NOMEM; return; }
  at = (uint32_t)hash_bytes(name->data, name->len) & (e->slot_count - 1);
  while (e->slots[at]) {
    const str *have = e->names[e->slots[at] - 1];
    if (str_is(have, name->data, name->len)) { buf_add_u32(&e->body, e->slots[at] - 1); return; }
    at = (at + 1) & (e->slot_count - 1);
  }
  e->names[e->name_count++] = str_ref(name);
  e->slots[at] = e->name_count;
  buf_add_u32(&e->body, e->name_count - 1);
}

void enc_value(enc *e, const value *v)
{
  uint64_t bits;
  buf_add_u8(&e->body, v->kind);
  switch (v->kind) {
    case VAL_NIL: break;
    case VAL_BOOL: buf_add_u8(&e->body, v->as.i != 0); break;
    case VAL_INT: buf_add_u64(&e->body, (uint64_t)v->as.i); break;
    case VAL_NUM: memcpy(&bits, &v->as.n, 8); buf_add_u64(&e->body, bits); break;
    case VAL_REF: buf_add_u64(&e->body, v->as.ref_id); break;
    case VAL_STR:
      buf_add_u32(&e->body, v->as.s->len);
      buf_add(&e->body, v->as.s->data, v->as.s->len);
      break;
    default: enc_table(e, v->as.t); break;
  }
}

void enc_table(enc *e, const vtable *t)
{
  uint32_t i, n = t ? t->count : 0;
  buf_add_u32(&e->body, n);
  for (i = 0; i < n; i++) {
    const value *k = &t->e[i].key;
    buf_add_u8(&e->body, k->kind);
    if (k->kind == VAL_INT) buf_add_u64(&e->body, (uint64_t)k->as.i);
    else enc_name(e, k->as.s);
    enc_value(e, &t->e[i].val);
  }
}

err enc_finish(enc *e, uint16_t kind, buffer *out)
{
  size_t start = out->len;
  uint32_t i, crc;
  if (e->body.failed != ERR_OK) return e->body.failed;
  buf_add(out, magic, 4);
  buf_add_u16(out, FORMAT);
  buf_add_u16(out, kind);
  buf_add_u32(out, 0);
  buf_add_u32(out, e->name_count);
  for (i = 0; i < e->name_count; i++) {
    buf_add_u16(out, e->names[i]->len);
    buf_add(out, e->names[i]->data, e->names[i]->len);
  }
  buf_add(out, e->body.data, e->body.len);
  if (out->failed != ERR_OK) return out->failed;
  crc = crc32_of(out->data + start + HEAD_BYTES, out->len - start - HEAD_BYTES);
  for (i = 0; i < 4; i++) out->data[start + 8 + i] = (char)(unsigned char)(crc >> (8 * i));
  return ERR_OK;
}

/* Reading ------------------------------------------------------------------ */

static const unsigned char *take(dec *d, size_t n)
{
  const unsigned char *p = d->p;
  if (d->bad || (size_t)(d->end - d->p) < n) { d->bad = 1; return NULL; }
  d->p += n;
  return p;
}

static uint64_t take_le(dec *d, unsigned bytes)
{
  const unsigned char *p = take(d, bytes);
  uint64_t v = 0;
  if (!p) return 0;
  while (bytes--) v = (v << 8) | p[bytes];
  return v;
}

unsigned dec_u8(dec *d) { return (unsigned)take_le(d, 1); }
unsigned dec_u16(dec *d) { return (unsigned)take_le(d, 2); }
uint32_t dec_u32(dec *d) { return (uint32_t)take_le(d, 4); }
uint64_t dec_u64(dec *d) { return take_le(d, 8); }
size_t dec_left(const dec *d) { return d->bad ? 0 : (size_t)(d->end - d->p); }

err dec_init(dec *d, const void *data, size_t n, uint16_t kind, unsigned depth_max)
{
  uint32_t crc, count, i;
  const unsigned char *head;
  memset(d, 0, sizeof *d);
  if (n == 0) return ERR_CORRUPT;
  d->p = data;
  d->end = d->p + n;
  d->depth_max = depth_max;
  head = take(d, 4);
  if (!head || memcmp(head, magic, 4) != 0) return ERR_CORRUPT;
  if (dec_u16(d) != FORMAT || dec_u16(d) != kind) return ERR_CORRUPT;
  crc = dec_u32(d);
  if (d->bad || crc != crc32_of(d->p, (size_t)(d->end - d->p))) return ERR_CORRUPT;
  count = dec_u32(d);
  /* Each name takes at least two bytes, so a lying count cannot cost memory. */
  if (d->bad || count > dec_left(d) / 2) return ERR_CORRUPT;
  if (count) {
    d->names = mem_zalloc(MEM_DB, count * sizeof *d->names);
    if (!d->names) return ERR_NOMEM;
  }
  for (i = 0; i < count; i++) {
    size_t len = dec_u16(d);
    const unsigned char *p = take(d, len);
    if (!p) { dec_free(d); return ERR_CORRUPT; }
    d->names[i] = str_new((const char *)p, len);
    if (!d->names[i]) { dec_free(d); return ERR_NOMEM; }
    d->name_count = i + 1;
  }
  return ERR_OK;
}

void dec_free(dec *d)
{
  uint32_t i;
  for (i = 0; i < d->name_count; i++) str_unref(d->names[i]);
  mem_free(d->names);
  d->names = NULL;
  d->name_count = 0;
}

str *dec_name(dec *d)
{
  uint32_t i = dec_u32(d);
  if (d->bad || i >= d->name_count) { d->bad = 1; return NULL; }
  return d->names[i];
}

static err read_table(dec *d, unsigned depth, vtable **out);

static err read_value(dec *d, unsigned depth, value *out)
{
  uint64_t bits;
  double num;
  unsigned kind = dec_u8(d);
  *out = val_nil();
  switch (kind) {
    case VAL_NIL: break;
    case VAL_BOOL: *out = val_bool(dec_u8(d) != 0); break;
    case VAL_INT: *out = val_int((int64_t)dec_u64(d)); break;
    case VAL_NUM: bits = dec_u64(d); memcpy(&num, &bits, 8); *out = val_num(num); break;
    case VAL_REF: *out = val_ref(dec_u64(d)); break;
    case VAL_STR: {
      size_t n = dec_u32(d);
      const unsigned char *p = take(d, n);
      str *s;
      if (!p) return ERR_CORRUPT;
      s = str_new((const char *)p, n);
      if (!s) return ERR_NOMEM;
      *out = val_str(s);
      break;
    }
    case VAL_TABLE: {
      vtable *t;
      err e = read_table(d, depth, &t);
      if (e != ERR_OK) return e;
      if (!t) { t = vtable_new(0); if (!t) return ERR_NOMEM; }
      *out = val_table(t);
      break;
    }
    default: d->bad = 1;
  }
  return d->bad ? ERR_CORRUPT : ERR_OK;
}

static err read_table(dec *d, unsigned depth, vtable **out)
{
  uint32_t n = dec_u32(d), i;
  vtable *t;
  err e = ERR_OK;
  *out = NULL;
  /* The smallest entry is a kind, a 4-byte name and a value kind. */
  if (d->bad || n > dec_left(d) / 6 || depth >= d->depth_max) { d->bad = 1; return ERR_CORRUPT; }
  if (n == 0) return ERR_OK;
  t = vtable_new(n);
  if (!t) return ERR_NOMEM;
  for (i = 0; i < n && e == ERR_OK; i++) {
    unsigned kind = dec_u8(d);
    if (kind == VAL_INT) t->e[i].key = val_int((int64_t)dec_u64(d));
    else if (kind == VAL_STR) {
      str *s = dec_name(d);
      if (s) t->e[i].key = val_str(str_ref(s)); else e = ERR_CORRUPT;
    } else e = ERR_CORRUPT;
    if (e == ERR_OK) e = read_value(d, depth + 1, &t->e[i].val);
  }
  if (e == ERR_OK && vtable_seal(t) != ERR_OK) e = ERR_CORRUPT;
  if (e != ERR_OK) {
    if (e == ERR_CORRUPT) d->bad = 1;
    vtable_unref(t);
    return e;
  }
  *out = t;
  return ERR_OK;
}

err dec_value(dec *d, value *out) { return read_value(d, 0, out); }
err dec_table(dec *d, vtable **out) { return read_table(d, 0, out); }
