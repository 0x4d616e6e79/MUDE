/* SPDX-License-Identifier: GPL-2.0-only */
#include "place.h"
#include "stage.h"

#include "fault.h"

/* One at a time ------------------------------------------------------------ */

static void t_ids(void)
{
  int i;
  static const location edge[] = {
    { 0, 0, 0 }, { -1, -1, -1 }, { WORLD_XY_LIMIT - 1, WORLD_XY_LIMIT - 1, WORLD_Z_LIMIT - 1 },
    { -WORLD_XY_LIMIT, -WORLD_XY_LIMIT, -WORLD_Z_LIMIT }, { 31, 32, 5 }, { -32, -33, 5 }
  };
  for (i = 0; i < (int)ARRAY_LEN(edge); i++) {
    unsigned k;
    for (k = 1; k < 4; k++) {
      uint64_t id = location_id(k, &edge[i]);
      location back = location_of_id(id);
      CHECK(ID_KIND(id) == k && location_same(&back, &edge[i]));
    }
  }
  CHECK(dir_parse("NorthEast", 9) == DIR_NE && dir_parse("u", 1) == DIR_UP && dir_parse("nn", 2) == DIR_NONE);
  CHECK(dir_parse("", 0) == DIR_NONE && dir_parse("northnorthnorth", 15) == DIR_NONE && dir_parse("n\0", 2) == DIR_NONE);
  for (i = 0; i < 10; i++) {
    location to, back;
    CHECK(location_step(&edge[0], i, &to) && location_step(&to, dir_opposite(i), &back) && location_same(&back, &edge[0]));
    CHECK_U(location_direction(&edge[0], &to), i);
    CHECK(i >= 8 || location_distance(&edge[0], &to) == 1);
    CHECK(!location_step(&edge[2], DIR_E, &to) && !location_step(&edge[3], DIR_W, &to) && !location_step(&edge[2], DIR_UP, &to));
  }
}

static void t_stacks(void)
{
  place p;
  world *w = &p.w;
  container *c;
  ref *a, *b, *one;
  undo_mark m;
  uint64_t id;
  TRY(place_open(&p), done);
  c = loc(&p, 1, 1);
  if (!c) { CHECK(test_sweeping()); goto done; }
  m = world_begin(w);
  if (ref_create(w, c, p.o[COIN], NULL, 5, &a) != ERR_OK || ref_create(w, c, p.o[COIN], NULL, 7, &b) != ERR_OK) {
    CHECK(test_sweeping());
    world_rollback(w, m);
    goto done;
  }
  CHECK(a->count == 5 && b->count == 7 && c->refs == 2);      /* not while the command runs */
  id = a->by_id.id;
  world_commit(w, m);
  a = world_ref(w, id);
  CHECK(c->refs == 1 && c->first->count == 12);
  a = c->first;
  m = world_begin(w);
  /* A change to a stack takes one copy off it. */
  one = a;
  if (set_int(w, &one, "a", 1) != ERR_OK) { CHECK(test_sweeping()); world_rollback(w, m); goto done; }
  CHECK(one != a && one->count == 1 && a->count == 11 && get_int(one, "a") == 1 && get_int(a, "a") == -1);
  CHECK(ref_split(w, one, 1, &b) == ERR_ARG && ref_split(w, a, 0, &b) == ERR_ARG && ref_split(w, a, 11, &b) == ERR_ARG);
  if (unset(w, &one, "a") != ERR_OK) { CHECK(test_sweeping()); world_rollback(w, m); goto done; }
  CHECK(one->mods == NULL);
  world_commit(w, m);
  CHECK(c->refs == 1 && c->first->count == 12);
  CHECK_U(p.o[COIN]->ref_total, 12);
done:
  place_close(&p);
}

static void t_overflow(void)
{
  place p;
  world *w = &p.w;
  container *c;
  ref *a, *b;
  undo_mark m;
  CHECK_OK(place_open(&p));
  m = world_begin(w);
  c = loc(&p, 1, 1);
  CHECK_OK(ref_create(w, c, p.o[COIN], NULL, UINT32_MAX, &a));
  CHECK_OK(ref_create(w, c, p.o[COIN], NULL, 2, &b));
  CHECK(ref_create(w, c, p.o[COIN], NULL, (uint64_t)UINT32_MAX + 1, &b) == ERR_ARG);
  CHECK(ref_create(w, c, p.o[COIN], NULL, 0, &b) == ERR_ARG);
  CHECK(ref_create(w, c, p.o[SWORD], NULL, 10, &b) == ERR_FULL);
  CHECK_OK(ref_create(w, c, p.o[SWORD], NULL, 9, &b));
  CHECK(ref_create(w, c, p.o[SWORD], NULL, 1, &b) == ERR_FULL);
  world_commit(w, m);
  CHECK(c->refs == 3 && p.o[COIN]->ref_total == (uint64_t)UINT32_MAX + 2);
  place_close(&p);
}

static void t_nesting(void)
{
  place p;
  world *w = &p.w;
  ref *bag[9], *extra;
  undo_mark m;
  int i;
  CHECK_OK(place_open(&p));
  m = world_begin(w);
  CHECK_OK(ref_create(w, loc(&p, 0, 0), p.o[BAG], NULL, 1, &bag[0]));
  for (i = 1; i < 8; i++) CHECK_OK(ref_create(w, bag[i - 1]->owns, p.o[BAG], NULL, 1, &bag[i]));
  CHECK(ref_create(w, bag[7]->owns, p.o[BAG], NULL, 1, &extra) == ERR_DEPTH);
  CHECK_OK(ref_create(w, bag[7]->owns, p.o[COIN], NULL, 1, &extra));
  CHECK(ref_move(w, bag[0], bag[0]->owns) == ERR_DEPTH);
  CHECK(ref_move(w, bag[0], bag[3]->owns) == ERR_DEPTH);
  CHECK(ref_move(w, bag[2], bag[7]->owns) == ERR_DEPTH);
  CHECK_OK(ref_create(w, loc(&p, 1, 0), p.o[BAG], NULL, 1, &extra));
  CHECK(ref_move(w, bag[0], extra->owns) == ERR_DEPTH);           /* nine deep */
  CHECK_OK(ref_move(w, bag[1], extra->owns));
  CHECK_OK(ref_delete(w, extra));
  world_commit(w, m);
  CHECK_U(p.o[BAG]->ref_total, 1);
  CHECK_U(p.o[COIN]->ref_total, 0);
  place_close(&p);
}

static void t_undo_all(void)
{
  place p;
  world *w = &p.w;
  container *c;
  ref *g, *r;
  undo_mark m, inner;
  location here;
  chunk *ch;
  CHECK_OK(place_open(&p));
  here.x = 2;
  here.y = 2;
  here.z = 0;
  m = world_begin(w);
  c = loc(&p, 2, 2);
  CHECK_OK(ref_create(w, c, p.o[GOBLIN], NULL, 1, &g));
  world_commit(w, m);
  /* Two coins in one stack, and two clocks that merged when the command ended. */
  CHECK(g->owns && g->owns->refs == 2 && g->owns->owner == g);
  m = world_begin(w);
  CHECK_OK(ref_timer(w, &g, 99));
  inner = world_begin(w);
  CHECK_OK(ref_delete(w, g));
  CHECK(world_ref(w, g->by_id.id) == NULL && timer_first(w) == NULL);
  world_rollback(w, inner);
  CHECK(world_ref(w, g->by_id.id) == g && timer_first(w) == g && g->owns->refs == 2);
  CHECK_OK(ref_move(w, g, loc(&p, 3, 3)));
  CHECK_OK(ref_replace(w, g, p.o[BAG], NULL, &r));
  CHECK_OK(location_set_terrain(w, &here, p.o[WALL], NULL));
  CHECK_OK(location_terrain_ref(w, &here, &r));
  CHECK_OK(set_int(w, &r, "a", 5));
  CHECK_OK(ref_timer(w, &r, 5));
  CHECK_OK(location_set_terrain(w, &here, p.o[FLOOR], NULL));
  CHECK_OK(location_set_region(w, &here, p.o[COIN]));
  CHECK_OK(pc_move(w, &p.player[0], &here));
  facts_clear(w);
  world_rollback(w, m);
  c = loc(&p, 2, 2);
  g = c->first;
  CHECK(g && g->obj == p.o[GOBLIN] && g->due_ms == 0 && g->owns->refs == 2 && c->refs == 1);
  CHECK_OK(chunk_get(w, &here, &ch));
  CHECK(location_terrain(w, ch, chunk_index(&here)) == p.o[FLOOR] && !location_region(w, ch, chunk_index(&here)));
  CHECK(p.player[0].at.x == 0 && p.o[WALL]->ref_total == 0 && p.o[COIN]->ref_total == 2);
  CHECK_U(p.o[FLOOR]->ref_total, 13 * 13);
  place_close(&p);
}

static void t_spawner(void)
{
  place p;
  world *w = &p.w;
  ref *s, *g, *c1, *c2, *bag, *outer;
  undo_mark m;
  CHECK_OK(place_open(&p));
  m = world_begin(w);
  CHECK_OK(ref_create(w, loc(&p, 1, 1), p.o[CLOCK], NULL, 1, &s));
  CHECK_OK(ref_spawn(w, s, p.o[GOBLIN], NULL, &g));
  CHECK_OK(ref_spawn(w, s, p.o[COIN], NULL, &c1));
  CHECK_OK(ref_spawn(w, s, p.o[COIN], NULL, &c2));
  world_commit(w, m);
  CHECK(s->spawned == 3 && c1->count == 1 && c2->count == 1);       /* spawned copies do not stack */
  m = world_begin(w);
  CHECK_OK(ref_move(w, c1, g->owns));
  CHECK_U(s->spawned, 3);
  CHECK_OK(ref_move(w, c2, p.player[0].body));
  CHECK_U(s->spawned, 2);
  CHECK_OK(ref_delete(w, g));                                       /* with the coin inside */
  CHECK_U(s->spawned, 0);
  world_rollback(w, m);
  CHECK_U(s->spawned, 3);
  /* Taken inside something, inside something: they do not count either. */
  m = world_begin(w);
  CHECK_OK(ref_create(w, loc(&p, 1, 1), p.o[BAG], NULL, 1, &bag));
  CHECK_OK(ref_create(w, loc(&p, 1, 1), p.o[BAG], NULL, 1, &outer));
  CHECK_OK(ref_move(w, c1, bag->owns));
  CHECK_OK(ref_move(w, bag, outer->owns));
  CHECK_U(s->spawned, 3);
  CHECK_OK(ref_move(w, outer, p.player[0].body));
  CHECK_U(s->spawned, 2);
  CHECK_U(c1->spawner_id, 0);
  CHECK_OK(ref_delete(w, outer));
  CHECK_U(s->spawned, 2);
  world_rollback(w, m);
  CHECK_U(s->spawned, 3);
  CHECK_U(c1->spawner_id, s->by_id.id);
  m = world_begin(w);
  CHECK_OK(ref_delete(w, s));
  CHECK_OK(ref_delete(w, g));
  world_commit(w, m);
  place_close(&p);
}

static void t_objects(void)
{
  place p;
  object *o;
  uint64_t bits = 0;
  int i;
  char name[8];
  err e;
  object_def old;
  CHECK_OK(place_open(&p));
  CHECK(object_add(&p.w, 10, "other", 5, &o) == ERR_EXISTS && object_add(&p.w, 90, "coin", 4, &o) == ERR_EXISTS);
  CHECK(object_add(&p.w, 90, "Bad", 3, &o) == ERR_ARG && object_add(&p.w, 90, "", 0, &o) == ERR_ARG);
  CHECK(object_add(&p.w, 90, "a-b", 3, &o) == ERR_ARG && object_add(&p.w, 0, "zero", 4, &o) == ERR_ARG);
  for (i = 0; i < 80; i++) {
    uint64_t b;
    sprintf(name, "t%d", i);
    b = tag_bit(&p.w, name, strlen(name), 1, &e);
    CHECK((b == 0) == (i + OBJECTS >= 64) && (b & bits) == 0);
    if (!b) CHECK(e == ERR_FULL);
    bits |= b;
  }
  CHECK(object_delete(&p.w, p.o[COIN]) == ERR_BUSY);
  object_undefine(&p.w, p.o[COIN], &old);
  object_def_free(&old);
  CHECK_OK(object_delete(&p.w, p.o[COIN]));
  CHECK(object_find(&p.w, "coin", 4) == NULL);
  object_undefine(&p.w, p.o[FLOOR], &old);
  object_def_free(&old);
  CHECK(object_delete(&p.w, p.o[FLOOR]) == ERR_BUSY);              /* locations are made of it */
  place_close(&p);
}

/* The model ---------------------------------------------------------------- */

/* A second, much simpler world: flat arrays, copied whole to undo. */
enum { REFS = 200, CONTS = 210, KEYS = 3, NONE = -99 };

typedef struct mref {
  uint64_t id, in, owns, due, by;
  uint32_t count, spawned;
  int obj, v[KEYS];
} mref;
typedef struct mcont { uint64_t id, owner; int refs, fixed; } mcont;
typedef struct model { mref r[REFS]; mcont c[CONTS]; int refs, conts; } model;

static const char *const keys[KEYS] = { "a", "b", "c" };

static mref *m_ref(model *m, uint64_t id) { int i; for (i = 0; i < m->refs; i++) if (m->r[i].id == id) return &m->r[i]; return NULL; }
static mcont *m_cont(model *m, uint64_t id) { int i; for (i = 0; i < m->conts; i++) if (m->c[i].id == id) return &m->c[i]; return NULL; }

static int m_level(model *m, uint64_t id)
{
  int n = 0;
  mcont *c = m_cont(m, id);
  while (c->owner) { c = m_cont(m, m_ref(m, c->owner)->in); n++; }
  return n;
}

static int m_height(model *m, uint64_t id)
{
  int i, most = 0;
  for (i = 0; i < m->refs; i++) if (m->r[i].in == id && m->r[i].owns) { int h = m_height(m, m->r[i].owns); if (h > most) most = h; }
  return most + 1;
}

static int m_inside(model *m, uint64_t id, uint64_t ref_id)
{
  mcont *c = m_cont(m, id);
  for (; c->owner; c = m_cont(m, m_ref(m, c->owner)->in)) if (c->owner == ref_id) return 1;
  return 0;
}

static uint64_t m_total(const model *m, int obj)
{
  uint64_t n = 0;
  int i;
  for (i = 0; i < m->refs; i++) if (m->r[i].obj == obj) n += m->r[i].count;
  return n;
}

/* Learns about a copy the world made, and everything that came with it. */
static void m_learn(model *m, place *p, const ref *r, int obj, uint32_t count)
{
  mref *x;
  const ref *in;
  int k;
  CHECK(m->refs < REFS && r->count == count && r->obj == p->o[obj] && !m_ref(m, r->by_id.id));
  x = &m->r[m->refs++];
  memset(x, 0, sizeof *x);
  x->id = r->by_id.id;
  x->in = r->in->by_id.id;
  x->obj = obj;
  x->count = count;
  for (k = 0; k < KEYS; k++) x->v[k] = NONE;
  m_cont(m, x->in)->refs++;
  if (obj != BAG && obj != GOBLIN) { CHECK(!r->owns); return; }
  CHECK(r->owns && m->conts < CONTS);
  x->owns = r->owns->by_id.id;
  m->c[m->conts].id = x->owns;
  m->c[m->conts].owner = x->id;
  m->c[m->conts].refs = m->c[m->conts].fixed = 0;
  m->conts++;
  CHECK_U(r->owns->refs, obj == GOBLIN ? 3 : 0);
  for (in = r->owns->first; in; in = in->next) m_learn(m, p, in, in == r->owns->first ? COIN : CLOCK, in == r->owns->first ? 2 : 1);
}

static void m_forget(model *m, uint64_t id)
{
  mref *x = m_ref(m, id), copy = *x, *s;
  int i;
  if (copy.owns) {
    for (i = 0; i < m->refs;) if (m->r[i].in == copy.owns) { m_forget(m, m->r[i].id); i = 0; } else i++;
    for (i = 0; m->c[i].id != copy.owns; i++) { }
    m->c[i] = m->c[--m->conts];
  }
  m_cont(m, copy.in)->refs--;
  if (copy.by && (s = m_ref(m, copy.by)) != NULL && s->spawned) s->spawned--;
  x = m_ref(m, id);
  *x = m->r[--m->refs];
}

/* A player took it, with all that is inside. */
static void m_taken(model *m, mref *x)
{
  mref *s = x->by ? m_ref(m, x->by) : NULL;
  int i;
  if (s && s->spawned) s->spawned--;
  x->by = 0;
  for (i = 0; x->owns && i < m->refs; i++) if (m->r[i].in == x->owns) m_taken(m, &m->r[i]);
}

static int m_plain(const mref *x) { return !x->owns && !x->due && !x->by && !x->spawned; }

/* After a commit, equal stacks must have merged, and nothing else changed. */
static void m_merge(model *m, world *w)
{
  int i, k, j;
  for (i = 0; i < m->refs; i++) {
    mref *x = &m->r[i], *to = NULL;
    if (world_ref(w, x->id)) continue;
    CHECK(m_plain(x));
    for (k = 0; k < m->refs; k++) {
      mref *y = &m->r[k];
      if (y == x || y->in != x->in || y->obj != x->obj || !m_plain(y) || !world_ref(w, y->id)) continue;
      for (j = 0; j < KEYS && x->v[j] == y->v[j]; j++) { }
      if (j == KEYS) to = y;
    }
    CHECK(to != NULL);
    to->count += x->count;
    m_cont(m, x->in)->refs--;
    *x = m->r[--m->refs];
    i = -1;
  }
}

static void compare(model *m, place *p)
{
  world *w = &p->w;
  int i, k;
  char why[200];
  if (!world_check(w, why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
  for (i = 0; i < m->conts; i++) {
    container *c = world_container(w, m->c[i].id);
    CHECK_U(c ? c->refs : 0, m->c[i].refs);
    if (!m->c[i].fixed) CHECK(c && c->owner && c->owner->by_id.id == m->c[i].owner);
  }
  for (i = 0; i < m->refs; i++) {
    const mref *x = &m->r[i];
    const ref *r = world_ref(w, x->id);
    CHECK(r != NULL);
    CHECK(r->in->by_id.id == x->in && (r->owns ? r->owns->by_id.id : 0) == x->owns);
    CHECK(r->count == x->count && r->due_ms == x->due && r->spawned == x->spawned && r->spawner_id == x->by);
    CHECK(r->obj == p->o[x->obj]);
    for (k = 0; k < KEYS; k++) {
      const value *v = vtable_get(r->mods, keys[k], 1);
      CHECK((v ? (int)v->as.i : NONE) == x->v[k]);
    }
  }
  for (i = 0; i < FLOOR; i++) CHECK_U(p->o[i]->ref_total, m_total(m, i));
  CHECK_U(w->refs.count, m->refs);
}

static mref *any_ref(model *m) { return m->refs ? &m->r[test_below((uint64_t)m->refs)] : NULL; }

static unsigned long operations;

/* One random operation on both. The model says what the answer must be. */
static void random_op(model *m, place *p)
{
  world *w = &p->w;
  undo_mark mark = world_begin(w);
  mref *x = any_ref(m);
  mcont *c = &m->c[test_below((uint64_t)m->conts)];
  uint64_t cid = c->id;
  container *in = world_container(w, cid);
  ref *r = x ? world_ref(w, x->id) : NULL, *made = NULL;
  int refs_max = (int)w->cfg->v[CFG_OBJ_REFS_MAX], nest_max = (int)w->cfg->v[CFG_OBJ_NEST_MAX];
  int what = (int)test_below(12), obj = (int)test_below(CLOCK + 1);
  err want = ERR_OK, got = ERR_OK;
  if (!in) {
    location at = location_of_id(cid);
    err e = location_container(w, &at, &in);
    if (e != ERR_OK) { CHECK(e == ERR_NOMEM); world_rollback(w, mark); w->doom = e; return; }
  }
  if (what > 2 && !r) what = 0;
  if (m->refs > REFS - 40 && what <= 2) what = 3;
  switch (what) {
    case 0: case 1: case 2: {                                      /* create */
      uint32_t n = (uint32_t)test_below(4);
      int alone = obj == BAG || obj == GOBLIN || obj == CLOCK, room = refs_max - c->refs, lev = m_level(m, cid);
      const ref *next;
      uint32_t i;
      if (n == 0) want = ERR_ARG;
      else if (obj == SWORD && m_total(m, SWORD) + n > 9) want = ERR_FULL;
      else if ((obj == BAG || obj == GOBLIN) && lev + 1 > nest_max) want = ERR_DEPTH;
      else if ((alone ? (int)n : 1) > room) want = ERR_FULL;
      got = ref_create(w, in, p->o[obj], NULL, n, &made);
      if (got == ERR_OK) for (i = 0, next = made; i < (alone ? n : 1); i++, next = next->next) m_learn(m, p, next, obj, alone ? 1 : n);
      break;
    }
    case 3: got = ref_delete(w, r); m_forget(m, x->id); break;
    case 4: case 5: case 6:                                         /* move */
      if (x->in == cid) { got = ref_move(w, r, in); break; }
      if (x->owns && m_inside(m, cid, x->id)) want = ERR_DEPTH;
      else if (x->owns && m_level(m, cid) + m_height(m, x->owns) > nest_max) want = ERR_DEPTH;
      else if (c->refs >= refs_max) want = ERR_FULL;
      got = ref_move(w, r, in);
      if (got == ERR_OK) {
        uint64_t root = cid;
        m_cont(m, x->in)->refs--;
        c->refs++;
        x->in = cid;
        while (m_cont(m, root)->owner) root = m_ref(m, m_cont(m, root)->owner)->in;
        if (m_cont(m, root)->fixed == 2) m_taken(m, x);
      }
      break;
    case 7: {                                                       /* split */
      uint32_t n = (uint32_t)test_below(4);
      if (n == 0 || n >= x->count) want = ERR_ARG;
      else if (m_cont(m, x->in)->refs >= refs_max) want = ERR_FULL;
      got = ref_split(w, r, n, &made);
      if (got == ERR_OK) {
        int k;
        x->count -= n;
        m_learn(m, p, made, x->obj, n);
        for (k = 0; k < KEYS; k++) m->r[m->refs - 1].v[k] = x->v[k];
      }
      break;
    }
    case 8: case 9: {                                               /* set and unset */
      int k = (int)test_below(KEYS), v = test_below(3) ? (int)test_below(4) : NONE, k2, used = 0;
      int base = x->obj == SWORD && k == 0 ? 3 : NONE, store = v == base ? NONE : v, now = x->v[k] == NONE ? base : x->v[k];
      int same = v == now || (v == NONE && x->v[k] == NONE);
      str *key = str_new(keys[k], 1);
      value val = v == NONE ? val_nil() : val_int(v);
      for (k2 = 0; k2 < KEYS; k2++) used += x->v[k2] != NONE;
      if (!same && store != NONE && x->v[k] == NONE && used >= 2) want = ERR_LIMIT;
      else if (!same && x->count > 1 && m_cont(m, x->in)->refs >= refs_max) want = ERR_FULL;
      made = r;
      got = key ? ref_set(w, &made, key, &val) : ERR_NOMEM;
      str_unref(key);
      if (got == ERR_OK && !same) {
        mref *y = x;
        CHECK((made != r) == (x->count > 1));
        if (made != r) {
          int j;
          x->count--;
          m_learn(m, p, made, x->obj, 1);
          y = &m->r[m->refs - 1];
          for (j = 0; j < KEYS; j++) y->v[j] = x->v[j];
        }
        y->v[k] = store;
      }
      break;
    }
    case 10: {                                                      /* timers */
      uint64_t due = test_below(4) ? 1 + test_below(1000) : 0;
      int same = due == 0 && x->due == 0;
      if (!same && x->count > 1 && m_cont(m, x->in)->refs >= refs_max) want = ERR_FULL;
      made = r;
      got = ref_timer(w, &made, due);
      if (got == ERR_OK && !same) {
        if (made != r) {
          int j;
          x->count--;
          m_learn(m, p, made, x->obj, 1);
          for (j = 0; j < KEYS; j++) m->r[m->refs - 1].v[j] = x->v[j];
          x = &m->r[m->refs - 1];
        }
        x->due = due;
      }
      break;
    }
    default:                                                        /* spawn a coin */
      if (x->count > 1 || m_cont(m, x->in)->refs >= refs_max) { want = x->count > 1 ? ERR_OK : ERR_FULL; if (x->count > 1) break; }
      got = ref_spawn(w, r, p->o[COIN], NULL, &made);
      if (got == ERR_OK) {
        uint64_t id = x->id;
        x->spawned++;
        m_learn(m, p, made, COIN, 1);
        m->r[m->refs - 1].by = id;
      }
      break;
  }
  operations++;
  if (got == ERR_NOMEM) { world_rollback(w, mark); w->doom = ERR_NOMEM; return; }
  if (got != want) fprintf(stderr, "  operation %d: got %s, expected %s\n", what, err_text(got), err_text(want));
  CHECK(got == want);
  if (got == ERR_OK) world_commit(w, mark); else world_rollback(w, mark);
}

static void run_model(unsigned long wanted, int faults)
{
  static model m, saved, inner_saved;
  static const int spots[][2] = { { 0, 0 }, { 1, 1 }, { -1, -1 }, { -5, 4 } };
  place p;
  int i, round;
  unsigned undone = 0;
  CHECK_OK(place_open(&p));
  p.cfg.v[CFG_OBJ_REFS_MAX] = 12;
  p.cfg.v[CFG_OBJ_NEST_MAX] = 4;
  p.cfg.v[CFG_OBJ_MODS_MAX] = 2;
  memset(&m, 0, sizeof m);
  for (i = 0; i < 4; i++) {
    location at;
    at.x = spots[i][0];
    at.y = spots[i][1];
    at.z = 0;
    m.c[m.conts].id = location_id(ID_LOCATION, &at);
    m.c[m.conts++].fixed = 1;
  }
  for (i = 0; i < 2; i++) { m.c[m.conts].id = p.player[i].body->by_id.id; m.c[m.conts++].fixed = 2; }
  for (round = 0; operations < wanted; round++) {
    undo_mark outer = world_begin(&p.w);
    int n = 1 + (int)test_below(12), k;
    saved = m;
    p.w.doom = ERR_OK;
    if (faults) fault_arm(FAULT_ALLOC, 1 + test_below(60));
    for (i = 0; i < n && p.w.doom == ERR_OK; i++) {
      if (test_below(4)) { random_op(&m, &p); continue; }
      {
        undo_mark inner = world_begin(&p.w);
        int keep = (int)test_below(2);
        inner_saved = m;
        for (k = 0; k < 4 && p.w.doom == ERR_OK; k++) random_op(&m, &p);
        if (keep && p.w.doom == ERR_OK) world_commit(&p.w, inner);
        else { world_rollback(&p.w, inner); m = inner_saved; }
      }
    }
    if (faults) fault_arm(FAULT_ALLOC, 0);
    facts_clear(&p.w);
    if (p.w.doom == ERR_OK && test_below(5)) { world_commit(&p.w, outer); m_merge(&m, &p.w); }
    else { world_rollback(&p.w, outer); m = saved; undone++; }
    if (round % 16 == 0 || faults) compare(&m, &p);
  }
  CHECK(undone > 0);
  compare(&m, &p);
  place_close(&p);
}

/* --repeat 40 makes the ten million of step 4, each run with its own seed. */
static void t_random_ops(void) { run_model(250000, 0); }
static void t_random_faults(void) { run_model(50000, 1); }

/* Timers ------------------------------------------------------------------- */

static void t_timers(void)
{
  place p;
  world *w = &p.w;
  int i, live = 0;
  ref *r;
  uint64_t last = 0;
  undo_mark m;
  CHECK_OK(place_open(&p));
  m = world_begin(w);
  for (i = 0; i < 900; i++) CHECK_OK(ref_create(w, loc(&p, 1, 1), p.o[CLOCK], NULL, 1, &r));
  for (i = 0; i < 20000; i++) {
    ref *any = loc(&p, 1, 1)->first;
    int skip = (int)test_below(20);
    uint64_t due = test_below(3) ? 1 + test_below(50) : 0;
    while (skip-- && any->next) any = any->next;
    live += (due != 0) - (any->due_ms != 0);
    CHECK_OK(ref_timer(w, &any, due));
  }
  while ((r = timer_first(w)) != NULL) {
    CHECK(r->due_ms >= last);
    last = r->due_ms;
    CHECK_OK(ref_timer(w, &r, 0));
    live--;
  }
  CHECK_U(live, 0);
  world_commit(w, m);
  place_close(&p);
}

/* Every other test trusts world_check, so here it has to see through each lie. */
static const char *const lies[] = {
  "an undo mark is still open", "facts are still waiting", "a location is not in its chunk", "a location has an owner", "a container is not in the table", "a deleted container is still in use",
  "a container's list is broken", "a container's list is broken", "an empty stack", "a stack has something of its own", "a timer is not waiting", "a timer is not waiting", "a tag mask misses something",
  "an activity mask misses something", "a container has another owner", "a container's count is wrong", "a container's count is wrong", "a container cannot be reached", "a copy is in no container",
  "a player is not in place", "a player is not in their chunk", "a player is not in place", "a chunk's count is wrong", "a stored terrain does not match its location", "a copy of an unknown object", "timers are out of order", "a copy is in no container"
};

static void t_checker(void)
{
  const size_t row = test_row();
  char why[200] = "";
  stage g;
  world *w = &g.w;
  container *body, *here;
  ref *bag, *thing, *stack, *late, *ear;
  object other;
  pc *p;
  stage_basic(&g);
  stage_file(&g, "objects/ear.lua", "object { id = 'ear', tags = { 'ear' } }\nfunction on(self) end\nlisten { activity = 'ring', handler = 'on' }");
  stage_must_load(&g);
  (void)stage_run(&g, "local here = pc.location here:create('ear') here:set_terrain('floor', { wet = true }) here:create('thing', { n = 1 }):after(50) here:create('thing', { n = 2 }):after(90)\n"
                      "pc:create('bag') pc:create('thing', { n = 3 }) pc:create('thing', nil, 5)");
  if (!world_check(w, why, sizeof why)) { fprintf(stderr, "  %s\n", why); CHECK(0); }
  p = &g.who[0];
  body = p->body;
  here = p->home->at[chunk_index(&p->at)];
  bag = body->first;
  thing = bag->next;
  stack = thing->next;
  ear = here->first;
  late = ear->next;
  container_masks(w, here);
  CHECK(bag->owns && stack->count == 5 && late->due_ms && here->terrain && ear->obj->activity_mask);
#define LIE(change, back) do { change; if (world_check(w, why, sizeof why)) { fprintf(stderr, "  it did not notice: %s\n", lies[row]); CHECK(0); } back; } while (0)
  switch (row) {
    case 0: LIE(w->log.depth++, w->log.depth--); break;
    case 1: LIE(w->fact_count++, w->fact_count--); break;
    case 2: LIE(p->home->at[here->loc] = body, p->home->at[here->loc] = here); break;
    case 3: LIE(here->owner = bag, here->owner = NULL); break;
    case 4: LIE(idmap_remove(&w->containers, &bag->owns->by_id), idmap_add(&w->containers, &bag->owns->by_id)); break;
    case 5: LIE(body->gone = 1, body->gone = 0); break;
    case 6: LIE(thing->prev = NULL, thing->prev = bag); break;
    case 7: LIE(thing->in = here, thing->in = body); break;
    case 8: LIE(thing->count = 0, thing->count = 1); break;
    case 9: LIE(bag->count = 2, bag->count = 1); break;
    case 10: LIE(thing->due_ms = 5, thing->due_ms = 0); break;
    case 11: { uint64_t due = late->due_ms; LIE(late->due_ms = 0, late->due_ms = due); break; }
    case 12: { uint64_t mask = here->tag_mask; LIE(here->tag_mask = 0, here->tag_mask = mask); break; }
    case 13: { uint64_t mask = here->activity_mask; LIE(here->activity_mask = 0, here->activity_mask = mask); break; }
    case 14: LIE(bag->owns->owner = thing, bag->owns->owner = bag); break;
    case 15: LIE(body->refs++, body->refs--); break;
    case 16: LIE(body->last = thing, body->last = stack); break;
    case 17: { container *in = bag->owns; LIE(bag->owns = NULL, bag->owns = in); break; }
    case 18: LIE((stack->prev->next = NULL, body->last = thing, body->refs--), (thing->next = stack, body->last = stack, body->refs++)); break;
    case 19: LIE(p->gone = 1, p->gone = 0); break;
    case 20: { pc *first = p->home->pcs; LIE(p->home->pcs = NULL, p->home->pcs = first); break; }
    case 21: LIE(body->player = NULL, body->player = p); break;
    case 22: LIE(p->home->refs++, p->home->refs--); break;
    case 23: { ref *was = here->terrain; LIE(was->in = body, was->in = here); break; }
    case 24: { object *was = thing->obj; other = *was; LIE(thing->obj = &other, thing->obj = was); break; }
    case 25: { ref *top = w->timers; uint64_t due = top->due_ms; LIE(top->due_ms += 10000000, top->due_ms = due); break; }
    default: { ref *top = w->timers, *in = here->first->next; uint64_t due = top->due_ms; CHECK(top == in); LIE((here->first->next = in->next, in->next->prev = here->first, here->refs--, top->due_ms = 0), (top->due_ms = due, here->refs++, in->next->prev = in, here->first->next = in)); break; }
  }
  if (strncmp(why, lies[row], strlen(lies[row])) != 0) { fprintf(stderr, "  it says: %s\n  and not: %s\n", why, lies[row]); CHECK(0); }
  if (!world_check(w, why, sizeof why)) { fprintf(stderr, "  %s\n", why); CHECK(0); }
  stage_close(&g);
}

/* The last location on each side is a part of the world, and the next one is not. */
static void t_edges(void)
{
  static const int32_t limits[3] = { WORLD_XY_LIMIT, WORLD_XY_LIMIT, WORLD_Z_LIMIT };
  size_t row = test_row(), axis = row / 8, i;
  int32_t v[3], at[8];
  location p, to;
  at[0] = -limits[axis]; at[1] = at[0] + 1; at[2] = limits[axis] - 1; at[3] = at[2] - 1;      /* inside */
  at[4] = at[0] - 1; at[5] = at[2] + 1; at[6] = -2147483647 - 1; at[7] = 2147483647;          /* outside */
  for (i = 0; i < 3; i++) v[i] = i == axis ? at[row % 8] : 0;
  p.x = v[0]; p.y = v[1]; p.z = v[2];
  CHECK(location_valid(&p) == (row % 8 < 4));
  if (row % 8 < 4) {
    int dir, over = 0;
    to = location_of_id(location_id(ID_TERRAIN, &p));
    CHECK(location_same(&p, &to));
    for (dir = 0; dir < DIR_COUNT; dir++) if (!location_step(&p, dir, &to)) over++;
    CHECK_U(over, (row % 8) % 2 ? 0 : axis < 2 ? 3 : 1);
  }
}

const test_case suite_world[] = {
  { "edges", t_edges, T_ROWS(24) },
  { "checker", t_checker, T_ROWS(ARRAY_LEN(lies)) },
  { "ids", t_ids, 0 },
  { "stacks", t_stacks, T_SWEEP },
  { "overflow", t_overflow, 0 },
  { "nesting", t_nesting, 0 },
  { "undo_all", t_undo_all, 0 },
  { "spawner", t_spawner, 0 },
  { "objects", t_objects, 0 },
  { "timers", t_timers, 0 },
  { "random_ops", t_random_ops, 0 },
  { "random_faults", t_random_faults, 0 },
  { NULL, NULL, 0 }
};
