/* SPDX-License-Identifier: GPL-2.0-only */
/* The grid: positions, chunks, terrain, regions, blocking and players. */
#include "world.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

/* Positions ---------------------------------------------------------------- */

static const signed char step_x[DIR_COUNT] = { 0, 1, 1, 1, 0, -1, -1, -1, 0, 0 };
static const signed char step_y[DIR_COUNT] = { -1, -1, 0, 1, 1, 1, 0, -1, 0, 0 };
static const signed char step_z[DIR_COUNT] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, -1 };

int location_valid(const location *p)
{
  return p->x >= -WORLD_XY_LIMIT && p->x < WORLD_XY_LIMIT && p->y >= -WORLD_XY_LIMIT && p->y < WORLD_XY_LIMIT &&
         p->z >= -WORLD_Z_LIMIT && p->z < WORLD_Z_LIMIT;
}

uint64_t location_id(unsigned kind, const location *p)
{
  uint64_t x = (uint64_t)(uint32_t)(p->x + WORLD_XY_LIMIT), y = (uint64_t)(uint32_t)(p->y + WORLD_XY_LIMIT);
  uint64_t z = (uint64_t)(uint32_t)(p->z + WORLD_Z_LIMIT);
  return (uint64_t)kind << 62 | z << 48 | y << 24 | x;
}

location location_of_id(uint64_t id)
{
  location p;
  p.x = (int32_t)(id & 0xffffffu) - WORLD_XY_LIMIT;
  p.y = (int32_t)(id >> 24 & 0xffffffu) - WORLD_XY_LIMIT;
  p.z = (int32_t)(id >> 48 & 0x3fffu) - WORLD_Z_LIMIT;
  return p;
}

int location_same(const location *a, const location *b) { return a->x == b->x && a->y == b->y && a->z == b->z; }

int location_step(const location *from, int dir, location *to)
{
  *to = *from;
  if (dir < 0 || dir >= DIR_COUNT) return 0;
  to->x += step_x[dir];
  to->y += step_y[dir];
  to->z += step_z[dir];
  return location_valid(to);
}

static const char *const dir_names[DIR_COUNT] = {
  "north", "northeast", "east", "southeast", "south", "southwest", "west", "northwest", "up", "down"
};
static const char *const dir_shorts[DIR_COUNT] = { "n", "ne", "e", "se", "s", "sw", "w", "nw", "u", "d" };

const char *dir_name(int dir) { return dir >= 0 && dir < DIR_COUNT ? dir_names[dir] : dir == DIR_ALL ? "all" : "none"; }

int dir_parse(const char *p, size_t n)
{
  char low[12];
  size_t i;
  int d;
  if (n == 0 || n >= sizeof low) return DIR_NONE;
  for (i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)p[i]);
  low[n] = 0;
  if (memchr(low, 0, n)) return DIR_NONE;
  for (d = 0; d < DIR_COUNT; d++) if (strcmp(low, dir_names[d]) == 0 || strcmp(low, dir_shorts[d]) == 0) return d;
  return DIR_NONE;
}

int dir_opposite(int dir)
{
  if (dir == DIR_UP) return DIR_DOWN;
  if (dir == DIR_DOWN) return DIR_UP;
  return dir >= 0 && dir < 8 ? (dir + 4) % 8 : dir;
}

unsigned location_distance(const location *a, const location *b)
{
  double dx = (double)a->x - b->x, dy = (double)a->y - b->y;
  if (a->z != b->z) return LEVELS_APART;
  return (unsigned)floor(sqrt(dx * dx + dy * dy) + 0.5);
}

int location_direction(const location *a, const location *b)
{
  double dx = (double)b->x - a->x, dy = (double)b->y - a->y;
  int octant;
  if (b->x == a->x && b->y == a->y) return b->z == a->z ? DIR_NONE : b->z > a->z ? DIR_UP : DIR_DOWN;
  octant = (int)floor(atan2(dx, -dy) / (3.14159265358979323846 / 4) + 0.5);
  return (octant + 8) % 8;
}

/* Chunks ------------------------------------------------------------------- */

static int32_t chunk_of(int32_t v) { return v >= 0 ? v / CHUNK_SIDE : -((CHUNK_SIDE - 1 - v) / CHUNK_SIDE); }

static uint64_t chunk_key(int32_t cx, int32_t cy, int32_t cz)
{
  return (uint64_t)(uint32_t)(cz + WORLD_Z_LIMIT) << 48 | (uint64_t)(uint32_t)(cy + WORLD_XY_LIMIT) << 24 |
         (uint64_t)(uint32_t)(cx + WORLD_XY_LIMIT);
}

unsigned chunk_index(const location *p)
{
  return ((unsigned)p->y & (CHUNK_SIDE - 1u)) * CHUNK_SIDE + ((unsigned)p->x & (CHUNK_SIDE - 1u));
}

location chunk_location(const chunk *c, unsigned index)
{
  location p;
  p.x = c->cx * CHUNK_SIDE + (int32_t)(index % CHUNK_SIDE);
  p.y = c->cy * CHUNK_SIDE + (int32_t)(index / CHUNK_SIDE);
  p.z = c->cz;
  return p;
}

chunk *chunk_loaded(const world *w, const location *p)
{
  return (chunk *)(void *)idmap_find(&w->chunks, chunk_key(chunk_of(p->x), chunk_of(p->y), p->z));
}

err chunk_get(world *w, const location *p, chunk **out)
{
  chunk *c;
  err e;
  *out = NULL;
  if (!location_valid(p)) return ERR_ARG;
  c = chunk_loaded(w, p);
  if (!c) {
    if (world_tired(w, 100000)) return ERR_TIMEOUT;     /* it may be read from the disk */
    c = mem_zalloc(MEM_WORLD, sizeof *c);
    if (!c) return ERR_NOMEM;
    c->cx = chunk_of(p->x);
    c->cy = chunk_of(p->y);
    c->cz = p->z;
    c->by_id.id = chunk_key(c->cx, c->cy, c->cz);
    idmap_add(&w->chunks, &c->by_id);
    e = w->load_chunk ? w->load_chunk(w->store, w, c) : ERR_NOT_FOUND;
    if (e == ERR_CORRUPT) c->broken = 1;
    else if (e != ERR_OK && e != ERR_NOT_FOUND) { chunk_discard(w, c); return e; }
  }
  c->used_ms = w->now_ms;
  *out = c;
  return ERR_OK;
}

void chunk_dirty(world *w, chunk *c) { if (!c->broken) link_add(&w->dirty_chunks, &c->dirty); }

void chunk_discard(world *w, chunk *c)
{
  unsigned i;
  ASSERT(!c->pcs);
  for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->at[i]) container_discard(w, c->at[i]);
  idmap_remove(&w->chunks, &c->by_id);
  link_remove(&c->dirty);
  mem_free(c);
}

/* Locations ---------------------------------------------------------------- */

object *location_terrain(world *w, const chunk *c, unsigned i) { return c->terrain[i] ? object_by_id(w, c->terrain[i]) : NULL; }
object *location_region(world *w, const chunk *c, unsigned i) { return c->region[i] ? object_by_id(w, c->region[i]) : NULL; }

err location_restore(world *w, chunk *ch, unsigned i, container **out)
{
  location p = chunk_location(ch, i);
  container *c = mem_zalloc(MEM_WORLD, sizeof *c);
  *out = c;
  if (!c) return ERR_NOMEM;
  c->by_id.id = location_id(ID_LOCATION, &p);
  c->kind = CONT_LOCATION;
  c->home = ch;
  c->loc = (uint16_t)i;
  c->mask_epoch = w->mask_epoch;
  idmap_add(&w->containers, &c->by_id);
  ch->at[i] = c;
  return ERR_OK;
}

err location_container(world *w, const location *p, container **out)
{
  chunk *ch;
  container *c;
  unsigned i;
  err e = chunk_get(w, p, &ch);
  *out = NULL;
  if (e != ERR_OK) return e;
  i = chunk_index(p);
  if (!ch->at[i]) {
    /* Not a change to the world, so there is nothing to undo: an empty record
     * goes away by itself when the command ends. */
    e = location_restore(w, ch, i, &c);
    if (e != ERR_OK) return e;
    link_add(&w->touched, &c->touched);
  }
  *out = ch->at[i];
  return ERR_OK;
}

typedef struct undo_location { chunk *c; uint32_t index, old; int region; } undo_location;

static void count_location(world *w, uint32_t object_id, int by)
{
  object *o = object_id ? object_by_id(w, object_id) : NULL;
  if (!o) return;
  if (by > 0) o->ref_total++; else o->ref_total--;
  object_dirty(w, o);
}

static void put_location(world *w, chunk *c, unsigned i, int region, uint32_t object_id)
{
  uint32_t *at = region ? &c->region[i] : &c->terrain[i];
  count_location(w, *at, -1);
  *at = object_id;
  count_location(w, object_id, 1);
}

static void location_back(void *ctx, void *payload)
{
  undo_location *u = payload;
  put_location(ctx, u->c, u->index, u->region, u->old);
}

static err change_location(world *w, chunk *c, unsigned i, int region, object *o)
{
  static const undo_ops ops = { location_back, NULL };
  undo_location *u;
  if (c->broken) return ERR_CORRUPT;
  if (o && !o->has_def) return ERR_NOT_FOUND;
  if (o && o->def.max_copies && o->ref_total >= o->def.max_copies) return ERR_FULL;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->c = c;
  u->index = i;
  u->region = region;
  u->old = region ? c->region[i] : c->terrain[i];
  put_location(w, c, i, region, o ? (uint32_t)o->by_id.id : 0);
  chunk_dirty(w, c);
  return ERR_OK;
}

typedef struct undo_terrain { container *c; ref *r; } undo_terrain;

static void terrain_ref_back(void *ctx, void *payload)
{
  world *w = ctx;
  undo_terrain *u = payload;
  u->c->terrain = u->r;
  u->r->in = u->c;
  idmap_add(&w->refs, &u->r->by_id);
  if (u->r->due_ms) timer_add(w, u->r);
}

static void terrain_ref_done(void *ctx, void *payload)
{
  ref *r = ((undo_terrain *)payload)->r;
  (void)ctx;
  vtable_unref(r->mods);
  mem_free(r);
}

err location_set_terrain(world *w, const location *p, object *o, vtable *mods)
{
  static const undo_ops ops = { terrain_ref_back, terrain_ref_done };
  chunk *c;
  unsigned i;
  container *at;
  event ev;
  err e = chunk_get(w, p, &c);
  if (e == ERR_OK) e = mods_allowed(w, mods);
  if (e != ERR_OK) return e;
  i = chunk_index(p);
  at = c->at[i];
  if (at && at->terrain) {                 /* its own values and timer go with it */
    undo_terrain *u = undo_push(&w->log, &ops, sizeof *u);
    ref *r = at->terrain;
    if (!u) return ERR_NOMEM;
    u->c = at;
    u->r = r;
    if (r->in_heap) timer_remove(w, r);
    idmap_remove(&w->refs, &r->by_id);
    at->terrain = NULL;
    r->in = NULL;
    link_add(&w->touched, &at->touched);
  }
  e = change_location(w, c, i, 0, o);
  if (e != ERR_OK || !o) return e;
  if (mods && mods->count > 0) {
    uint32_t k;
    ref *r;
    e = location_terrain_ref(w, p, &r);
    for (k = 0; k < mods->count && e == ERR_OK; k++) {
      /* Set quietly: this is how it was made, not a change to it. */
      vtable *next;
      e = vtable_with(r->mods, mods->e[k].key.as.s, &mods->e[k].val, &next);
      if (e == ERR_OK) { vtable_unref(r->mods); r->mods = next; }
    }
    if (e != ERR_OK) return e;
  }
  event_init(&ev);
  ev.activity = ACT_CREATE;
  ev.subject_kind = SUBJ_REF;
  ev.subject = location_id(ID_TERRAIN, p);
  ev.origin = location_id(ID_LOCATION, p);
  return fact_push(w, &ev);
}

err location_set_region(world *w, const location *p, object *o)
{
  chunk *c;
  err e = chunk_get(w, p, &c);
  return e == ERR_OK ? change_location(w, c, chunk_index(p), 1, o) : e;
}

/* Blocking ----------------------------------------------------------------- */

static unsigned ref_blocks(const ref *r)
{
  unsigned b = 0;
  if (!r->mods) return r->obj->blocks;
  if (value_truth(ref_get(r, "blocks_move", 11))) b |= BLOCKS_MOVE;
  if (value_truth(ref_get(r, "blocks_actions", 14))) b |= BLOCKS_ACTIONS;
  return b;
}

err location_blocks(world *w, const location *p, unsigned *blocks)
{
  chunk *c;
  container *at;
  const ref *r;
  const object *t;
  unsigned i;
  err e;
  *blocks = BLOCKS_MOVE | BLOCKS_ACTIONS;
  if (!location_valid(p)) return ERR_OK;
  e = chunk_get(w, p, &c);
  if (e != ERR_OK) return e;
  i = chunk_index(p);
  t = location_terrain(w, c, i);
  if (c->broken || !t || !t->has_def) return ERR_OK;       /* nothing is there to stand on */
  at = c->at[i];
  *blocks = at && at->terrain ? ref_blocks(at->terrain) : t->blocks;
  if (!at) return ERR_OK;
  container_masks(w, at);
  if ((at->blocks & ~*blocks) == 0) return ERR_OK;
  for (r = at->first; r; r = r->next) *blocks |= ref_blocks(r);
  return ERR_OK;
}

err step_allowed(world *w, const location *from, int dir, location *to, int *ok)
{
  unsigned b;
  err e;
  *ok = 0;
  if (!location_step(from, dir, to)) return ERR_OK;
  e = location_blocks(w, to, &b);
  if (e != ERR_OK || (b & BLOCKS_MOVE)) return e;
  if (dir < 8 && dir % 2 == 1) {                           /* no squeezing between two corners */
    location a, c;
    unsigned ba, bc;
    (void)location_step(from, (dir + 7) % 8, &a);
    (void)location_step(from, (dir + 1) % 8, &c);
    e = location_blocks(w, &a, &ba);
    if (e == ERR_OK) e = location_blocks(w, &c, &bc);
    if (e != ERR_OK || ((ba & BLOCKS_MOVE) && (bc & BLOCKS_MOVE))) return e;
  }
  *ok = 1;
  return ERR_OK;
}

/* Players ------------------------------------------------------------------ */

typedef struct undo_pc { pc *p; chunk *home; location at; uint64_t left_ms, shift; } undo_pc;

static void pc_link(world *w, pc *p, chunk *c)
{
  p->home = c;
  p->prev = NULL;
  p->next = NULL;
  if (!c) return;
  p->next = c->pcs;
  if (c->pcs) c->pcs->prev = p;
  c->pcs = p;
  c->used_ms = w->now_ms;
}

static void pc_unlink(pc *p)
{
  if (!p->home) return;
  if (p->prev) p->prev->next = p->next; else p->home->pcs = p->next;
  if (p->next) p->next->prev = p->prev;
  p->home = NULL;
  p->prev = p->next = NULL;
}

static void pc_moved_back(void *ctx, void *payload)
{
  undo_pc *u = payload;
  pc_unlink(u->p);
  u->p->at = u->at;
  pc_link(ctx, u->p, u->home);
}

/* A character's timers rest while it is away. */
void container_hold(world *w, container *c)
{
  ref *r;
  for (r = c->first; r; r = r->next) {
    if (r->in_heap) timer_remove(w, r);
    if (r->owns) container_hold(w, r->owns);
  }
}

static void release(world *w, container *c, uint64_t shift, int changed)
{
  ref *r;
  for (r = c->first; r; r = r->next) {
    if (r->due_ms && !r->in_heap) {
      r->due_ms += shift;
      timer_add(w, r);
      if (changed && shift) container_dirty(w, c);
    }
    if (r->owns) release(w, r->owns, shift, changed);
  }
}

static void unshift(container *c, uint64_t shift)
{
  ref *r;
  for (r = c->first; r; r = r->next) {
    if (r->due_ms) r->due_ms -= shift;
    if (r->owns) unshift(r->owns, shift);
  }
}

static void pc_entered_back(void *ctx, void *payload)
{
  world *w = ctx;
  undo_pc *u = payload;
  pc *p = u->p;
  if (u->left_ms) {
    container_hold(w, p->body);
    unshift(p->body, u->shift);
    p->left_ms = u->left_ms;
  }
  pc_unlink(p);
  link_remove(&p->all);
  idmap_remove(&w->pcs, &p->by_id);
  p->gone = 1;
}

static void pc_left_back(void *ctx, void *payload)
{
  world *w = ctx;
  undo_pc *u = payload;
  u->p->gone = 0;
  u->p->left_ms = 0;
  release(w, u->p->body, 0, 0);
  idmap_add(&w->pcs, &u->p->by_id);
  link_add(&w->all_pcs, &u->p->all);
  pc_link(w, u->p, u->home);
}

void pc_dirty(world *w, pc *p) { link_add(&w->dirty_pcs, &p->dirty); }

static void go_away(world *w, pc *p)
{
  p->left_ms = w->now_ms;
  container_hold(w, p->body);
  container_dirty(w, p->body);
  pc_dirty(w, p);
}

static err pc_fact(world *w, uint32_t activity, const pc *p, const location *at, uint32_t region)
{
  event ev;
  event_init(&ev);
  ev.activity = activity;
  ev.subject_kind = SUBJ_CHARACTER;
  ev.subject = p->body->by_id.id;
  ev.origin = location_id(ID_LOCATION, at);
  ev.region = region ? location_id(ID_REGION, at) : 0;
  return fact_push(w, &ev);
}

static uint32_t region_at(const chunk *c, const location *p) { return c ? c->region[chunk_index(p)] : 0; }

err pc_enter(world *w, pc *p, const location *at)
{
  static const undo_ops ops = { pc_entered_back, NULL };
  undo_pc *u;
  chunk *c;
  err e;
  if (world_pc(w, p->by_id.id)) return ERR_EXISTS;
  e = chunk_get(w, at, &c);
  if (e != ERR_OK) return e;
  if (c->broken) return ERR_CORRUPT;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->p = p;
  p->at = *at;
  p->gone = 0;
  p->body->player = p;
  if (p->left_ms) {
    u->left_ms = p->left_ms;
    u->shift = w->now_ms > p->left_ms ? w->now_ms - p->left_ms : 0;
    p->left_ms = 0;
    release(w, p->body, u->shift, 1);
    container_dirty(w, p->body);
  }
  idmap_add(&w->pcs, &p->by_id);
  link_add(&w->all_pcs, &p->all);
  pc_link(w, p, c);
  pc_dirty(w, p);
  return pc_fact(w, ACT_ENTER, p, at, region_at(c, at));
}

err pc_leave(world *w, pc *p)
{
  static const undo_ops ops = { pc_left_back, NULL };
  undo_pc *u;
  location at = p->at;
  uint32_t region = region_at(p->home, &at);
  if (p->gone) return ERR_NOT_FOUND;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->p = p;
  u->home = p->home;
  pc_unlink(p);
  link_remove(&p->all);
  idmap_remove(&w->pcs, &p->by_id);
  p->gone = 1;
  go_away(w, p);
  return pc_fact(w, ACT_LEAVE, p, &at, region);
}

void pc_remove(world *w, pc *p)
{
  ASSERT(w->log.depth == 0);
  if (p->gone) return;
  pc_unlink(p);
  link_remove(&p->all);
  idmap_remove(&w->pcs, &p->by_id);
  p->gone = 1;
  go_away(w, p);
}

err pc_move(world *w, pc *p, const location *to)
{
  static const undo_ops ops = { pc_moved_back, NULL };
  undo_pc *u;
  location from = p->at;
  chunk *c;
  uint32_t left, entered;
  err e;
  if (p->gone) return ERR_NOT_FOUND;
  if (location_same(&from, to)) return ERR_OK;
  e = chunk_get(w, to, &c);
  if (e != ERR_OK) return e;
  if (c->broken) return ERR_CORRUPT;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) return ERR_NOMEM;
  u->p = p;
  u->home = p->home;
  u->at = from;
  left = region_at(p->home, &from);
  entered = region_at(c, to);
  pc_unlink(p);
  p->at = *to;
  pc_link(w, p, c);
  pc_dirty(w, p);
  if (left == entered) left = entered = 0;
  e = pc_fact(w, ACT_LEAVE, p, &from, left);
  return e == ERR_OK ? pc_fact(w, ACT_ENTER, p, to, entered) : e;
}
