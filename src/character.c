/* SPDX-License-Identifier: GPL-2.0-only */
#include "character.h"

#include <string.h>

#include "log.h"
#include "platform_time.h"

character *character_of(pc *p) { return (character *)(void *)p; }

void characters_init(characters *cs, world *w, db *d, store *s)
{
  cs->w = w;
  cs->d = d;
  cs->s = s;
  link_init(&cs->resting);
}

static void forget(character *c)
{
  link_remove(&c->p.dirty);
  link_remove(&c->p.all);
  link_remove(&c->rest);
  str_unref(c->p.name);
  mem_free(c);
}

static void forget_all_of(characters *cs, character *c)
{
  if (c->p.body) { c->p.body->player = NULL; container_discard(cs->w, c->p.body); }
  forget(c);
}

#define EACH_RESTING(cs, l) for (l = (cs)->resting.next; l != &(cs)->resting; l = l->next)
#define RESTING(l) LINK_OWNER(character, rest, l)

void characters_tidy(characters *cs)
{
  link *l = cs->resting.next;
  while (l != &cs->resting) {
    character *c = RESTING(l);
    l = l->next;
    if (c->p.dirty.next || cs->s->in_flight || cs->s->failed) continue;
    if (c->p.body && !store_has(cs->s, c->p.body)) continue;
    forget_all_of(cs, c);
  }
}

void characters_free(characters *cs)
{
  if (!cs->w) return;
  while (!link_empty(&cs->resting)) forget_all_of(cs, RESTING(cs->resting.next));
  memset(cs, 0, sizeof *cs);
}

static character *find_resting(const characters *cs, uint64_t id)
{
  link *l;
  EACH_RESTING(cs, l) if (RESTING(l)->p.by_id.id == id) return RESTING(l);
  return NULL;
}

/* Names -------------------------------------------------------------------- */

static int same_name(const char *a, const char *b, size_t n)
{
  size_t i;
  for (i = 0; i < n; i++) if ((a[i] | 32) != (b[i] | 32)) return 0;    /* names are letters only */
  return 1;
}

int character_name_free(const characters *cs, const char *p, size_t n)
{
  link *l;
  db_rows q;
  err e;
  if (world_find_pc(cs->w, p, n)) return 0;
  /* Of a deleted one the database knows best: the name is free once that is stored. */
  EACH_RESTING(cs, l) if (!RESTING(l)->p.deleted && RESTING(l)->p.name->len == n && same_name(RESTING(l)->p.name->data, p, n)) return 0;
  db_ask(&q, db_main(cs->d), READ_CHARACTER_NAMED);
  db_ask_text(&q, p, n);
  e = db_next(&q);
  db_end(&q);
  return e == ERR_NOT_FOUND;
}

/* Making ------------------------------------------------------------------- */

typedef struct making { world *w; const character_plan *plan; character *c; } making;

static err make(void *ctx)
{
  making *m = ctx;
  const character_plan *plan = m->plan;
  pc *p = &m->c->p;
  uint32_t i;
  err e = container_new(m->w, CONT_CHARACTER, &p->body);
  if (e != ERR_OK) return e;
  p->body->version = plan->version;
  p->by_id.id = p->body->by_id.id;
  m->w->actor = p->by_id.id;                              /* it is the one who enters */
  /* In the world first: the handlers of what it carries may ask where it is. */
  e = pc_enter(m->w, p, &plan->start);
  for (i = 0; i < plan->supply_count && e == ERR_OK; i++) {
    const supply *s = &plan->supplies[i];
    object *o = object_find(m->w, s->object->data, s->object->len);
    ref *r;
    if (!o || !o->has_def) return ERR_NOT_FOUND;
    e = ref_create(m->w, p->body, o, s->mods, s->count, &r);
  }
  return e;
}

static void owned_by(character *c, const account *owner, session *user)
{
  c->p.account_id = owner->id;
  c->p.level = owner->level;
  c->p.muted_until = owner->muted_until;
  c->p.user = user;
  c->lost_ms = 0;
  c->leaving = 0;
}

err character_make(characters *cs, const character_plan *plan, character **out)
{
  making m;
  err e;
  *out = NULL;
  if (!character_name_free(cs, plan->name->data, plan->name->len)) return ERR_EXISTS;
  m.w = cs->w;
  m.plan = plan;
  m.c = mem_zalloc(MEM_WORLD, sizeof *m.c);
  if (!m.c) return ERR_NOMEM;
  m.c->p.name = str_ref(plan->name);
  m.c->p.is_new = 1;
  m.c->p.created_at = time_wall_sec();
  owned_by(m.c, plan->owner, plan->user);
  e = world_command(cs->w, 0, 0, make, &m);
  if (e != ERR_OK) { forget(m.c); return e; }
  *out = m.c;
  return ERR_OK;
}

/* Coming and going --------------------------------------------------------- */

/* What is wrong with a row of READ_CHARACTER_BY_ID, or NULL. */
static const char *row_problem(const db_rows *q, location *at)
{
  size_t n;
  const char *name = db_text(q, 7, &n);
  int64_t v[3];
  int i;
  for (i = 0; i < 3; i++) v[i] = db_int(q, 2 + i);
  at->x = (int32_t)v[0];
  at->y = (int32_t)v[1];
  at->z = (int32_t)v[2];
  if (!player_name_valid(name, n)) return "has a name that is not possible";
  if (!db_int(q, 8)) return "has no account, or a container that is not its own";
  for (i = 0; i < 3; i++) if (v[i] < -WORLD_XY_LIMIT || v[i] >= WORLD_XY_LIMIT) return "is outside of the world";
  return location_valid(at) ? NULL : "is outside of the world";
}

err character_check(db_conn *c, buffer *report)
{
  findings f;
  db_rows q;
  err e;
  memset(&f, 0, sizeof f);
  f.report = report;
  (void)strcpy(f.where, "characters");
  db_ask(&q, c, READ_ALL_CHARACTERS);
  while ((e = db_next(&q)) == ERR_OK) {
    location at;
    const char *what = row_problem(&q, &at);
    if (what) found_wrong(&f, what, (uint64_t)db_int(&q, 0));
  }
  db_end(&q);
  return findings_end(&f, e);
}

/* Reads one that is not in memory; it then rests. */
static err load(characters *cs, uint64_t account_id, uint64_t id, character **out)
{
  character *c;
  db_rows q;
  err e;
  *out = NULL;
  c = mem_zalloc(MEM_WORLD, sizeof *c);
  if (!c) return ERR_NOMEM;
  db_ask(&q, db_main(cs->d), READ_CHARACTER_BY_ID);
  db_ask_int(&q, (int64_t)id);
  e = db_next(&q);
  if (e == ERR_OK) {
    size_t n;
    const char *name = db_text(&q, 7, &n);
    c->p.by_id.id = id;
    c->p.account_id = (uint64_t)db_int(&q, 1);
    c->p.created_at = db_int(&q, 5);
    c->p.played_at = db_int(&q, 6);
    if (c->p.account_id != account_id) e = ERR_NOT_FOUND;
    else if (row_problem(&q, &c->p.at)) e = ERR_CORRUPT;
    if (e == ERR_OK) { c->p.name = str_new(name, n); if (!c->p.name) e = ERR_NOMEM; }
  }
  db_end(&q);
  if (e == ERR_OK) e = store_load_body(cs->s, id, &c->p);
  if (e != ERR_OK) { forget(c); return e; }
  link_add(&cs->resting, &c->rest);
  *out = c;
  return ERR_OK;
}

static err find(characters *cs, uint64_t account_id, uint64_t id, character **out)
{
  *out = find_resting(cs, id);
  if (!*out) return world_pc(cs->w, id) ? ERR_BUSY : load(cs, account_id, id, out);
  return (*out)->p.account_id == account_id && !(*out)->p.deleted ? ERR_OK : ERR_NOT_FOUND;
}

typedef struct going { world *w; pc *p; } going;

static err enter(void *ctx)
{
  going *g = ctx;
  location at = g->p->at;
  g->w->actor = g->p->by_id.id;
  return pc_enter(g->w, g->p, &at);
}

static err leave(void *ctx) { going *g = ctx; return pc_leave(g->w, g->p); }

err character_play(characters *cs, const account *owner, uint64_t id, session *user, character **out)
{
  character *c;
  going g;
  err e = find(cs, owner->id, id, &c);
  *out = NULL;
  if (e != ERR_OK) return e;
  owned_by(c, owner, user);
  g.w = cs->w;
  g.p = &c->p;
  e = world_command(cs->w, 0, 0, enter, &g);
  if (e != ERR_OK) { c->p.user = NULL; return e; }        /* it goes on resting */
  link_remove(&c->rest);
  *out = c;
  return ERR_OK;
}

void character_leave(characters *cs, character *c)
{
  going g;
  err e;
  g.w = cs->w;
  g.p = &c->p;
  e = world_command(cs->w, 0, 0, leave, &g);
  if (e != ERR_OK) {
    /* Whatever a handler did wrong, the player is not kept for it. */
    log_warn("%s left the world without anybody hearing of it: %s", c->p.name->data, err_text(e));
    pc_remove(cs->w, &c->p);
  }
  c->p.user = NULL;
  c->p.played_at = time_wall_sec();
  c->leaving = 0;
  c->lost_ms = 0;
  link_add(&cs->resting, &c->rest);
}

static err delete(void *ctx) { going *g = ctx; return body_delete(g->w, g->p->body); }

err character_delete(characters *cs, uint64_t account_id, uint64_t id)
{
  character *c;
  going g;
  err e = find(cs, account_id, id, &c);
  if (e != ERR_OK) return e;
  g.w = cs->w;
  g.p = &c->p;
  e = world_command(cs->w, 0, 0, delete, &g);
  if (e != ERR_OK) return e;
  c->p.body = NULL;
  c->p.deleted = 1;
  if (c->p.is_new) link_remove(&c->p.dirty); else pc_dirty(cs->w, &c->p);
  return ERR_OK;
}

int character_is_gone(characters *cs, uint64_t id) { characters_tidy(cs); return !find_resting(cs, id); }

character *character_playing(const characters *cs, uint64_t account_id)
{
  link *l;
  for (l = cs->w->all_pcs.next; l != &cs->w->all_pcs; l = l->next) {
    pc *p = LINK_OWNER(pc, all, l);
    if (p->account_id == account_id) return character_of(p);
  }
  return NULL;
}

/* For administration ------------------------------------------------------- */

static void describe(const pc *p, int online, character_info *out)
{
  out->id = p->by_id.id;
  out->account_id = p->account_id;
  strcpy(out->name, p->name->data);
  out->at = p->at;
  out->played_at = online ? time_wall_sec() : p->played_at;
  out->online = online;
}

err character_named(const characters *cs, const char *p, size_t n, character_info *out)
{
  const pc *there = world_find_pc(cs->w, p, n);
  const link *l;
  db_rows q;
  size_t len;
  const char *name;
  err e;
  memset(out, 0, sizeof *out);
  if (there) { describe(there, 1, out); return ERR_OK; }
  EACH_RESTING(cs, l) {
    const pc *r = &RESTING(l)->p;
    if (!r->deleted && r->name->len == n && same_name(r->name->data, p, n)) { describe(r, 0, out); return ERR_OK; }
  }
  db_ask(&q, db_main(cs->d), READ_CHARACTER_NAMED);
  db_ask_text(&q, p, n);
  e = db_next(&q);
  name = e == ERR_OK ? db_text(&q, 7, &len) : NULL;
  if (e == ERR_OK && (len > PLAYER_NAME_MAX || db_int(&q, 0) <= 0)) e = ERR_CORRUPT;
  if (e == ERR_OK) {
    memcpy(out->name, name, len);
    out->id = (uint64_t)db_int(&q, 0);
    out->account_id = (uint64_t)db_int(&q, 1);
    out->at.x = (int32_t)db_int(&q, 2);
    out->at.y = (int32_t)db_int(&q, 3);
    out->at.z = (int32_t)db_int(&q, 4);
    out->played_at = db_int(&q, 6);
  }
  db_end(&q);
  /* What is in memory is newer: it is deleted, or has another name by now. */
  if (e == ERR_OK && (find_resting(cs, out->id) || world_pc(cs->w, out->id))) e = ERR_NOT_FOUND;
  return e;
}

err character_fetch(characters *cs, uint64_t account_id, uint64_t id, character **out)
{
  pc *p = world_pc(cs->w, id);
  if (!p) return find(cs, account_id, id, out);
  *out = character_of(p);
  return p->account_id == account_id ? ERR_OK : ERR_NOT_FOUND;
}

err character_rename(characters *cs, character *c, const char *p, size_t n)
{
  str *name = str_new(p, n);
  if (!name) return ERR_NOMEM;
  str_unref(c->p.name);
  c->p.name = name;
  pc_dirty(cs->w, &c->p);
  return ERR_OK;
}

void character_give_to(characters *cs, character *c, uint64_t account_id)
{
  ASSERT(c->p.gone);
  c->p.account_id = account_id;
  pc_dirty(cs->w, &c->p);
}

void character_put_at(characters *cs, character *c, const location *at)
{
  ASSERT(c->p.gone);
  c->p.at = *at;
  pc_dirty(cs->w, &c->p);
}

/* Listing ------------------------------------------------------------------ */

static void add_row(character_row *out, size_t max, size_t *n, uint64_t id, const char *name, size_t len, int64_t played_at)
{
  size_t i;
  if (len > PLAYER_NAME_MAX) return;
  for (i = 0; i < *n; i++) if (out[i].id == id) return;
  if (*n == max) return;
  memset(&out[*n], 0, sizeof out[*n]);
  out[*n].id = id;
  out[*n].played_at = played_at;
  memcpy(out[*n].name, name, len);
  ++*n;
}

err characters_of(const characters *cs, uint64_t account_id, character_row *out, size_t max, size_t *n)
{
  db_rows q;
  const link *l;
  const character *there = character_playing(cs, account_id);
  err e;
  *n = 0;
  db_ask(&q, db_main(cs->d), READ_CHARACTERS_OF);
  db_ask_int(&q, (int64_t)account_id);
  while ((e = db_next(&q)) == ERR_OK) {
    size_t len;
    const char *name = db_text(&q, 1, &len);
    uint64_t id = (uint64_t)db_int(&q, 0);
    const character *c = find_resting(cs, id);
    if (!c && there && there->p.by_id.id == id) c = there;
    /* What is in memory is newer: it may be deleted, renamed or somebody else's by now. */
    if (!c) add_row(out, max, n, id, name, len, db_int(&q, 2));
    else if (!c->p.deleted && c->p.account_id == account_id) add_row(out, max, n, id, c->p.name->data, c->p.name->len, db_int(&q, 2));
  }
  db_end(&q);
  if (e != ERR_NOT_FOUND) return e;
  /* The newest may not be stored yet. */
  if (there) add_row(out, max, n, there->p.by_id.id, there->p.name->data, there->p.name->len, time_wall_sec());
  EACH_RESTING(cs, l) {
    const character *c = RESTING(l);
    if (c->p.account_id == account_id && !c->p.deleted) add_row(out, max, n, c->p.by_id.id, c->p.name->data, c->p.name->len, time_wall_sec());
  }
  return ERR_OK;
}
