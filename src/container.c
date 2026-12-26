/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * References and the containers they are in. Each function checks first, then
 * pushes undo, then changes; after the first change nothing can fail except
 * through another undo record, and then the caller rolls back.
 */
#include "world.h"

#include <string.h>

/* Values ------------------------------------------------------------------- */

const value *ref_get(const ref *r, const char *key, size_t n)
{
  const value *v = vtable_get(r->mods, key, n);
  return v ? v : vtable_get(r->obj->def.base, key, n);
}

const value *view_get(const view *v, const char *key, size_t n)
{
  return v->r ? ref_get(v->r, key, n) : vtable_get(v->obj->def.base, key, n);
}

int value_truth(const value *v) { return v && v->kind != VAL_NIL && !(v->kind == VAL_BOOL && v->as.i == 0); }

err value_allowed(const world *w, const value *v)
{
  size_t bytes;
  unsigned depth;
  val_measure(v, &bytes, &depth);
  if (bytes > (size_t)w->cfg->v[CFG_VALUE_BYTES_MAX]) return ERR_LIMIT;
  return depth > (unsigned)w->cfg->v[CFG_VALUE_DEPTH_MAX] ? ERR_DEPTH : ERR_OK;
}

err mods_allowed(const world *w, const vtable *mods)
{
  uint32_t i;
  if (!mods) return ERR_OK;
  if (mods->count > (uint32_t)w->cfg->v[CFG_OBJ_MODS_MAX]) return ERR_LIMIT;
  for (i = 0; i < mods->count; i++) {
    err e = mods->e[i].key.kind != VAL_STR ? ERR_ARG :
            mods->e[i].key.as.s->len > VALUE_NAME_MAX ? ERR_LIMIT : value_allowed(w, &mods->e[i].val);
    if (e != ERR_OK) return e;
  }
  return ERR_OK;
}

/* Looking up and around ---------------------------------------------------- */

const container *container_root(const container *c)
{
  while (c->owner) c = c->owner->in;
  return c;
}

int container_where(const container *c, location *out)
{
  c = container_root(c);
  if (c->player) { *out = c->player->at; return !c->player->gone; }
  if (!c->home) return 0;
  *out = chunk_location(c->home, c->loc);
  return 1;
}

ref *container_ref(const container *c, uint64_t id)
{
  ref *r;
  for (r = c->first; r; r = r->next) if (r->by_id.id == id) return r;
  return NULL;
}


static uint8_t may_block(const ref *r)
{
  uint8_t b = r->obj->blocks;
  if (r->mods) {
    if (vtable_get(r->mods, "blocks_move", 11)) b = (uint8_t)(b | BLOCKS_MOVE);
    if (vtable_get(r->mods, "blocks_actions", 14)) b = (uint8_t)(b | BLOCKS_ACTIONS);
  }
  return b;
}

static void mask_in(container *c, const ref *r)
{
  c->tag_mask |= r->obj->def.tags;
  c->activity_mask |= r->obj->activity_mask;
  c->blocks = (uint8_t)(c->blocks | may_block(r));
}

void container_masks(world *w, container *c)
{
  const ref *r;
  if (c->mask_epoch == w->mask_epoch) return;
  c->mask_epoch = w->mask_epoch;
  c->tag_mask = c->activity_mask = 0;
  c->blocks = 0;
  for (r = c->first; r; r = r->next) mask_in(c, r);
}

/* Containers inside containers below c, c itself being 1. */
static unsigned height(const container *c)
{
  const ref *r;
  unsigned most = 0;
  for (r = c->first; r; r = r->next) if (r->owns) { unsigned h = height(r->owns); if (h > most) most = h; }
  return most + 1;
}

static unsigned level(const container *c)
{
  unsigned n = 0;
  while (c->owner) { c = c->owner->in; n++; }
  return n;
}

/* Marks -------------------------------------------------------------------- */

void container_dirty(world *w, container *c)
{
  if (c->home) chunk_dirty(w, c->home);
  else if (!c->gone && !c->broken) link_add(&w->dirty_containers, &c->dirty);
}

static void touch(world *w, container *c) { link_add(&w->touched, &c->touched); }

/* The copy may now be like another one beside it. */
static void changed(world *w, ref *r)
{
  r->fresh = 1;
  container_dirty(w, r->in);
  touch(w, r->in);
}

/* Linking ------------------------------------------------------------------ */

static void put_in(world *w, container *c, ref *r, ref *after, int at_end)
{
  if (at_end) after = c->last;
  r->in = c;
  r->prev = after;
  r->next = after ? after->next : c->first;
  if (r->prev) r->prev->next = r; else c->first = r;
  if (r->next) r->next->prev = r; else c->last = r;
  c->refs++;
  if (c->home) c->home->refs++;
  if (c->mask_epoch == w->mask_epoch) mask_in(c, r);
}

static void take_out(ref *r)
{
  container *c = r->in;
  if (r->terrain) { c->terrain = NULL; r->in = NULL; return; }
  if (r->prev) r->prev->next = r->next; else c->first = r->next;
  if (r->next) r->next->prev = r->prev; else c->last = r->prev;
  r->in = NULL;
  r->prev = r->next = NULL;
  c->refs--;
  if (c->home) c->home->refs--;
}

static void free_ref(ref *r)
{
  vtable_unref(r->mods);
  mem_free(r);
}

static void free_container(container *c)
{
  link_remove(&c->dirty);
  link_remove(&c->touched);
  mem_free(c);
}

/* Undo records ------------------------------------------------------------- */

typedef struct undo_ref { ref *r; container *in; ref *prev; } undo_ref;
typedef struct undo_cont { container *c; ref *owner; } undo_cont;
typedef struct undo_mods { ref *r; vtable *old; } undo_mods;
typedef struct undo_count { ref *r; uint32_t old; } undo_count;
typedef struct undo_spawn { ref *r; uint32_t spawned; uint64_t by, loc; } undo_spawn;
typedef struct undo_timer { ref *r; uint64_t due, by; } undo_timer;
typedef struct undo_owner { container *c; ref *old; } undo_owner;

static void made_ref_back(void *ctx, void *payload)
{
  world *w = ctx;
  ref *r = ((undo_ref *)payload)->r;
  if (r->in_heap) timer_remove(w, r);
  take_out(r);
  idmap_remove(&w->refs, &r->by_id);
  r->obj->ref_total -= r->terrain ? 0 : r->count;
  free_ref(r);
}

static void deleted_ref_back(void *ctx, void *payload)
{
  world *w = ctx;
  undo_ref *u = payload;
  if (u->r->terrain) { u->r->in = u->in; u->in->terrain = u->r; }
  else { put_in(w, u->in, u->r, u->prev, 0); u->r->obj->ref_total += u->r->count; }
  idmap_add(&w->refs, &u->r->by_id);
  if (u->r->due_ms) timer_add(w, u->r);
}

static void deleted_ref_done(void *ctx, void *payload) { (void)ctx; free_ref(((undo_ref *)payload)->r); }

static void moved_ref_back(void *ctx, void *payload)
{
  undo_ref *u = payload;
  take_out(u->r);
  put_in(ctx, u->in, u->r, u->prev, 0);
}

static void made_cont_back(void *ctx, void *payload)
{
  world *w = ctx;
  undo_cont *u = payload;
  if (u->c->owner) u->c->owner->owns = NULL;
  idmap_remove(&w->containers, &u->c->by_id);
  free_container(u->c);
}

static void deleted_cont_back(void *ctx, void *payload)
{
  world *w = ctx;
  undo_cont *u = payload;
  u->c->gone = 0;
  u->c->owner = u->owner;
  if (u->owner) u->owner->owns = u->c;
  idmap_add(&w->containers, &u->c->by_id);
  link_add(&w->dirty_containers, &u->c->dirty);
}

static void deleted_cont_done(void *ctx, void *payload)
{
  world *w = ctx;
  container *c = ((undo_cont *)payload)->c;
  if (!c->stored) { free_container(c); return; }
  link_remove(&c->touched);
  link_remove(&c->dirty);
  link_add(&w->dead, &c->dirty);         /* its row goes with the next batch */
}

static void mods_back(void *ctx, void *payload)
{
  undo_mods *u = payload;
  (void)ctx;
  vtable_unref(u->r->mods);
  u->r->mods = u->old;
}

static void mods_done(void *ctx, void *payload) { (void)ctx; vtable_unref(((undo_mods *)payload)->old); }

static void count_back(void *ctx, void *payload)
{
  undo_count *u = payload;
  (void)ctx;
  u->r->obj->ref_total += u->old;
  u->r->obj->ref_total -= u->r->count;
  u->r->count = u->old;
}

static void spawn_back(void *ctx, void *payload)
{
  undo_spawn *u = payload;
  (void)ctx;
  u->r->spawned = u->spawned;
  u->r->spawner_id = u->by;
  u->r->spawner_location = u->loc;
}

static void timer_back(void *ctx, void *payload)
{
  undo_timer *u = payload;
  if (u->r->in_heap) timer_remove(ctx, u->r);
  u->r->due_ms = u->due;
  u->r->timer_by = u->by;
  if (u->due) timer_add(ctx, u->r);
}

static void owner_back(void *ctx, void *payload)
{
  undo_owner *u = payload;
  (void)ctx;
  if (u->c->owner) u->c->owner->owns = NULL;
  u->c->owner = u->old;
  if (u->old) u->old->owns = u->c;
}

/* Small steps, each with its undo ------------------------------------------ */

static err set_count(world *w, ref *r, uint32_t count)
{
  static const undo_ops ops = { count_back, NULL };
  undo_count *u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->r = r;
  u->old = r->count;
  r->obj->ref_total -= r->count;
  r->obj->ref_total += count;
  r->count = count;
  object_dirty(w, r->obj);
  container_dirty(w, r->in);
  return ERR_OK;
}

static err set_spawn(world *w, ref *r, uint32_t spawned, uint64_t by, uint64_t loc)
{
  static const undo_ops ops = { spawn_back, NULL };
  undo_spawn *u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->r = r;
  u->spawned = r->spawned;
  u->by = r->spawner_id;
  u->loc = r->spawner_location;
  r->spawned = spawned;
  r->spawner_id = by;
  r->spawner_location = loc;
  if (r->in) changed(w, r);
  return ERR_OK;
}

/* The last part of the world's memory is for those who enter and for places that
 * load. Whoever fills the world with things does not keep the others out. */
static int crowded(void)
{
  uint64_t limit = mem_limit(MEM_WORLD);
  return limit && mem_used(MEM_WORLD) > limit - limit / 16;
}

/* Whether one more has no room in a container or in the chunk around it. */
static int packed(const world *w, const container *from, const container *to)
{
  if (to->refs >= (uint32_t)w->cfg->v[CFG_OBJ_REFS_MAX]) return 1;
  return to->home && !(from && from->home == to->home) && to->home->refs >= (uint32_t)w->cfg->v[CFG_OBJ_CHUNK_MAX];
}

/* A copy with nothing in it yet. It is counted in the object's total. */
static err make_ref(world *w, container *in, object *o, vtable *mods, uint32_t count, ref *after, int at_end, ref **out)
{
  static const undo_ops ops = { made_ref_back, NULL };
  undo_ref *u;
  ref *r;
  if (packed(w, NULL, in)) return ERR_FULL;
  if (crowded()) return ERR_NOMEM;
  r = mem_zalloc(MEM_WORLD, sizeof *r);
  if (!r) return ERR_NOMEM;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) { mem_free(r); return ERR_NOMEM; }
  u->r = r;
  r->by_id.id = w->next_id++;
  r->obj = o;
  r->count = count;
  r->mods = vtable_ref(mods);
  r->fresh = 1;
  idmap_add(&w->refs, &r->by_id);
  o->ref_total += count;
  put_in(w, in, r, after, at_end);
  object_dirty(w, o);
  container_dirty(w, in);
  touch(w, in);
  w->meta_dirty = 1;
  *out = r;
  return ERR_OK;
}

err container_new(world *w, uint8_t kind, container **out)
{
  static const undo_ops ops = { made_cont_back, NULL };
  undo_cont *u;
  container *c = mem_zalloc(MEM_WORLD, sizeof *c);
  *out = NULL;
  if (!c) return ERR_NOMEM;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) { mem_free(c); return ERR_NOMEM; }
  u->c = c;
  c->by_id.id = w->next_id++;
  c->kind = kind;
  c->mask_epoch = w->mask_epoch;
  idmap_add(&w->containers, &c->by_id);
  link_add(&w->dirty_containers, &c->dirty);
  w->meta_dirty = 1;
  *out = c;
  return ERR_OK;
}

static err give_container(world *w, ref *r, uint8_t kind)
{
  container *c;
  err e = container_new(w, kind, &c);
  if (e != ERR_OK) return e;
  c->owner = r;
  r->owns = c;
  return ERR_OK;
}

/* Creating ----------------------------------------------------------------- */

static err usable(const container *c)
{
  const container *top = container_root(c);
  if (c->gone || (top->player && top->player->gone)) return ERR_NOT_FOUND;   /* nobody touches a character that has left */
  return c->broken || (c->home && c->home->broken) ? ERR_CORRUPT : ERR_OK;
}

static err make_one(world *w, container *in, object *o, vtable *mods, uint32_t count, unsigned deep, ref **out);

static err fill(world *w, ref *r, unsigned deep)
{
  const object_def *d = &r->obj->def;
  uint32_t i, k;
  err e = ERR_OK;
  for (i = 0; i < d->supply_count && e == ERR_OK; i++) {
    const supply *s = &d->supplies[i];
    object *o = object_find(w, s->object->data, s->object->len);
    ref *made;
    if (!o || !o->has_def) return ERR_NOT_FOUND;
    if (!o->alone) { e = make_one(w, r->owns, o, s->mods, s->count, deep, &made); continue; }
    for (k = 0; k < s->count && e == ERR_OK; k++) e = make_one(w, r->owns, o, s->mods, 1, deep, &made);
  }
  return e;
}

static err make_one(world *w, container *in, object *o, vtable *mods, uint32_t count, unsigned deep, ref **out)
{
  err e;
  if (o->def.max_copies && (o->ref_total >= o->def.max_copies || o->def.max_copies - o->ref_total < count)) return ERR_FULL;
  if (world_tired(w, 500)) return ERR_TIMEOUT;
  if (o->def.owns != CONT_NONE && deep + 1 > (unsigned)w->cfg->v[CFG_OBJ_NEST_MAX]) return ERR_DEPTH;
  e = make_ref(w, in, o, mods, count, NULL, 1, out);
  if (e != ERR_OK) return e;
  if (o->def.owns != CONT_NONE) {
    e = give_container(w, *out, o->def.owns);
    if (e == ERR_OK) e = fill(w, *out, deep + 1);
    if (e != ERR_OK) return e;
  }
  return fact_about_ref(w, ACT_CREATE, *out, in);
}

err ref_create(world *w, container *in, object *o, vtable *mods, uint64_t n, ref **out)
{
  uint64_t i;
  unsigned deep = level(in);
  ref *made;
  err e = usable(in);
  *out = NULL;
  if (e == ERR_OK) e = mods_allowed(w, mods);
  if (e != ERR_OK) return e;
  if (!o->has_def) return ERR_NOT_FOUND;
  if (n == 0 || n > UINT32_MAX) return ERR_ARG;
  if (!o->alone) return make_one(w, in, o, mods, (uint32_t)n, deep, out);
  if (n > (uint64_t)w->cfg->v[CFG_OBJ_REFS_MAX]) return ERR_FULL;
  for (i = 0; i < n; i++) {
    e = make_one(w, in, o, mods, 1, deep, &made);
    if (e != ERR_OK) return e;
    if (!*out) *out = made;
  }
  return ERR_OK;
}

err ref_spawn(world *w, ref *spawner, object *o, vtable *mods, ref **out)
{
  location at;
  uint64_t loc = container_where(spawner->in, &at) ? location_id(ID_LOCATION, &at) : 0;
  err e;
  if (spawner->spawned == UINT32_MAX) return ERR_LIMIT;
  e = ref_create(w, spawner->in, o, mods, 1, out);
  if (e == ERR_OK) e = set_spawn(w, *out, 0, spawner->by_id.id, loc);
  if (e == ERR_OK) e = set_spawn(w, spawner, spawner->spawned + 1, spawner->spawner_id, spawner->spawner_location);
  return e;
}

/* r is no longer one of its spawner's: it is deleted, or a player took it. The
 * spawner may be in a chunk that has to be read first. */
static err leave_spawner(world *w, ref *r)
{
  ref *s;
  uint64_t by = r->spawner_id;
  err e;
  if (by == 0) return ERR_OK;
  s = world_ref(w, by);
  if (!s && r->spawner_location) {
    location at = location_of_id(r->spawner_location);
    chunk *c;
    e = w->clearing && w->untold ? ERR_NOMEM : chunk_get(w, &at, &c);          /* once is enough: to fail takes long */
    if (e == ERR_NOMEM && w->clearing) w->untold++;
    else if (e != ERR_OK && e != ERR_CORRUPT) return e;
    s = world_ref(w, by);
  }
  if (s && s->spawned > 0) {
    e = set_spawn(w, s, s->spawned - 1, s->spawner_id, s->spawner_location);
    if (e != ERR_OK) return e;
  }
  return set_spawn(w, r, r->spawned, 0, 0);
}

/* The same for r and everything inside it. */
static err leave_spawners(world *w, ref *r)
{
  err e = leave_spawner(w, r);
  ref *in = r->owns ? r->owns->first : NULL;
  for (; in && e == ERR_OK; in = in->next) e = world_tired(w, 20) ? ERR_TIMEOUT : leave_spawners(w, in);
  return e;
}

/* Deleting ----------------------------------------------------------------- */

/* May all of it go? */
static err removable(world *w, const container *c)
{
  const ref *r;
  err e = c->broken ? ERR_CORRUPT : ERR_OK;
  for (r = c->first; r && e == ERR_OK; r = r->next) {
    if (world_tired(w, 20)) return ERR_TIMEOUT;
    if (r->owns) e = removable(w, r->owns);
  }
  return e;
}

static err remove_ref(world *w, ref *r)
{
  static const undo_ops ops = { deleted_ref_back, deleted_ref_done };
  undo_ref *u;
  container *in = r->in;
  err e = leave_spawner(w, r);
  if (e != ERR_OK) return e;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->r = r;
  u->in = in;
  u->prev = r->prev;
  if (r->in_heap) timer_remove(w, r);
  take_out(r);
  idmap_remove(&w->refs, &r->by_id);
  if (!r->terrain) { r->obj->ref_total -= r->count; object_dirty(w, r->obj); }
  container_dirty(w, in);
  touch(w, in);
  return ERR_OK;
}

static err remove_container(world *w, container *c)
{
  static const undo_ops ops = { deleted_cont_back, deleted_cont_done };
  undo_cont *u;
  err e;
  while (c->first) {
    if (world_tired(w, 300)) return ERR_TIMEOUT;
    if (c->first->owns) { e = remove_container(w, c->first->owns); if (e != ERR_OK) return e; }
    e = remove_ref(w, c->first);
    if (e != ERR_OK) return e;
  }
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->c = c;
  u->owner = c->owner;
  if (c->owner) c->owner->owns = NULL;
  c->owner = NULL;
  c->gone = 1;
  idmap_remove(&w->containers, &c->by_id);
  link_remove(&c->dirty);
  return ERR_OK;
}

err ref_delete(world *w, ref *r)
{
  container *in = r->in;
  event ev;
  err e = usable(in);
  if (e != ERR_OK) return e;
  if (r->by_id.id == WORLD_DATA_REF) return ERR_DENIED;
  if (r->terrain) return ERR_ARG;                      /* a location always has some terrain */
  if (r->owns) e = removable(w, r->owns);
  if (e != ERR_OK) return e;
  event_init(&ev);
  ev.activity = ACT_DELETE;
  ev.key = str_ref(r->obj->name);
  ev.subject = r->by_id.id;
  ev.subject_kind = SUBJ_REF;
  if (r->owns) e = remove_container(w, r->owns);
  if (e == ERR_OK) e = remove_ref(w, r);
  if (e != ERR_OK) { event_free(&ev); return e; }
  ev.origin = in->by_id.id;
  return fact_push(w, &ev);
}

err body_delete(world *w, container *body)
{
  ASSERT(body->kind == CONT_CHARACTER && !body->owner);
  {
    err e = removable(w, body);
    return e == ERR_OK ? remove_container(w, body) : e;
  }
}

/* Moving ------------------------------------------------------------------- */

static int inside(const container *c, const ref *r)
{
  for (; c->owner; c = c->owner->in) if (c->owner == r) return 1;
  return 0;
}

/* leave or enter. A character that crosses into another region tells both. */
static err crossing(world *w, uint32_t activity, const ref *r, const container *here, const container *there)
{
  event ev;
  event_init(&ev);
  ev.activity = activity;
  ev.subject_kind = SUBJ_REF;
  ev.subject = r->by_id.id;
  ev.origin = here->by_id.id;
  if (r->owns && r->owns->kind == CONT_CHARACTER && here->home) {
    uint32_t mine = here->home->region[here->loc], other = there->home ? there->home->region[there->loc] : 0;
    location at = chunk_location(here->home, here->loc);
    if (mine && mine != other) ev.region = location_id(ID_REGION, &at);
  }
  return fact_push(w, &ev);
}

err ref_move(world *w, ref *r, container *to)
{
  static const undo_ops ops = { moved_ref_back, NULL };
  container *from = r->in;
  undo_ref *u;
  err e = usable(from);
  if (e == ERR_OK) e = usable(to);
  if (e != ERR_OK) return e;
  if (r->by_id.id == WORLD_DATA_REF) return ERR_DENIED;
  if (r->terrain) return ERR_ARG;
  if (from == to) return ERR_OK;
  if (r->owns) {
    if (inside(to, r)) return ERR_DEPTH;
    if (level(to) + height(r->owns) > (unsigned)w->cfg->v[CFG_OBJ_NEST_MAX]) return ERR_DEPTH;
  }
  if (packed(w, from, to)) return ERR_FULL;
  if ((r->spawner_id || r->owns) && container_root(to)->player) {
    e = leave_spawners(w, r);
    if (e != ERR_OK) return e;
  }
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->r = r;
  u->in = from;
  u->prev = r->prev;
  take_out(r);
  put_in(w, to, r, NULL, 1);
  container_dirty(w, from);
  touch(w, from);
  changed(w, r);
  e = crossing(w, ACT_LEAVE, r, from, to);
  return e == ERR_OK ? crossing(w, ACT_ENTER, r, to, from) : e;
}

static err split(world *w, ref *r, uint64_t n, ref *after, ref **out)
{
  err e = usable(r->in);
  *out = NULL;
  if (e != ERR_OK) return e;
  if (n == 0 || n >= r->count) return ERR_ARG;
  /* The total does not change: one count goes down as the other goes up. */
  e = make_ref(w, r->in, r->obj, r->mods, (uint32_t)n, after, 0, out);
  if (e == ERR_OK) e = set_count(w, r, r->count - (uint32_t)n);
  return e;
}

err ref_split(world *w, ref *r, uint64_t n, ref **out) { return split(w, r, n, r, out); }

/* A stack cannot differ from itself: take one copy off before changing it. It
 * comes before the others, so the first of them is the one that was changed. */
static err single(world *w, ref **r)
{
  ref *one;
  err e;
  if ((*r)->count == 1) return ERR_OK;
  e = split(w, *r, 1, (*r)->prev, &one);
  if (e == ERR_OK) *r = one;
  return e;
}

/* Changing ----------------------------------------------------------------- */

err ref_set(world *w, ref **rp, str *key, const value *v)
{
  static const undo_ops ops = { mods_back, mods_done };
  static const value nil = { VAL_NIL, { 0 } };
  const value *old = ref_get(*rp, key->data, key->len), *under = vtable_get((*rp)->obj->def.base, key->data, key->len);
  vtable *table;
  undo_mods *u;
  ref *r;
  event ev;
  err e = usable((*rp)->in);
  if (e == ERR_OK) e = key->len > VALUE_NAME_MAX ? ERR_LIMIT : value_allowed(w, v);
  if (e != ERR_OK) return e;
  if (old && val_same(old, v)) return ERR_OK;
  if (v->kind == VAL_NIL && !vtable_get((*rp)->mods, key->data, key->len)) return ERR_OK;
  /* Back to the shared value: the copy is unmodified again. */
  if (under && val_same(under, v)) v = &nil;
  if (v->kind != VAL_NIL && !vtable_get((*rp)->mods, key->data, key->len) && (*rp)->mods &&
      (*rp)->mods->count >= (uint32_t)w->cfg->v[CFG_OBJ_MODS_MAX]) return ERR_LIMIT;
  /* Counting goes on in a crowded world, storing more does not. */
  if ((v->kind == VAL_STR || v->kind == VAL_TABLE || !old) && v->kind != VAL_NIL && crowded()) return ERR_NOMEM;
  e = single(w, rp);
  if (e != ERR_OK) return e;
  r = *rp;
  e = vtable_with(r->mods, key, v, &table);
  if (e != ERR_OK) return e;
  event_init(&ev);
  ev.activity = ACT_UPDATE;
  ev.key = str_ref(key);
  if (old) ev.old = val_retain(*old);
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) { vtable_unref(table); event_free(&ev); return ERR_NOMEM; }
  u->r = r;
  u->old = r->mods;
  r->mods = table;
  if (r->in->mask_epoch == w->mask_epoch) r->in->blocks = (uint8_t)(r->in->blocks | may_block(r));
  old = ref_get(r, key->data, key->len);
  if (old) ev.now = val_retain(*old);
  changed(w, r);
  ev.subject_kind = SUBJ_REF;
  ev.subject = r->by_id.id;
  ev.origin = r->in->by_id.id;
  return fact_push(w, &ev);
}

err ref_timer(world *w, ref **rp, uint64_t due_ms)
{
  static const undo_ops ops = { timer_back, NULL };
  undo_timer *u;
  ref *r;
  err e = usable((*rp)->in);
  if (e != ERR_OK) return e;
  if (due_ms == 0 && (*rp)->due_ms == 0) return ERR_OK;
  e = single(w, rp);
  if (e != ERR_OK) return e;
  r = *rp;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->r = r;
  u->due = r->due_ms;
  u->by = r->timer_by;
  if (r->in_heap) timer_remove(w, r);
  r->due_ms = due_ms;
  r->timer_by = due_ms ? w->charge_to : 0;
  if (due_ms) timer_add(w, r);
  changed(w, r);
  return ERR_OK;
}

err timer_fire(world *w, ref *r)
{
  uint64_t due = r->due_ms, by = r->timer_by;
  event ev;
  err e = ref_timer(w, &r, 0);
  if (e != ERR_OK) return e;
  event_init(&ev);
  ev.activity = ACT_TIMER;
  ev.subject_kind = SUBJ_REF;
  ev.subject = r->by_id.id;
  ev.origin = r->in->by_id.id;
  ev.late_ms = w->now_ms > due ? w->now_ms - due : 0;
  ev.timer_by = by;
  return fact_push(w, &ev);
}

err ref_replace(world *w, ref *r, object *o, vtable *mods, ref **out)
{
  static const undo_ops ops = { owner_back, NULL };
  container *in = r->in;
  err e = usable(in);
  *out = NULL;
  if (e != ERR_OK) return e;
  if (r->by_id.id == WORLD_DATA_REF) return ERR_DENIED;
  if (r->terrain) {
    location at = chunk_location(in->home, in->loc);
    return location_set_terrain(w, &at, o, mods);
  }
  if (!o->has_def) return ERR_NOT_FOUND;
  /* A closed chest becomes an open one: what was inside stays inside. */
  if (r->owns && o->def.owns == r->owns->kind) {
    undo_owner *u;
    event ev;
    if (r->count != 1) return ERR_ARG;
    if (r->owns->broken) return ERR_CORRUPT;           /* its row names its owner */
    e = mods_allowed(w, mods);
    if (e != ERR_OK) return e;
    if (o->def.max_copies && o->ref_total >= o->def.max_copies) return ERR_FULL;
    e = make_ref(w, in, o, mods, 1, r, 0, out);
    if (e != ERR_OK) return e;
    u = undo_push(&w->log, &ops, sizeof *u);
    if (!u) return ERR_NOMEM;
    u->c = r->owns;
    u->old = r;
    (*out)->owns = r->owns;
    (*out)->owns->owner = *out;
    r->owns = NULL;
    container_dirty(w, (*out)->owns);
    event_init(&ev);
    ev.activity = ACT_DELETE;
    ev.key = str_ref(r->obj->name);
    ev.subject = r->by_id.id;
    ev.subject_kind = SUBJ_REF;
    ev.origin = in->by_id.id;
    e = remove_ref(w, r);
    if (e != ERR_OK) { event_free(&ev); return e; }
    e = fact_push(w, &ev);
    return e == ERR_OK ? fact_about_ref(w, ACT_CREATE, *out, in) : e;
  }
  {
    uint32_t count = r->count;
    e = ref_delete(w, r);
    return e == ERR_OK ? ref_create(w, in, o, mods, count, out) : e;
  }
}

/* A location's terrain becomes a stored reference; chunk.c calls this. */
err location_terrain_ref(world *w, const location *p, ref **out)
{
  static const undo_ops ops = { made_ref_back, NULL };
  container *c;
  undo_ref *u;
  ref *r;
  object *o;
  err e = location_container(w, p, &c);
  *out = NULL;
  if (e == ERR_OK) e = usable(c);
  if (e != ERR_OK) return e;
  if (c->terrain) { *out = c->terrain; return ERR_OK; }
  o = location_terrain(w, c->home, c->loc);
  if (!o) return ERR_NOT_FOUND;
  r = mem_zalloc(MEM_WORLD, sizeof *r);
  if (!r) return ERR_NOMEM;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) { mem_free(r); return ERR_NOMEM; }
  u->r = r;
  r->by_id.id = location_id(ID_TERRAIN, p);
  r->obj = o;
  r->count = 1;
  r->terrain = 1;
  r->in = c;
  c->terrain = r;
  idmap_add(&w->refs, &r->by_id);
  touch(w, c);
  *out = r;
  return ERR_OK;
}

/* Tidying after a command -------------------------------------------------- */

static int plain(const ref *r) { return !r->owns && !r->due_ms && !r->spawner_id && !r->spawned; }

static void merge(world *w, container *c)
{
  ref *r, *next, *s;
  for (r = c->first; r; r = next) {
    next = r->next;
    if (!r->fresh) continue;
    r->fresh = 0;
    if (!plain(r)) continue;
    for (s = c->first; s; s = s->next)
      if (s != r && s->obj == r->obj && plain(s) && r->count <= UINT32_MAX - s->count && vtable_same(s->mods, r->mods)) break;
    if (!s) continue;
    s->count += r->count;                /* the total stays as it is */
    take_out(r);
    idmap_remove(&w->refs, &r->by_id);
    free_ref(r);
    container_dirty(w, c);
  }
}

static void settle(world *w)
{
  link *l = w->touched.next;
  while (l != &w->touched) {
    container *c = LINK_OWNER(container, touched, l);
    l = l->next;
    link_remove(&c->touched);
    merge(w, c);
    if (c->terrain && !c->terrain->mods && !c->terrain->due_ms && !c->terrain->spawned) {
      ref *t = c->terrain;
      idmap_remove(&w->refs, &t->by_id);
      take_out(t);
      free_ref(t);
    }
    if (c->home && !c->first && !c->terrain) {
      c->home->at[c->loc] = NULL;
      idmap_remove(&w->containers, &c->by_id);
      free_container(c);
    }
  }
}

undo_mark world_begin(world *w) { return undo_begin(&w->log); }

void world_commit(world *w, undo_mark m)
{
  undo_commit(&w->log, m);
  if (w->log.depth == 0) settle(w);
}

void world_rollback(world *w, undo_mark m)
{
  undo_rollback(&w->log, m);
  if (w->log.depth == 0) settle(w);
}

void *world_undo(world *w, const undo_ops *ops, size_t size) { return undo_push(&w->log, ops, size); }

/* Loading and unloading ---------------------------------------------------- */

err ref_restore(world *w, container *in, const ref *what, ref **out)
{
  ref *r = mem_alloc(MEM_WORLD, sizeof *r);
  *out = NULL;
  if (!r) return ERR_NOMEM;
  *r = *what;
  r->mods = vtable_ref(what->mods);
  r->heap_child = r->heap_next = r->heap_prev = NULL;
  r->in_heap = r->fresh = 0;
  r->owns = NULL;
  r->prev = r->next = NULL;
  idmap_add(&w->refs, &r->by_id);
  if (r->terrain) { r->in = in; in->terrain = r; } else put_in(w, in, r, NULL, 1);
  if (r->due_ms) timer_add(w, r);
  *out = r;
  return ERR_OK;
}

static void discard_ref(world *w, ref *r)
{
  if (r->owns) container_discard(w, r->owns);
  if (r->in_heap) timer_remove(w, r);
  take_out(r);
  idmap_remove(&w->refs, &r->by_id);
  free_ref(r);
}

void container_discard(world *w, container *c)
{
  while (c->first) discard_ref(w, c->first);
  if (c->terrain) discard_ref(w, c->terrain);
  if (c->owner) c->owner->owns = NULL;
  if (c->home) c->home->at[c->loc] = NULL;
  idmap_remove(&w->containers, &c->by_id);
  free_container(c);
}
