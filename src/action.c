/* SPDX-License-Identifier: GPL-2.0-only */
/* Requests, facts, and who hears them. DESIGN.md section 6. */
#include "world.h"

#include <stdlib.h>
#include <string.h>

void event_init(event *e) { memset(e, 0, sizeof *e); }

void event_free(event *e)
{
  str_unref(e->key);
  val_release(e->old);
  val_release(e->now);
  val_release(e->data);
  memset(e, 0, sizeof *e);
}

/* The queue ---------------------------------------------------------------- */

void facts_clear(world *w)
{
  while (w->fact_first < w->fact_count) event_free(&w->facts[w->fact_first++]);
  w->fact_first = w->fact_count = 0;
}

/* Undoing takes the newest fact back. When a whole command goes, facts that
 * were already heard are no longer there to take. */
static void fact_back(void *ctx, void *payload)
{
  world *w = ctx;
  (void)payload;
  if (w->fact_count > w->fact_first) event_free(&w->facts[--w->fact_count]);
}

static int hears(world *w, container *c, uint64_t bit)
{
  if (!c) return 0;
  container_masks(w, c);                                   /* or what nobody hears would count against act.queue_max */
  if (c->activity_mask & bit) return 1;
  return c->owner && (c->owner->obj->activity_mask & bit);
}

/* A quick look that may say yes too often. It keeps the queue short: most
 * changes have no listener at all. */
static int may_be_heard(world *w, const event *e)
{
  uint64_t bit = activity_bit(e->activity);
  view v;
  if (e->activity == ACT_UNKNOWN) return 0;
  if (e->radius > 0) return 1;
  if (e->subject_kind == SUBJ_REF && world_view(w, e->subject, &v) == ERR_OK && (v.obj->activity_mask & bit)) return 1;
  if (e->region && world_view(w, e->region, &v) == ERR_OK && (v.obj->activity_mask & bit)) return 1;
  if (ID_KIND(e->origin) == ID_LOCATION && world_view(w, e->origin | (uint64_t)ID_TERRAIN << 62, &v) == ERR_OK &&
      (v.obj->activity_mask & bit)) return 1;
  return hears(w, world_container(w, e->origin), bit);
}

static err doomed(world *w, err e) { if (w->doom == ERR_OK) w->doom = e; return e; }

err fact_push(world *w, event *e)
{
  static const undo_ops ops = { fact_back, NULL };
  e->actor = w->actor;
  if (!may_be_heard(w, e)) { if (w->unheard) w->unheard(w->script, e); event_free(e); return ERR_OK; }
  e->depth = w->depth + 1;
  if (e->timer_by == 0) e->timer_by = w->charge_to;
  if (e->depth > (uint32_t)w->cfg->v[CFG_ACT_DEPTH_MAX]) { event_free(e); return doomed(w, ERR_DEPTH); }
  if (w->facts_heard + (w->fact_count - w->fact_first) >= (size_t)w->cfg->v[CFG_ACT_QUEUE_MAX] + w->facts_extra) {
    event_free(e);
    return doomed(w, ERR_LIMIT);
  }
  if (w->fact_count == w->fact_cap && w->fact_first > 0) {
    memmove(w->facts, w->facts + w->fact_first, (w->fact_count - w->fact_first) * sizeof *w->facts);
    w->fact_count -= w->fact_first;
    w->fact_first = 0;
  }
  if (w->fact_count == w->fact_cap) {
    size_t cap = w->fact_cap ? w->fact_cap * 2 : 64;
    event *grown = mem_resize(MEM_UNDO, w->facts, cap * sizeof *grown);
    if (!grown) { event_free(e); return ERR_NOMEM; }
    w->facts = grown;
    w->fact_cap = cap;
  }
  if (!undo_push(&w->log, &ops, 0)) { event_free(e); return ERR_NOMEM; }
  w->facts[w->fact_count++] = *e;
  memset(e, 0, sizeof *e);
  return ERR_OK;
}

err fact_about_ref(world *w, uint32_t activity, const ref *r, const container *where)
{
  event e;
  event_init(&e);
  e.activity = activity;
  e.subject_kind = SUBJ_REF;
  e.subject = r->by_id.id;
  e.origin = where->by_id.id;
  return fact_push(w, &e);
}

/* Who hears it ------------------------------------------------------------- */

typedef struct match { uint64_t id; object *o; const listener *l; uint32_t distance; } match;
/* alone: those asked by themselves before the rest around them. */
typedef struct matches { match *v; size_t count, cap; err failed; uint64_t alone[2]; } matches;

enum { IS_SELF = 1, IS_HERE = 2 };

static int actor_fits(world *w, const listener *l, const event *e)
{
  container *a;
  const ref *r;
  if (l->actor == ACTOR_ANY && !l->actor_tag) return 1;
  a = e->actor ? world_container(w, e->actor) : NULL;
  if (!a) return 0;
  if (l->actor == ACTOR_PC && !a->player) return 0;
  if (l->actor == ACTOR_NPC && a->player) return 0;
  if (!l->actor_tag) return 1;
  container_masks(w, a);
  if (!(a->tag_mask & l->actor_tag)) return 0;
  for (r = a->first; r && !world_tired(w, 2); r = r->next) if (r->obj->def.tags & l->actor_tag) return 1;
  return 0;
}

static void offer(world *w, matches *m, const event *e, uint64_t id, object *o, uint32_t distance, int how)
{
  uint32_t i;
  if (!(o->activity_mask & activity_bit(e->activity)) || id == m->alone[0] || id == m->alone[1]) return;
  for (i = 0; i < o->def.listener_count; i++) {
    const listener *l = &o->def.listeners[i];
    if (l->activity != e->activity) continue;
    if (l->scope == SCOPE_SELF && !(how & IS_SELF)) continue;
    if (l->scope == SCOPE_HERE && !(how & IS_HERE)) continue;
    if (l->scope == SCOPE_WITHIN && distance > l->within) continue;
    if (!actor_fits(w, l, e)) {
      if (world_tired(w, 0)) m->failed = ERR_TIMEOUT;      /* it may only seem not to fit */
      continue;
    }
    if (m->count == m->cap) {
      size_t cap = m->cap ? m->cap * 2 : 32;
      match *grown = mem_resize(MEM_WORLD, m->v, cap * sizeof *grown);
      if (!grown) { m->failed = ERR_NOMEM; return; }
      m->v = grown;
      m->cap = cap;
    }
    m->v[m->count].id = id;
    m->v[m->count].o = o;
    m->v[m->count].l = l;
    m->v[m->count++].distance = distance;
  }
}

static void offer_alone(world *w, matches *m, const event *e, uint64_t id, object *o, uint32_t distance, int how)
{
  offer(w, m, e, id, o, distance, how);
  m->alone[m->alone[0] != 0] = id;                         /* it is not to hear this twice */
}

/* Everything in one container. Returns 1 if the subject was in it. */
static int offer_container(world *w, matches *m, const event *e, container *c, uint64_t filter, uint32_t distance, int how)
{
  const ref *r;
  int found = 0;
  container_masks(w, c);
  if (!(c->activity_mask & activity_bit(e->activity)) || (filter && !(c->tag_mask & filter)))
    return e->subject_kind == SUBJ_REF && container_ref(c, e->subject) != NULL;
  for (r = c->first; r; r = r->next) {
    int self = e->subject_kind == SUBJ_REF && r->by_id.id == e->subject;
    found |= self;
    if (world_tired(w, 5)) { m->failed = ERR_TIMEOUT; break; }
    if (filter && !(r->obj->def.tags & filter)) continue;
    offer(w, m, e, r->by_id.id, r->obj, distance, how | (self ? IS_SELF : 0));
  }
  return found;
}

static err offer_location(world *w, matches *m, const event *e, const location *at, uint64_t filter, uint32_t distance, int how, int *found)
{
  chunk *c;
  unsigned i;
  object *t;
  err r = chunk_get(w, at, &c);
  if (r != ERR_OK) return r;
  i = chunk_index(at);
  t = location_terrain(w, c, i);
  if (t && (!filter || (t->def.tags & filter))) {
    uint64_t id = location_id(ID_TERRAIN, at);
    int self = e->subject_kind == SUBJ_REF && e->subject == id;
    *found |= self;
    offer(w, m, e, id, t, distance, how | (self ? IS_SELF : 0));
  }
  if (c->at[i]) *found |= offer_container(w, m, e, c->at[i], filter, distance, how);
  return m->failed;
}

static err offer_area(world *w, matches *m, const event *e, const location *from, unsigned distance, int dir,
                      uint64_t filter, int own_location, int *found)
{
  seen_list l;
  size_t i;
  err r;
  memset(&l, 0, sizeof l);
  if (distance > (unsigned)w->cfg->v[CFG_ACT_DISTANCE_MAX]) distance = (unsigned)w->cfg->v[CFG_ACT_DISTANCE_MAX];
  r = sight_locations(w, from, distance, dir, &l);
  for (i = 0; i < l.count && r == ERR_OK; i++) {
    int here = l.v[i].distance == 0 && ID_KIND(e->origin) == ID_LOCATION && location_id(ID_LOCATION, &l.v[i].at) == e->origin;
    if (l.v[i].distance == 0 && !own_location) continue;
    r = offer_location(w, m, e, &l.v[i].at, filter, l.v[i].distance, here ? IS_HERE : 0, found);
  }
  seen_free(&l);
  return r;
}

static int order(const void *a, const void *b)
{
  const match *x = a, *y = b;
  if (x->distance != y->distance) return x->distance < y->distance ? -1 : 1;
  if (x->id != y->id) return x->id < y->id ? -1 : 1;
  return x->l < y->l ? -1 : x->l > y->l;
}

/* Running ------------------------------------------------------------------ */

static err run_matches(world *w, matches *m, event *e)
{
  size_t i;
  uint64_t actor = w->actor, charge = w->charge_to;
  uint32_t depth = w->depth;
  if (m->count == 0 && w->unheard) w->unheard(w->script, e);
  if (m->count) qsort(m->v, m->count, sizeof *m->v, order);
  for (i = 0; i < m->count && w->doom == ERR_OK; i++) {
    const match *x = &m->v[i];
    undo_mark mark;
    view v;
    err r;
    if (world_view(w, x->id, &v) != ERR_OK || v.obj != x->o) continue;     /* gone meanwhile */
    mark = world_begin(w);
    e->distance = x->distance;
    w->actor = e->actor;
    w->charge_to = e->timer_by;
    w->depth = e->depth;
    r = w->run_handler ? w->run_handler(w->script, x->o, x->l, x->id, e) : ERR_OK;
    w->actor = actor;
    w->charge_to = charge;
    w->depth = depth;
    if (r == ERR_OK && w->doom == ERR_OK) { world_commit(w, mark); continue; }
    world_rollback(w, mark);
    if (e->request) e->cancelled = 1;                                      /* a broken lock stays locked */
  }
  return w->doom;
}

static err hear_fact(world *w, event *e)
{
  matches m;
  view v;
  location at;
  int found = 0;
  container *c = world_container(w, e->origin);
  err r = ERR_OK;
  memset(&m, 0, sizeof m);
  if (ID_KIND(e->origin) == ID_LOCATION) {
    at = location_of_id(e->origin);
    r = offer_location(w, &m, e, &at, 0, 0, IS_HERE, &found);
  } else if (c) {
    found = offer_container(w, &m, e, c, 0, 0, IS_HERE);
    if (c->owner && !(e->subject_kind == SUBJ_REF && e->subject == c->owner->by_id.id))
      offer_alone(w, &m, e, c->owner->by_id.id, c->owner->obj, 0, IS_SELF);
  }
  /* The subject hears about itself wherever it is by now. */
  if (!found && e->subject_kind == SUBJ_REF && world_view(w, e->subject, &v) == ERR_OK)
    offer_alone(w, &m, e, v.id, v.obj, 0, IS_SELF);
  if (e->region && world_view(w, e->region, &v) == ERR_OK) offer(w, &m, e, v.id, v.obj, 0, IS_SELF);
  if (r == ERR_OK && e->radius > 0) {
    int known = c ? container_where(c, &at) : ID_KIND(e->origin) == ID_LOCATION;
    if (known) r = offer_area(w, &m, e, &at, e->radius, DIR_ALL, 0, ID_KIND(e->origin) != ID_LOCATION, &found);
  }
  if (r == ERR_OK) r = m.failed;
  if (r == ERR_OK) r = run_matches(w, &m, e);
  mem_free(m.v);
  return r;
}

err facts_run(world *w)
{
  err r = w->doom;
  while (r == ERR_OK && w->fact_first < w->fact_count) {
    event e = w->facts[w->fact_first++];
    w->facts_heard++;
    r = hear_fact(w, &e);
    event_free(&e);
  }
  if (r == ERR_OK) w->fact_first = w->fact_count = 0;
  return r;
}

err request_run(world *w, const request *q, int *allowed)
{
  matches m;
  event e;
  location at;
  int found = 0;
  err r = ERR_OK;
  *allowed = 0;
  if (w->doom != ERR_OK) return w->doom;
  if (w->depth + 1 > (uint32_t)w->cfg->v[CFG_ACT_DEPTH_MAX]) return doomed(w, ERR_DEPTH);
  if (!container_where(q->actor, &at)) return ERR_NOT_FOUND;
  memset(&m, 0, sizeof m);
  event_init(&e);
  e.activity = q->activity;
  e.request = 1;
  e.actor = q->actor->by_id.id;
  e.depth = w->depth + 1;
  e.timer_by = w->charge_to;
  e.origin = location_id(ID_LOCATION, &at);
  e.data = val_retain(q->data);
  if (q->target) {
    view v;
    container *body = world_container(w, q->target);
    location there = at;
    if (body && body->kind == CONT_CHARACTER) {
      e.subject_kind = body->owner ? SUBJ_REF : SUBJ_CHARACTER;
      e.subject = body->owner ? body->owner->by_id.id : q->target;
      if (body->owner) r = world_view(w, e.subject, &v);
      (void)container_where(body, &there);
    } else {
      r = world_view(w, q->target, &v);
      body = NULL;
      if (r == ERR_OK) {
        e.subject_kind = SUBJ_REF;
        e.subject = q->target;
        there = v.at;
        if (v.r) (void)container_where(v.r->in, &there);
        if (v.r && v.r->owns && v.r->owns->kind == CONT_CHARACTER) body = v.r->owns;
      }
    }
    if (r == ERR_OK) {
      uint32_t far = location_distance(&at, &there);
      if (e.subject_kind == SUBJ_REF) offer(w, &m, &e, v.id, v.obj, far, IS_SELF | (far == 0 ? IS_HERE : 0));
      if (body) (void)offer_container(w, &m, &e, body, 0, far, IS_HERE);
    }
  } else if (q->activity != ACT_UNKNOWN) {
    r = offer_area(w, &m, &e, &at, q->distance, q->dir, q->filter, q->dir == DIR_ALL, &found);
  }
  if (r == ERR_OK) r = m.failed;
  if (r == ERR_OK) r = run_matches(w, &m, &e);
  *allowed = r == ERR_OK && !e.cancelled;
  event_free(&e);
  mem_free(m.v);
  return r;
}

err world_command(world *w, uint64_t actor, uint64_t charge_to, err (*fn)(void *ctx), void *ctx)
{
  undo_mark m;
  err e;
  ASSERT(w->log.depth == 0);
  if (w->guard) w->guard(w->script, 1);
  w->doom = ERR_OK;
  w->actor = actor;
  w->charge_to = charge_to;
  w->depth = 0;
  w->facts_heard = 0;
  m = world_begin(w);
  e = fn(ctx);
  if (e == ERR_OK) e = facts_run(w);
  if (w->doom != ERR_OK) e = w->doom;
  if (e == ERR_OK) world_commit(w, m);
  else { world_rollback(w, m); facts_clear(w); }
  w->actor = w->charge_to = 0;
  if (w->guard) w->guard(w->script, 0);
  return e;
}
