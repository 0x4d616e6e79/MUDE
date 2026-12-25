/* SPDX-License-Identifier: GPL-2.0-only */
#include "value.h"

#include <stdlib.h>
#include <string.h>

#include "memory.h"
#include "random.h"

str *str_new(const char *p, size_t n)
{
  str *s;
  if (n > UINT32_MAX - 64u) return NULL;
  s = mem_alloc(MEM_WORLD, offsetof(str, data) + n + 1);
  if (!s) return NULL;
  s->refs = 1;
  s->len = (uint32_t)n;
  if (n) memcpy(s->data, p, n);
  s->data[n] = 0;
  return s;
}

str *str_ref(str *s) { s->refs++; return s; }

void str_unref(str *s)
{
  if (!s) return;
  ASSERT(s->refs > 0);
  if (--s->refs == 0) mem_free(s);
}

int str_is(const str *s, const char *p, size_t n)
{
  return s->len == n && memcmp(s->data, p, n) == 0;
}

value val_nil(void) { value v; v.kind = VAL_NIL; v.as.i = 0; return v; }
value val_bool(int b) { value v; v.kind = VAL_BOOL; v.as.i = b != 0; return v; }
value val_int(int64_t i) { value v; v.kind = VAL_INT; v.as.i = i; return v; }
value val_num(double n) { value v; v.kind = VAL_NUM; v.as.n = n; return v; }
value val_ref(uint64_t id) { value v; v.kind = VAL_REF; v.as.ref_id = id; return v; }
value val_str(str *s) { value v; v.kind = VAL_STR; v.as.i = 0; v.as.s = s; return v; }
value val_table(vtable *t) { value v; v.kind = VAL_TABLE; v.as.i = 0; v.as.t = t; return v; }

value val_retain(value v)
{
  if (v.kind == VAL_STR) (void)str_ref(v.as.s);
  else if (v.kind == VAL_TABLE) (void)vtable_ref(v.as.t);
  return v;
}

void val_release(value v)
{
  if (v.kind == VAL_STR) str_unref(v.as.s);
  else if (v.kind == VAL_TABLE) vtable_unref(v.as.t);
}

int val_same(const value *a, const value *b)
{
  if (a->kind != b->kind) return 0;
  switch (a->kind) {
    case VAL_NIL: return 1;
    case VAL_BOOL: case VAL_INT: return a->as.i == b->as.i;
    case VAL_NUM: return memcmp(&a->as.n, &b->as.n, sizeof(double)) == 0;
    case VAL_REF: return a->as.ref_id == b->as.ref_id;
    case VAL_STR: return a->as.s == b->as.s || str_is(a->as.s, b->as.s->data, b->as.s->len);
    default: return vtable_same(a->as.t, b->as.t);
  }
}

int val_equal(const value *a, const value *b)
{
  if (a->kind == VAL_INT && b->kind == VAL_NUM)
    return b->as.n >= -9223372036854775808.0 && b->as.n < 9223372036854775808.0 &&
           (int64_t)b->as.n == a->as.i && !(b->as.n < (double)(int64_t)b->as.n) &&
           !(b->as.n > (double)(int64_t)b->as.n);
  if (a->kind == VAL_NUM && b->kind == VAL_INT) return val_equal(b, a);
  if (a->kind == VAL_NUM && b->kind == VAL_NUM)
    return !(a->as.n < b->as.n) && !(a->as.n > b->as.n) &&
           (memcmp(&a->as.n, &b->as.n, sizeof(double)) == 0 ||
            (a->as.n <= b->as.n && a->as.n >= b->as.n));
  return val_same(a, b);
}

void val_measure(const value *v, size_t *bytes, unsigned *depth)
{
  size_t n = 1;
  unsigned d = 0;
  switch (v->kind) {
    case VAL_NIL: case VAL_BOOL: break;
    case VAL_STR: n += 4u + v->as.s->len; break;
    case VAL_TABLE: {
      uint32_t i;
      n += 4;
      for (i = 0; i < v->as.t->count; i++) {
        size_t kb, vb;
        unsigned kd, vd;
        val_measure(&v->as.t->e[i].key, &kb, &kd);
        val_measure(&v->as.t->e[i].val, &vb, &vd);
        n += kb + vb;
        if (vd > d) d = vd;
      }
      d++;
      break;
    }
    default: n += 8; break;
  }
  *bytes = n;
  *depth = d;
}

/* Tables ------------------------------------------------------------------- */

static uint64_t hash_of(const value *v)
{
  uint64_t h[2];
  h[0] = v->kind;
  h[1] = 0;
  switch (v->kind) {
    case VAL_NIL: break;
    case VAL_STR: h[1] = hash_bytes(v->as.s->data, v->as.s->len); break;
    case VAL_TABLE: h[1] = v->as.t ? v->as.t->hash : 0; break;
    case VAL_NUM: memcpy(&h[1], &v->as.n, sizeof h[1]); break;
    case VAL_REF: h[1] = v->as.ref_id; break;
    default: h[1] = (uint64_t)v->as.i; break;
  }
  return hash_bytes(h, sizeof h);
}

/* The hash of a table is the sum of these, so changing one key needs no more
 * than taking one out and adding another. */
static uint64_t entry_hash(const value *key, const value *val)
{
  uint64_t h[2];
  h[0] = hash_of(key);
  h[1] = hash_of(val);
  return hash_bytes(h, sizeof h);
}

vtable *vtable_new(size_t count)
{
  vtable *t;
  size_t i;
  if (count > 0x1000000u) return NULL;
  t = mem_zalloc(MEM_WORLD, offsetof(vtable, e) + count * sizeof(ventry));
  if (!t) return NULL;
  t->refs = 1;
  t->count = (uint32_t)count;
  for (i = 0; i < count; i++) t->e[i].key = t->e[i].val = val_nil();
  return t;
}

vtable *vtable_ref(vtable *t) { if (t) t->refs++; return t; }

void vtable_unref(vtable *t)
{
  uint32_t i;
  if (!t) return;
  ASSERT(t->refs > 0);
  if (--t->refs > 0) return;
  for (i = 0; i < t->count; i++) {
    val_release(t->e[i].key);
    val_release(t->e[i].val);
  }
  mem_free(t);
}

static int bytes_order(const char *a, size_t an, const char *b, size_t bn)
{
  size_t n = an < bn ? an : bn;
  int c = n ? memcmp(a, b, n) : 0;
  if (c) return c;
  return an < bn ? -1 : an > bn;
}

static int key_order(const value *a, const value *b)
{
  if (a->kind != b->kind) return a->kind == VAL_INT ? -1 : 1;
  if (a->kind == VAL_INT) return a->as.i < b->as.i ? -1 : a->as.i > b->as.i;
  return bytes_order(a->as.s->data, a->as.s->len, b->as.s->data, b->as.s->len);
}

static int entry_order(const void *a, const void *b)
{
  return key_order(&((const ventry *)a)->key, &((const ventry *)b)->key);
}

err vtable_seal(vtable *t)
{
  uint32_t i, n = 0;
  int sorted = 1;
  t->hash = 0;
  for (i = 0; i < t->count; i++) {   /* drop what was never filled */
    if (t->e[i].val.kind == VAL_NIL || t->e[i].key.kind == VAL_NIL) {
      val_release(t->e[i].key);
      val_release(t->e[i].val);
      t->e[i].key = t->e[i].val = val_nil();
      continue;
    }
    ASSERT(t->e[i].key.kind == VAL_INT || t->e[i].key.kind == VAL_STR);
    if (n != i) {
      t->e[n] = t->e[i];
      t->e[i].key = t->e[i].val = val_nil();
    }
    if (n > 0 && key_order(&t->e[n - 1].key, &t->e[n].key) >= 0) sorted = 0;
    t->hash += entry_hash(&t->e[n].key, &t->e[n].val);
    n++;
  }
  t->count = n;
  if (sorted) return ERR_OK;
  qsort(t->e, n, sizeof t->e[0], entry_order);
  for (i = 1; i < n; i++)
    if (key_order(&t->e[i - 1].key, &t->e[i].key) == 0) return ERR_EXISTS;
  return ERR_OK;
}

/* The place of the key, or where it would go. */
static uint32_t search(const vtable *t, const char *key, size_t n, int *found)
{
  uint32_t lo = 0, hi = t->count;
  *found = 0;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    const value *k = &t->e[mid].key;
    int c = k->kind == VAL_INT ? -1 : bytes_order(k->as.s->data, k->as.s->len, key, n);
    if (c == 0) { *found = 1; return mid; }
    if (c < 0) lo = mid + 1; else hi = mid;
  }
  return lo;
}

const value *vtable_get(const vtable *t, const char *key, size_t n)
{
  int found;
  uint32_t at;
  if (!t) return NULL;
  at = search(t, key, n, &found);
  return found ? &t->e[at].val : NULL;
}

const value *vtable_geti(const vtable *t, int64_t key)
{
  uint32_t lo = 0, hi;
  if (!t) return NULL;
  hi = t->count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    const value *k = &t->e[mid].key;
    if (k->kind != VAL_INT || k->as.i > key) hi = mid;
    else if (k->as.i < key) lo = mid + 1;
    else return &t->e[mid].val;
  }
  return NULL;
}

err vtable_with(const vtable *t, str *key, const value *val, vtable **out)
{
  uint32_t old = t ? t->count : 0, at = 0, i, n = 0;
  int found = 0, remove = val->kind == VAL_NIL;
  vtable *r;
  *out = NULL;
  if (t) at = search(t, key->data, key->len, &found);
  if (remove && old == (found ? 1u : 0u)) return ERR_OK;
  r = vtable_new((size_t)old + (remove || found ? 0u : 1u) - (remove && found ? 1u : 0u));
  if (!r) return ERR_NOMEM;
  for (i = 0; i <= old; i++) {
    if (i == at && !remove) {
      r->e[n].key = val_str(str_ref(key));
      r->e[n].val = val_retain(*val);
      n++;
    }
    if (i == old || (found && i == at)) continue;
    r->e[n].key = val_retain(t->e[i].key);
    r->e[n].val = val_retain(t->e[i].val);
    n++;
  }
  ASSERT(n == r->count);
  r->hash = t ? t->hash : 0;
  if (found) r->hash -= entry_hash(&t->e[at].key, &t->e[at].val);
  if (!remove) r->hash += entry_hash(&r->e[at].key, &r->e[at].val);
  *out = r;
  return ERR_OK;
}

int vtable_same(const vtable *a, const vtable *b)
{
  uint32_t i, an = a ? a->count : 0, bn = b ? b->count : 0;
  if (a == b) return 1;
  if (an != bn || (an && a->hash != b->hash)) return 0;
  for (i = 0; i < an; i++)
    if (!val_same(&a->e[i].key, &b->e[i].key) || !val_same(&a->e[i].val, &b->e[i].val)) return 0;
  return 1;
}
