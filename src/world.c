/* SPDX-License-Identifier: GPL-2.0-only */
/* Making, ending, finding and checking the world. */
#include "world.h"

#include <stdio.h>
#include <string.h>

#include "random.h"

err world_init(world *w, const config *cfg)
{
  static const char *const built_in[] = { "create", "delete", "enter", "leave", "update", "timer" };
  size_t i;
  err e;
  memset(w, 0, sizeof *w);
  w->cfg = cfg;
  w->next_id = FIRST_FREE_ID;
  w->next_object = WORLD_DATA_OBJECT + 1;
  w->now_ms = 1;
  w->mask_epoch = 1;
  link_init(&w->all_pcs);
  link_init(&w->touched);
  link_init(&w->dirty_containers);
  link_init(&w->dirty_chunks);
  link_init(&w->dirty_objects);
  link_init(&w->dirty_pcs);
  link_init(&w->dead);
  e = undo_init(&w->log, w);
  if (e == ERR_OK) e = idmap_init(&w->refs, MEM_WORLD);
  if (e == ERR_OK) e = idmap_init(&w->containers, MEM_WORLD);
  if (e == ERR_OK) e = idmap_init(&w->chunks, MEM_WORLD);
  if (e == ERR_OK) e = idmap_init(&w->objects, MEM_WORLD);
  if (e == ERR_OK) e = idmap_init(&w->pcs, MEM_WORLD);
  for (i = 0; i < ARRAY_LEN(built_in) && e == ERR_OK; i++) {
    uint32_t n;
    e = activity_add(w, built_in[i], strlen(built_in[i]), &n);
    ASSERT(e != ERR_OK || n == i + 1);
  }
  if (e != ERR_OK) world_free(w);
  return e;
}

int world_tired(world *w, size_t units) { return w->tired && w->tired(w->script, units); }

/* world.data: one reference in a container of its own, always there. */
err world_make_data(world *w)
{
  object *o = object_by_id(w, WORLD_DATA_OBJECT);
  container *c = world_container(w, WORLD_DATA_CONTAINER);
  ref r, *made;
  err e = ERR_OK;
  if (!o) e = object_add(w, WORLD_DATA_OBJECT, WORLD_DATA_NAME, sizeof WORLD_DATA_NAME - 1, &o);
  if (e != ERR_OK) return e;
  if (!o->has_def) { object_def d; memset(&d, 0, sizeof d); object_define(w, o, &d); }
  if (world_ref(w, WORLD_DATA_REF)) return ERR_OK;
  if (!c) {
    c = mem_zalloc(MEM_WORLD, sizeof *c);
    if (!c) return ERR_NOMEM;
    c->by_id.id = WORLD_DATA_CONTAINER;
    c->kind = CONT_LOCATION;
    c->mask_epoch = w->mask_epoch;
    idmap_add(&w->containers, &c->by_id);
  }
  memset(&r, 0, sizeof r);
  r.by_id.id = WORLD_DATA_REF;
  r.obj = o;
  r.count = 1;
  e = ref_restore(w, c, &r, &made);
  /* One that could not be read is still counted, and stays as it is on disk. */
  if (e == ERR_OK && !c->broken) { o->ref_total++; container_dirty(w, c); object_dirty(w, o); }
  return e;
}

/* The players belong to the layer above, which must take them out first. */
void world_free(world *w)
{
  idnode *n, *next;
  size_t i;
  facts_clear(w);
  mem_free(w->facts);
  if (w->log.first) undo_free(&w->log);
  for (n = idmap_next(&w->chunks, NULL); n; n = next) {
    next = idmap_next(&w->chunks, n);
    chunk_discard(w, (chunk *)(void *)n);
  }
  /* What is left is on no map; begin with the outermost ones. */
  for (;;) {
    container *top = NULL;
    for (n = idmap_next(&w->containers, NULL); n && !top; n = idmap_next(&w->containers, n))
      if (!((container *)(void *)n)->owner) top = (container *)(void *)n;
    if (!top) break;
    container_discard(w, top);
  }
  while (w->dead.next && !link_empty(&w->dead)) {
    container *c = LINK_OWNER(container, dirty, w->dead.next);
    link_remove(&c->dirty);
    mem_free(c);
  }
  for (n = idmap_next(&w->objects, NULL); n; n = next) {
    object *o = (object *)(void *)n;
    next = idmap_next(&w->objects, n);
    idmap_remove(&w->objects, n);
    link_remove(&o->dirty);
    object_def_free(&o->def);
    str_unref(o->name);
    mem_free(o);
  }
  for (i = 0; i < ARRAY_LEN(w->tags); i++) str_unref(w->tags[i]);
  for (i = 1; i < w->activity_count; i++) str_unref(w->activities[i]);
  mem_free(w->activities);
  idmap_free(&w->refs);
  idmap_free(&w->containers);
  idmap_free(&w->chunks);
  idmap_free(&w->objects);
  idmap_free(&w->pcs);
  memset(w, 0, sizeof *w);
}

ref *world_ref(const world *w, uint64_t id) { return (ref *)(void *)idmap_find(&w->refs, id); }
container *world_container(const world *w, uint64_t id) { return (container *)(void *)idmap_find(&w->containers, id); }
pc *world_pc(const world *w, uint64_t char_id) { return (pc *)(void *)idmap_find(&w->pcs, char_id); }

static int same_letters(const char *a, const char *b, size_t n)
{
  size_t i;
  for (i = 0; i < n; i++) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
    if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
    if (x != y) return 0;
  }
  return 1;
}

pc *world_find_pc(const world *w, const char *name, size_t n)
{
  link *l;
  for (l = w->all_pcs.next; l != &w->all_pcs; l = l->next) {
    pc *p = LINK_OWNER(pc, all, l);
    if (p->name->len == n && same_letters(p->name->data, name, n)) return p;
  }
  return NULL;
}

err world_view(world *w, uint64_t id, view *out)
{
  chunk *c;
  unsigned i;
  err e;
  memset(out, 0, sizeof *out);
  out->id = id;
  out->r = world_ref(w, id);
  if (out->r) {
    out->obj = out->r->obj;
    if (out->r->terrain) out->at = location_of_id(id);
    return ERR_OK;
  }
  if (ID_KIND(id) != ID_TERRAIN && ID_KIND(id) != ID_REGION) return ERR_NOT_FOUND;
  out->at = location_of_id(id);
  e = chunk_get(w, &out->at, &c);
  if (e != ERR_OK) return e;
  i = chunk_index(&out->at);
  out->obj = ID_KIND(id) == ID_TERRAIN ? location_terrain(w, c, i) : location_region(w, c, i);
  return out->obj ? ERR_OK : ERR_NOT_FOUND;
}

/* Checking ----------------------------------------------------------------- */

typedef struct tally { const world *w; char *out; size_t cap; size_t refs, containers, timers; int ok, away; } tally;

static void wrong(tally *t, const char *what, uint64_t id)
{
  if (t->ok) (void)snprintf(t->out, t->cap, "%s (ID %lu)", what, UL(id));
  t->ok = 0;
}

static void check_container(tally *t, const container *c, unsigned deep)
{
  const world *w = t->w;
  const ref *r, *prev = NULL;
  uint32_t n = 0;
  t->containers++;
  if (deep > 64) { wrong(t, "containers nest without end", c->by_id.id); return; }
  if (world_container(w, c->by_id.id) != c) wrong(t, "a container is not in the table", c->by_id.id);
  if (c->gone) wrong(t, "a deleted container is still in use", c->by_id.id);
  if (c->touched.next) wrong(t, "a container was not tidied", c->by_id.id);
  if (c->terrain) {
    t->refs++;
    if (c->terrain->due_ms) t->timers++;
    if (!c->home || c->terrain->in != c || c->terrain->obj->by_id.id != c->home->terrain[c->loc])
      wrong(t, "a stored terrain does not match its location", c->by_id.id);
  }
  for (r = c->first; r; r = r->next) {
    n++;
    t->refs++;
    if (r->in != c || r->prev != prev) { wrong(t, "a container's list is broken", r->by_id.id); return; }
    if (world_ref(w, r->by_id.id) != r) wrong(t, "a copy is not in the table", r->by_id.id);
    if (r->count == 0) wrong(t, "an empty stack", r->by_id.id);
    if (r->count > 1 && (r->owns || r->due_ms || r->spawner_id)) wrong(t, "a stack has something of its own", r->by_id.id);
    if ((r->due_ms != 0 && !t->away) != (r->in_heap != 0)) wrong(t, "a timer is not waiting", r->by_id.id);
    if (r->in_heap) t->timers++;
    if (object_by_id(w, (uint32_t)r->obj->by_id.id) != r->obj) wrong(t, "a copy of an unknown object", r->by_id.id);
    if (c->mask_epoch == w->mask_epoch) {
      if (r->obj->def.tags & ~c->tag_mask) wrong(t, "a tag mask misses something", c->by_id.id);
      if (r->obj->activity_mask & ~c->activity_mask) wrong(t, "an activity mask misses something", c->by_id.id);
    }
    if (r->owns) {
      if (r->owns->owner != r) wrong(t, "a container has another owner", r->by_id.id);
      check_container(t, r->owns, deep + 1);
    }
    prev = r;
  }
  if (c->last != prev || c->refs != n) wrong(t, "a container's count is wrong", c->by_id.id);
}

static size_t check_heap(tally *t, const ref *r, const ref *parent)
{
  size_t n = 0;
  for (; r; r = r->heap_next) {
    n++;
    if (!r->in_heap || r->due_ms == 0) wrong(t, "a stray timer", r->by_id.id);
    if (parent && parent->due_ms > r->due_ms) wrong(t, "timers are out of order", r->by_id.id);
    n += check_heap(t, r->heap_child, r);
  }
  return n;
}

int world_check(const world *w, char *problem, size_t cap)
{
  tally t;
  const idnode *n;
  const link *l;
  memset(&t, 0, sizeof t);
  t.w = w;
  t.out = problem;
  t.cap = cap;
  t.ok = 1;
  if (cap) problem[0] = 0;
  if (w->log.depth || w->log.count) wrong(&t, "an undo mark is still open", 0);
  if (w->fact_count > w->fact_first) wrong(&t, "facts are still waiting", 0);
  for (n = idmap_next(&w->containers, NULL); n; n = idmap_next(&w->containers, n)) {
    const container *c = (const container *)(const void *)n;
    if (c->home && c->home->at[c->loc] != c) wrong(&t, "a location is not in its chunk", c->by_id.id);
    if (c->home && c->owner) wrong(&t, "a location has an owner", c->by_id.id);
    t.away = c->player && c->player->gone;
    if (!c->owner) check_container(&t, c, 0);
  }
  if (t.ok && t.containers != w->containers.count) wrong(&t, "a container cannot be reached", 0);
  if (t.ok && t.refs != w->refs.count) wrong(&t, "a copy is in no container", 0);
  for (n = idmap_next(&w->chunks, NULL); n; n = idmap_next(&w->chunks, n)) {
    const chunk *c = (const chunk *)(const void *)n;
    uint64_t refs = 0;
    unsigned i;
    for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->at[i]) refs += c->at[i]->refs;
    if (t.ok && refs != c->refs) wrong(&t, "a chunk's count is wrong", c->by_id.id);
  }
  if (t.ok && check_heap(&t, w->timers, NULL) != t.timers) wrong(&t, "timers were lost", 0);
  for (l = w->all_pcs.next; l != &w->all_pcs; l = l->next) {
    const pc *p = LINK_OWNER(const pc, all, l), *q;
    if (p->gone || !p->home || world_pc(w, p->by_id.id) != p || p->body->player != p) { wrong(&t, "a player is not in place", p->by_id.id); break; }
    for (q = p->home->pcs; q && q != p; q = q->next) { }
    if (!q || chunk_loaded(w, &p->at) != p->home) wrong(&t, "a player is not in their chunk", p->by_id.id);
  }
  return t.ok;
}
