/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared records: names, numbers, tags, activities and definitions. */
#include "world.h"

#include <string.h>

#include "random.h"

int object_name_valid(const char *p, size_t n)
{
  size_t i;
  if (n == 0 || n > 64 || !((p[0] >= 'a' && p[0] <= 'z') || p[0] == '_')) return 0;
  for (i = 0; i < n; i++)
    if (!((p[i] >= 'a' && p[i] <= 'z') || (p[i] >= '0' && p[i] <= '9') || p[i] == '_')) return 0;
  return 1;
}

int player_name_valid(const char *p, size_t n)
{
  static const char *const taken[] = { "New", "Here", "All", "None" };   /* they mean something in commands */
  size_t i;
  if (n < 3 || n > PLAYER_NAME_MAX || p[0] < 'A' || p[0] > 'Z') return 0;
  for (i = 1; i < n; i++) if (p[i] < 'a' || p[i] > 'z') return 0;
  for (i = 0; i < ARRAY_LEN(taken); i++) if (strlen(taken[i]) == n && memcmp(taken[i], p, n) == 0) return 0;
  return 1;
}

int player_name_fix(const char *p, size_t n, char out[PLAYER_NAME_MAX])
{
  size_t i;
  if (n < 3 || n > PLAYER_NAME_MAX) return 0;
  for (i = 0; i < n; i++) {
    char c = p[i];
    if (i == 0 && c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (i > 0 && c >= 'A' && c <= 'Z') c = (char)(c + 32);
    out[i] = c;
  }
  return player_name_valid(out, n);
}

static size_t name_slot(const world *w, const char *p, size_t n)
{
  return (size_t)(hash_bytes(p, n) % ARRAY_LEN(w->names));
}

object *object_find(const world *w, const char *name, size_t n)
{
  object *o;
  if (n > VALUE_NAME_MAX) return NULL;                     /* nor would it be worth reading all of it */
  for (o = w->names[name_slot(w, name, n)]; o; o = o->name_next) if (str_is(o->name, name, n)) return o;
  return NULL;
}

object *object_by_id(const world *w, uint32_t id)
{
  return (object *)(void *)idmap_find(&w->objects, id);
}

err object_add(world *w, uint32_t id, const char *name, size_t n, object **out)
{
  object *o;
  size_t s;
  *out = NULL;
  if (!object_name_valid(name, n) || id == 0) return ERR_ARG;
  if (object_find(w, name, n) || object_by_id(w, id)) return ERR_EXISTS;
  o = mem_zalloc(MEM_WORLD, sizeof *o);
  if (!o) return ERR_NOMEM;
  o->name = str_new(name, n);
  if (!o->name) { mem_free(o); return ERR_NOMEM; }
  o->by_id.id = id;
  idmap_add(&w->objects, &o->by_id);
  s = name_slot(w, name, n);
  o->name_next = w->names[s];
  w->names[s] = o;
  w->object_count++;
  if (id >= w->next_object) w->next_object = id + 1;
  *out = o;
  return ERR_OK;
}

void object_def_free(object_def *def)
{
  uint32_t i;
  vtable_unref(def->base);
  mem_free(def->listeners);
  for (i = 0; i < def->supply_count; i++) {
    str_unref(def->supplies[i].object);
    vtable_unref(def->supplies[i].mods);
  }
  mem_free(def->supplies);
  memset(def, 0, sizeof *def);
}

static uint8_t base_blocks(const vtable *t)
{
  unsigned b = 0;
  if (value_truth(vtable_get(t, "blocks_move", 11))) b |= BLOCKS_MOVE;
  if (value_truth(vtable_get(t, "blocks_actions", 14))) b |= BLOCKS_ACTIONS;
  return (uint8_t)b;
}

int def_alone(const object_def *d)
{
  uint32_t i;
  for (i = 0; i < d->listener_count; i++) {
    uint32_t a = d->listeners[i].activity;
    if (a == ACT_TIMER || (a == ACT_CREATE && d->listeners[i].scope == SCOPE_SELF)) return 1;
  }
  return d->owns != CONT_NONE;
}

static void derive(world *w, object *o)
{
  uint32_t i;
  o->blocks = base_blocks(o->def.base);
  o->activity_mask = 0;
  o->alone = (uint8_t)def_alone(&o->def);
  for (i = 0; i < o->def.listener_count; i++) o->activity_mask |= activity_bit(o->def.listeners[i].activity);
  w->mask_epoch++;
}

void object_define(world *w, object *o, object_def *def)
{
  object_def old = o->def;
  o->def = *def;
  *def = old;
  o->has_def = 1;
  derive(w, o);
}

void object_undefine(world *w, object *o, object_def *old)
{
  *old = o->def;
  memset(&o->def, 0, sizeof o->def);
  o->has_def = 0;
  derive(w, o);
}

static void forget(world *w, object *o)
{
  object **at = &w->names[name_slot(w, o->name->data, o->name->len)];
  while (*at != o) at = &(*at)->name_next;
  *at = o->name_next;
  idmap_remove(&w->objects, &o->by_id);
  w->object_count--;
  link_remove(&o->dirty);
  object_def_free(&o->def);
  str_unref(o->name);
  mem_free(o);
}

err object_delete(world *w, object *o)
{
  if (o->ref_total != 0 || o->has_def || w->log.depth != 0) return ERR_BUSY;
  forget(w, o);
  return ERR_OK;
}

void object_dirty(world *w, object *o) { link_add(&w->dirty_objects, &o->dirty); }

/* The shared values -------------------------------------------------------- */

typedef struct undo_base { object *o; vtable *old; } undo_base;

static void base_back(void *ctx, void *payload)
{
  undo_base *u = payload;
  vtable_unref(u->o->def.base);
  u->o->def.base = u->old;
  derive(ctx, u->o);
}

static void base_done(void *ctx, void *payload) { (void)ctx; vtable_unref(((undo_base *)payload)->old); }

err object_set_base(world *w, object *o, str *key, const value *v)
{
  static const undo_ops ops = { base_back, base_done };
  vtable *changed;
  undo_base *u;
  uint8_t blocks;
  err e = key->len > VALUE_NAME_MAX ? ERR_LIMIT : value_allowed(w, v);
  if (e == ERR_OK) e = vtable_with(o->def.base, key, v, &changed);
  if (e != ERR_OK) return e;
  u = undo_push(&w->log, &ops, sizeof *u);
  if (!u) { vtable_unref(changed); return ERR_NOMEM; }
  u->o = o;
  u->old = o->def.base;
  o->def.base = changed;
  blocks = base_blocks(changed);
  if (blocks != o->blocks) { o->blocks = blocks; w->mask_epoch++; }
  return ERR_OK;
}

/* Tags and activities ------------------------------------------------------ */

uint64_t tag_bit(world *w, const char *p, size_t n, int make, err *e)
{
  unsigned i, empty = ARRAY_LEN(w->tags);
  if (e) *e = ERR_OK;
  for (i = 0; i < ARRAY_LEN(w->tags); i++) {
    if (!w->tags[i]) { if (i < empty) empty = i; }
    else if (str_is(w->tags[i], p, n)) return (uint64_t)1 << i;
  }
  if (!make) return 0;
  if (empty == ARRAY_LEN(w->tags)) { if (e) *e = ERR_FULL; return 0; }
  w->tags[empty] = str_new(p, n);
  if (!w->tags[empty]) { if (e) *e = ERR_NOMEM; return 0; }
  return (uint64_t)1 << empty;
}

uint64_t def_tags(const object_def *d)
{
  uint64_t tags = d->tags;
  uint32_t i;
  for (i = 0; i < d->listener_count; i++) tags |= d->listeners[i].actor_tag;
  return tags;
}

void tags_replace(world *w, str *const *names)
{
  unsigned i;
  for (i = 0; i < ARRAY_LEN(w->tags); i++) {
    str *was = w->tags[i];
    w->tags[i] = names[i] ? str_ref(names[i]) : NULL;
    str_unref(was);
  }
  w->mask_epoch++;
}

uint32_t activity_find(const world *w, const char *p, size_t n)
{
  uint32_t i;
  for (i = 1; i < w->activity_count; i++) if (str_is(w->activities[i], p, n)) return i;
  return ACT_UNKNOWN;
}

err activity_add(world *w, const char *p, size_t n, uint32_t *out)
{
  *out = activity_find(w, p, n);
  if (*out != ACT_UNKNOWN) return ERR_OK;
  if (n == 0 || n > 64) return ERR_ARG;
  if (w->activity_count == w->activity_cap) {
    uint32_t cap = w->activity_cap ? w->activity_cap * 2 : 32;
    str **grown = mem_resize(MEM_WORLD, w->activities, cap * sizeof *grown);
    if (!grown) return ERR_NOMEM;
    w->activities = grown;
    w->activity_cap = cap;
  }
  if (w->activity_count == 0) w->activities[w->activity_count++] = NULL;       /* ACT_UNKNOWN */
  w->activities[w->activity_count] = str_new(p, n);
  if (!w->activities[w->activity_count]) return ERR_NOMEM;
  *out = w->activity_count++;
  return ERR_OK;
}

const str *activity_name(const world *w, uint32_t a) { return a < w->activity_count ? w->activities[a] : NULL; }

uint64_t activity_bit(uint32_t a) { return (uint64_t)1 << (a & 63u); }
