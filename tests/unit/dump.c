/* SPDX-License-Identifier: GPL-2.0-only */
#include "dump.h"

#include <stdlib.h>

#include "test.h"

static void dump_text(buffer *out, const str *s)
{
  uint32_t i;
  buf_add_c(out, '\'');
  for (i = 0; i < s->len; i++) {
    unsigned char c = (unsigned char)s->data[i];
    if (c < 32 || c > 126) buf_addf(out, "\\%03u", (unsigned)c); else buf_add_c(out, (char)c);
  }
  buf_add_c(out, '\'');
}

static void dump_table(buffer *out, const vtable *t);

static void dump_value(buffer *out, const value *v)
{
  switch (v->kind) {
    case VAL_BOOL: buf_add_z(out, v->as.i ? "true" : "false"); break;
    case VAL_INT: buf_addf(out, "%ld", (long)v->as.i); break;
    case VAL_NUM: buf_addf(out, "%.17gf", v->as.n); break;
    case VAL_STR: dump_text(out, v->as.s); break;
    case VAL_REF: buf_addf(out, "ref %lu", UL(v->as.ref_id)); break;
    case VAL_TABLE: dump_table(out, v->as.t); break;
    default: buf_add_z(out, "nil"); break;
  }
}

static void dump_table(buffer *out, const vtable *t)
{
  uint32_t i;
  buf_add_z(out, "{");
  for (i = 0; t && i < t->count; i++) {
    buf_add_c(out, ' ');
    dump_value(out, &t->e[i].key);
    buf_add_c(out, '=');
    dump_value(out, &t->e[i].val);
  }
  buf_add_z(out, " }");
}

static void dump_container(buffer *out, const container *c)
{
  const ref *r;
  buf_addf(out, "container %lu kind %d owner %lu broken %d:", UL(c->by_id.id), c->kind, c->owner ? UL(c->owner->by_id.id) : 0, c->broken);
  for (r = c->first; r; r = r->next) buf_addf(out, " %lu", UL(r->by_id.id));
  buf_add_c(out, '\n');
}

static void dump_ref(buffer *out, const ref *r, int all)
{
  buf_addf(out, "ref %lu %.*s x%lu in %lu owns %lu spawned %lu by %lu at %lu ", UL(r->by_id.id), (int)r->obj->name->len, r->obj->name->data, UL(r->count),
           r->in ? UL(r->in->by_id.id) : 0, r->owns ? UL(r->owns->by_id.id) : 0, UL(r->spawned), UL(r->spawner_id), UL(r->spawner_location));
  if (all) buf_addf(out, "due %lu for %lu ", UL(r->due_ms), UL(r->timer_by));
  dump_table(out, r->mods);
  buf_add_c(out, '\n');
}

static int by_place(const void *a, const void *b)
{
  const chunk *p = *(const chunk *const *)a, *q = *(const chunk *const *)b;
  if (p->cz != q->cz) return p->cz < q->cz ? -1 : 1;
  if (p->cy != q->cy) return p->cy < q->cy ? -1 : 1;
  return p->cx < q->cx ? -1 : p->cx > q->cx;
}

static int by_text(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void dump_chunk(buffer *out, const chunk *c)
{
  unsigned i;
  if (c->broken) buf_addf(out, "chunk %d %d %d is broken\n", c->cx, c->cy, c->cz);        /* an empty one says nothing: it was only looked at */
  for (i = 0; i < CHUNK_LOCATIONS; i++) {
    const container *at = c->at[i];
    location p = chunk_location(c, i);
    if (!c->terrain[i] && !c->region[i] && !(at && at->refs)) continue;
    buf_addf(out, "location %d %d %d terrain %lu region %lu ", p.x, p.y, p.z, UL(c->terrain[i]), UL(c->region[i]));
    if (at && at->terrain && at->terrain->mods) dump_table(out, at->terrain->mods);
    if (at && at->refs) dump_container(out, at); else buf_add_c(out, '\n');
  }
}

void world_dump(const world *w, int all, buffer *out)
{
  const idnode *n;
  const link *l;
  const chunk **chunks;
  char *names[16];
  size_t count = 0, i;
  uint64_t id;
  for (id = 1; id < w->next_object; id++) {
    const object *o = object_by_id(w, (uint32_t)id);
    if (!o) continue;
    buf_addf(out, "object %lu %.*s total %lu def %d ", UL(id), (int)o->name->len, o->name->data, UL(o->ref_total), o->has_def);
    if (all) dump_table(out, o->def.base);
    buf_add_c(out, '\n');
  }
  for (id = 1; id < w->next_id; id++) {
    const ref *r = world_ref(w, id);
    const container *c = world_container(w, id);
    if (r) dump_ref(out, r, all);
    if (c) dump_container(out, c);
  }
  chunks = malloc((w->chunks.count + 1) * sizeof *chunks);
  CHECK(chunks != NULL);
  for (n = idmap_next(&w->chunks, NULL); n; n = idmap_next(&w->chunks, n)) chunks[count++] = (const chunk *)(const void *)n;
  qsort(chunks, count, sizeof *chunks, by_place);
  for (i = 0; i < count; i++) dump_chunk(out, chunks[i]);
  free(chunks);
  for (count = 0, l = w->all_pcs.next; l != &w->all_pcs && count < ARRAY_LEN(names); l = l->next) {      /* in the order of their names */
    const pc *p = LINK_OWNER(const pc, all, l);
    char *line = malloc(120);
    CHECK(line != NULL);
    (void)snprintf(line, 120, "player %.*s at %d %d %d body %lu\n", (int)p->name->len, p->name->data, p->at.x, p->at.y, p->at.z, UL(p->body->by_id.id));
    names[count++] = line;
  }
  qsort(names, count, sizeof names[0], by_text);
  for (i = 0; i < count; i++) { buf_add_z(out, names[i]); free(names[i]); }
  CHECK_OK(buf_err(out));
}

static size_t line_at(const buffer *b, size_t i, size_t *n)
{
  const char *end = memchr(b->data + i, '\n', b->len - i);
  *n = end ? (size_t)(end - b->data) - i : b->len - i;
  return i + *n + 1;
}

int same_dump(const buffer *a, const buffer *b)
{
  size_t i = 0, k = 0, n, m;
  int shown = 0;
  if (a->len == b->len && (a->len == 0 || memcmp(a->data, b->data, a->len) == 0)) return 1;
  while (i < a->len && k < b->len && shown < 6) {
    size_t next_i = line_at(a, i, &n), next_k = line_at(b, k, &m);
    if (n != m || memcmp(a->data + i, b->data + k, n) != 0) {
      fprintf(stderr, "  before: %.*s\n  after:  %.*s\n", (int)(n < 600 ? n : 600), a->data + i, (int)(m < 600 ? m : 600), b->data + k);
      shown++;
    }
    i = next_i;
    k = next_k;
  }
  if (!shown) fprintf(stderr, "  %lu bytes became %lu\n", UL(a->len), UL(b->len));
  return 0;
}
