/* SPDX-License-Identifier: GPL-2.0-only */
#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blob.h"
#include "log.h"
#include "platform_time.h"
#include "random.h"

#define NEST_MAX 64u
#define QUIET_SAVE_MS 60000u                   /* the clock is saved this often when nothing happens */

/* Loading ------------------------------------------------------------------ */

typedef struct loading { store *s; container *in; chunk *home; unsigned depth; } loading;

static err load_container(store *s, uint64_t id, ref *owner, unsigned depth, uint64_t *left_ms, container **out);

static err restore(void *ctx, unsigned loc, const stored_ref *v)
{
  loading *l = ctx;
  world *w = l->s->w;
  container *in = l->in;
  ref r, *made;
  object *o = object_by_id(w, v->obj);
  err e = ERR_OK;
  /* A number that was never given out, or is in use, means that something was
   * changed from outside. Taking it in would confuse two things for good. */
  if (!o || world_ref(w, v->id)) return ERR_CORRUPT;
  if (!v->terrain && (v->id >= w->next_id || (v->id < FIRST_FREE_ID && !(in && in->by_id.id == WORLD_DATA_CONTAINER)))) return ERR_CORRUPT;
  if (l->home) {
    location at = chunk_location(l->home, loc);
    in = l->home->at[loc];
    if (v->terrain && (v->id != location_id(ID_TERRAIN, &at) || v->obj != l->home->terrain[loc])) return ERR_CORRUPT;
    if (!in) e = location_restore(w, l->home, loc, &in);
    if (e != ERR_OK) return e;
  }
  memset(&r, 0, sizeof r);
  r.by_id.id = v->id;
  r.obj = o;
  r.count = v->count;
  r.spawned = v->spawned;
  r.mods = v->mods;
  r.spawner_id = v->spawner_id;
  r.spawner_location = v->spawner_location;
  r.due_ms = v->due_ms;
  r.timer_by = v->timer_by;
  r.terrain = v->terrain;
  e = ref_restore(w, in, &r, &made);
  if (e == ERR_OK && v->owns) {
    uint64_t left;
    container *c;
    if (l->depth >= NEST_MAX || world_container(w, v->owns) || v->owns >= w->next_id) return ERR_CORRUPT;
    e = load_container(l->s, v->owns, made, l->depth + 1, &left, &c);
  }
  return e;
}

/* One that cannot be read is there, but empty and closed: it is never changed
 * and never saved, so that it can still be repaired. */
static err load_container(store *s, uint64_t id, ref *owner, unsigned depth, uint64_t *left_ms, container **out)
{
  world *w = s->w;
  container *c;
  db_rows q;
  buffer data;
  loading l;
  err e;
  int kind = CONT_NONE;
  uint64_t stored_owner = 0;
  *out = NULL;
  *left_ms = 0;
  buf_init(&data, MEM_DB, 0);
  c = mem_zalloc(MEM_WORLD, sizeof *c);
  if (!c) return ERR_NOMEM;
  db_ask(&q, db_main(s->d), READ_CONTAINER);
  db_ask_int(&q, (int64_t)id);
  e = db_next(&q);
  if (e == ERR_OK) {
    size_t n;
    const char *p = db_text(&q, 3, &n);
    kind = (int)db_int(&q, 0);
    stored_owner = (uint64_t)db_int(&q, 1);
    c->version = (uint32_t)db_int(&q, 2);
    buf_add(&data, p, n);                      /* the statement is needed again for what is inside */
    e = buf_err(&data);
  }
  db_end(&q);
  if (e != ERR_OK && e != ERR_NOT_FOUND && e != ERR_CORRUPT) { buf_free(&data); mem_free(c); return e; }
  c->by_id.id = id;
  c->kind = (uint8_t)(kind == CONT_CHARACTER ? CONT_CHARACTER : CONT_LOCATION);
  c->stored = e == ERR_OK;
  c->mask_epoch = w->mask_epoch;
  c->owner = owner;
  if (owner) owner->owns = c;
  idmap_add(&w->containers, &c->by_id);
  if (e == ERR_OK && ((kind != CONT_CHARACTER && kind != CONT_LOCATION) || stored_owner != (owner ? owner->by_id.id : 0))) e = ERR_CORRUPT;
  l.s = s;
  l.in = c;
  l.home = NULL;
  l.depth = depth;
  if (e == ERR_OK) e = blob_get_container(data.data, data.len, id, left_ms, restore, &l);
  buf_free(&data);
  if (e == ERR_NOT_FOUND || e == ERR_CORRUPT) {
    c->owner = NULL;                           /* empty it, but keep the record */
    container_discard(w, c);
    if (owner) owner->owns = NULL;
    c = mem_zalloc(MEM_WORLD, sizeof *c);
    if (!c) return ERR_NOMEM;
    c->by_id.id = id;
    c->kind = (uint8_t)(kind == CONT_CHARACTER ? CONT_CHARACTER : CONT_LOCATION);
    c->broken = c->stored = 1;
    c->mask_epoch = w->mask_epoch;
    c->owner = owner;
    if (owner) owner->owns = c;
    idmap_add(&w->containers, &c->by_id);
    log_error("container %lu cannot be read; it stays closed until it is repaired", UL(id));
    e = ERR_OK;
  }
  *out = c;                                    /* on another error the caller discards it with its owner */
  return e;
}

static err load_chunk(void *ctx, world *w, chunk *c)
{
  store *s = ctx;
  db_rows q;
  buffer data;
  loading l;
  unsigned i;
  err e;
  buf_init(&data, MEM_DB, 0);
  db_ask(&q, db_main(s->d), READ_CHUNK);
  db_ask_int(&q, c->cx);
  db_ask_int(&q, c->cy);
  db_ask_int(&q, c->cz);
  e = db_next(&q);
  if (e == ERR_OK) {
    size_t n;
    const char *p = db_text(&q, 0, &n);
    buf_add(&data, p, n);
    e = buf_err(&data);
  }
  db_end(&q);
  if (e == ERR_OK) {
    l.s = s;
    l.in = NULL;
    l.home = c;
    l.depth = 0;
    c->stored = 1;
    e = blob_get_chunk(data.data, data.len, c->cx, c->cy, c->cz, c->terrain, c->region, restore, &l);
    for (i = 0; i < CHUNK_LOCATIONS && e == ERR_OK; i++)
      if ((c->terrain[i] && !object_by_id(w, c->terrain[i])) || (c->region[i] && !object_by_id(w, c->region[i]))) e = ERR_CORRUPT;
  }
  buf_free(&data);
  if (e != ERR_CORRUPT) return e;
  for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->at[i]) container_discard(w, c->at[i]);
  memset(c->terrain, 0, sizeof c->terrain);
  memset(c->region, 0, sizeof c->region);
  log_error("the chunk at (%ld, %ld, %ld) cannot be read; it stays closed until it is repaired", (long)c->cx * CHUNK_SIDE, (long)c->cy * CHUNK_SIDE, (long)c->cz);
  return ERR_CORRUPT;
}

err store_load_body(store *s, uint64_t container_id, pc *p)
{
  container *c;
  uint64_t left;
  err e;
  p->body = NULL;
  if (world_container(s->w, container_id)) return ERR_EXISTS;
  e = load_container(s, container_id, NULL, 0, &left, &c);
  if (e == ERR_OK && (c->broken || c->kind != CONT_CHARACTER)) e = ERR_CORRUPT;
  if (e != ERR_OK) {
    if (c) container_discard(s->w, c);
    return e;
  }
  container_hold(s->w, c);
  p->body = c;
  c->player = p;
  p->gone = 1;
  /* It never left when the server went down with it: it was away since then. */
  p->left_ms = left ? left : s->start_ms;
  return ERR_OK;
}

/* Opening ------------------------------------------------------------------ */

/* Half of all numbers. No world gets there in its lifetime, and what is left lasts as long again. */
#define COUNTER_MAX ((int64_t)1 << 61)

#define FIRST_IMPORT "first_import"     /* only there while it goes on, or did, over several batches */

enum { SEEN_NEXT_ID = 1, SEEN_TIME = 2, SEEN_BOTH = 3 };

/* Which counter a row of READ_META holds, 0 for something else, and whether its value can be. */
static int counter_of(const db_rows *q, int64_t *v, int *possible)
{
  size_t n;
  const char *key = db_text(q, 0, &n);
  int which = n == 7 && memcmp(key, "next_id", 7) == 0 ? SEEN_NEXT_ID : n == 13 && memcmp(key, "world_time_ms", 13) == 0 ? SEEN_TIME : 0;
  *v = db_int(q, 1);
  *possible = !which || (*v >= (which == SEEN_NEXT_ID ? (int64_t)FIRST_FREE_ID : 1) && *v <= COUNTER_MAX);
  return which;
}

static int is_first_import(const db_rows *q)
{
  size_t n;
  const char *key = db_text(q, 0, &n);
  return n == sizeof FIRST_IMPORT - 1 && memcmp(key, FIRST_IMPORT, n) == 0;
}

static err read_counters(store *s, buffer *why)
{
  db_rows q;
  err e;
  int seen = 0;
  db_ask(&q, db_main(s->d), READ_META);
  while ((e = db_next(&q)) == ERR_OK) {
    int64_t v;
    int possible, which = counter_of(&q, &v, &possible);
    if (!possible) { e = ERR_CORRUPT; break; }
    if (which == SEEN_NEXT_ID) s->w->next_id = (uint64_t)v;
    if (which == SEEN_TIME) s->w->now_ms = (uint64_t)v;
    if (!which && is_first_import(&q)) s->importing = s->importing_saved = v != 0;
    seen |= which;
  }
  db_end(&q);
  if (e == ERR_NOT_FOUND) {
    /* Without them, or with old ones, numbers would be given out a second time. */
    db_ask(&q, db_main(s->d), READ_IN_USE);
    e = db_next(&q);
    if (e == ERR_OK && (db_int(&q, 0) >= (int64_t)s->w->next_id || (seen != SEEN_BOTH && (db_int(&q, 0) || db_int(&q, 1))))) e = ERR_CORRUPT;
    db_end(&q);
  }
  if (e == ERR_OK) return ERR_OK;
  buf_addf(why, "the counters of the world cannot be read: %s\n", err_text(e));
  if (e == ERR_CORRUPT) buf_add_z(why, "put a backup in its place, or repair next_id and world_time_ms in the table meta with the sqlite3 program\n");
  return e;
}

/* What is wrong with a row of READ_OBJECTS, or NULL. */
static const char *object_problem(const db_rows *q)
{
  size_t n;
  const char *name = db_text(q, 1, &n);
  int64_t id = db_int(q, 0);
  if (id < 1 || id >= 0xffffffffL) return "has a number that is not possible";
  if (!object_name_valid(name, n)) return "has a name that is not possible";
  if ((id == WORLD_DATA_OBJECT) != (n == sizeof WORLD_DATA_NAME - 1 && memcmp(name, WORLD_DATA_NAME, n) == 0)) return "has the number or the name of " WORLD_DATA_NAME;
  return db_int(q, 2) < 0 ? "has less than no copies" : NULL;
}

static err read_objects(store *s, buffer *why)
{
  db_rows q;
  err e;
  int any = 0;
  db_ask(&q, db_main(s->d), READ_OBJECTS);
  while ((e = db_next(&q)) == ERR_OK) {
    size_t n;
    const char *name = db_text(&q, 1, &n);
    object *o;
    any = 1;
    if (object_problem(&q)) { e = ERR_CORRUPT; break; }
    e = object_add(s->w, (uint32_t)db_int(&q, 0), name, n, &o);
    if (e == ERR_EXISTS) e = ERR_CORRUPT;
    if (e != ERR_OK) break;
    o->ref_total = (uint64_t)db_int(&q, 2);
  }
  db_end(&q);
  if (e == ERR_NOT_FOUND && !any) {            /* fine for a new world; what is stored would else get the numbers of other objects */
    db_ask(&q, db_main(s->d), READ_IN_USE);
    e = db_next(&q);
    if (e == ERR_OK && (db_int(&q, 0) || db_int(&q, 1))) e = ERR_CORRUPT; else if (e == ERR_OK) e = ERR_NOT_FOUND;
    db_end(&q);
  }
  if (e == ERR_NOT_FOUND) return ERR_OK;
  buf_addf(why, "the list of objects cannot be read: %s\n", err_text(e));
  if (e == ERR_CORRUPT) buf_add_z(why, "put a backup in its place, or repair the table objects with the sqlite3 program\n");
  return e;
}

err store_open(store *s, world *w, db *d, buffer *why)
{
  container *data;
  uint64_t left;
  err e;
  memset(s, 0, sizeof *s);
  s->w = w;
  s->d = d;
  e = idmap_init(&s->placed, MEM_DB);
  if (e != ERR_OK) { buf_add_z(why, "out of memory\n"); return e; }
  e = read_counters(s, why);
  if (e == ERR_OK) e = read_objects(s, why);
  s->start_ms = w->now_ms;
  if (e == ERR_OK && object_by_id(w, WORLD_DATA_OBJECT)) {
    e = load_container(s, WORLD_DATA_CONTAINER, NULL, 0, &left, &data);
    if (e != ERR_OK) buf_addf(why, "world.data cannot be read: %s\n", err_text(e));
  }
  if (e != ERR_OK) { store_close(s); return e; }
  w->load_chunk = load_chunk;
  w->store = s;
  s->saved_ms = s->looked_ms = time_mono_ms();
  return ERR_OK;
}

static void forget_placement(store *s, placement *p)
{
  idmap_remove(&s->placed, &p->by_id);
  str_unref(p->map);
  str_unref(p->object);
  mem_free(p);
}

void store_close(store *s)
{
  if (!s->w) return;
  while (s->placed_first) { placement *p = s->placed_first; s->placed_first = p->next; forget_placement(s, p); }
  idmap_free(&s->placed);
  db_job_free(s->failed);
  if (s->w->store == s) { s->w->store = NULL; s->w->load_chunk = NULL; }
  memset(s, 0, sizeof *s);
}

int store_is_new(store *s)
{
  db_rows q;
  err e;
  if (s->importing) return 1;
  db_ask(&q, db_main(s->d), READ_ANY_CHUNK);
  e = db_next(&q);
  db_end(&q);
  return e == ERR_NOT_FOUND;
}

void store_importing(store *s, int on) { s->importing = on; }

/* Saving ------------------------------------------------------------------- */

static void put_blob(db_job *j, err (*make)(const void *what, buffer *out), const void *what)
{
  buffer b;
  err e;
  buf_init(&b, MEM_DB, 0);
  e = make(what, &b);
  if (e == ERR_OK) db_put_blob(j, b.data, b.len); else if (j->ops.failed == ERR_OK) j->ops.failed = e;
  buf_free(&b);
}

static err make_container(const void *c, buffer *out) { return blob_put_container(c, out); }
static err make_chunk(const void *c, buffer *out) { return blob_put_chunk(c, out); }

static void put_counter(db_job *j, const char *name, uint64_t v)
{
  db_put(j, WRITE_META_PUT);
  db_put_text(j, name, strlen(name));
  db_put_int(j, (int64_t)v);
}

#define EACH(l, head) for (l = (head).next; l != &(head); l = l->next)

err store_collect(store *s, db_job *j)
{
  world *w = s->w;
  const link *l;
  const placement *p;
  ASSERT(!s->in_flight);
  EACH(l, w->dirty_objects) {
    const object *o = LINK_OWNER(const object, dirty, l);
    db_put(j, WRITE_OBJECT_PUT);
    db_put_int(j, (int64_t)o->by_id.id);
    db_put_text(j, o->name->data, o->name->len);
    db_put_int(j, (int64_t)o->ref_total);
  }
  EACH(l, w->dirty_containers) {
    const container *c = LINK_OWNER(const container, dirty, l);
    db_put(j, WRITE_CONTAINER_PUT);
    db_put_int(j, (int64_t)c->by_id.id);
    db_put_int(j, c->kind);
    db_put_int(j, c->owner ? (int64_t)c->owner->by_id.id : 0);
    db_put_int(j, c->version);
    put_blob(j, make_container, c);
  }
  EACH(l, w->dirty_chunks) {
    const chunk *c = LINK_OWNER(const chunk, dirty, l);
    db_put(j, WRITE_CHUNK_PUT);
    db_put_int(j, c->cx);
    db_put_int(j, c->cy);
    db_put_int(j, c->cz);
    put_blob(j, make_chunk, c);
  }
  EACH(l, w->dirty_pcs) {
    const pc *c = LINK_OWNER(const pc, dirty, l);
    if (c->deleted) {                          /* before its body, which it refers to */
      db_put(j, WRITE_CHARACTER_DELETE);
      db_put_int(j, (int64_t)c->by_id.id);
      continue;
    }
    if (c->is_new) {
      db_put(j, WRITE_CHARACTER_PUT);
      db_put_int(j, (int64_t)c->by_id.id);
      db_put_int(j, (int64_t)c->account_id);
      db_put_text(j, c->name->data, c->name->len);
    } else {
      db_put(j, WRITE_CHARACTER_AT);
      db_put_int(j, (int64_t)c->by_id.id);
    }
    db_put_int(j, c->at.x);
    db_put_int(j, c->at.y);
    db_put_int(j, c->at.z);
    if (c->is_new) db_put_int(j, c->created_at);
    db_put_int(j, c->gone && c->played_at ? c->played_at : time_wall_sec());
    if (!c->is_new) { db_put_text(j, c->name->data, c->name->len); db_put_int(j, (int64_t)c->account_id); }
  }
  EACH(l, w->dead) {
    db_put(j, WRITE_CONTAINER_DELETE);
    db_put_int(j, (int64_t)LINK_OWNER(const container, dirty, l)->by_id.id);
  }
  for (p = s->placed_first; p; p = p->next) {
    db_put(j, WRITE_PLACED);
    db_put_text(j, p->map->data, p->map->len);
    db_put_int(j, p->at.x);
    db_put_int(j, p->at.y);
    db_put_int(j, p->at.z);
    db_put_text(j, p->object->data, p->object->len);
  }
  put_counter(j, "next_id", w->next_id);
  put_counter(j, "world_time_ms", w->now_ms);
  if (s->importing != s->importing_saved) put_counter(j, FIRST_IMPORT, s->importing ? 1 : 0);
  return buf_err(&j->ops);
}

void store_took(store *s)
{
  world *w = s->w;
  placement *p;
  s->importing_saved = s->importing;
  while (!link_empty(&w->dirty_objects)) link_remove(w->dirty_objects.next);
  while (!link_empty(&w->dirty_containers)) {
    LINK_OWNER(container, dirty, w->dirty_containers.next)->stored = 1;
    link_remove(w->dirty_containers.next);
  }
  while (!link_empty(&w->dirty_chunks)) { LINK_OWNER(chunk, dirty, w->dirty_chunks.next)->stored = 1; link_remove(w->dirty_chunks.next); }
  while (!link_empty(&w->dirty_pcs)) { LINK_OWNER(pc, dirty, w->dirty_pcs.next)->is_new = 0; link_remove(w->dirty_pcs.next); }
  while (!link_empty(&w->dead)) {
    container *c = LINK_OWNER(container, dirty, w->dead.next);
    link_remove(&c->dirty);
    mem_free(c);
  }
  for (p = s->placed_first; p; p = p->next) p->sent = 1;
  w->meta_dirty = 0;
  s->hurry = 0;
  s->saved_ms = time_mono_ms();
}

int store_is_dirty(const store *s)
{
  const world *w = s->w;
  return w->meta_dirty || s->importing != s->importing_saved || !link_empty(&w->dirty_objects) || !link_empty(&w->dirty_containers) || !link_empty(&w->dirty_chunks) ||
         !link_empty(&w->dirty_pcs) || !link_empty(&w->dead) || s->riders || (s->placed_first && !s->placed_first->sent);
}

static void drop_sent(store *s)
{
  placement **at = &s->placed_first;
  while (*at) {
    placement *p = *at;
    if (!p->sent) { at = &p->next; continue; }
    *at = p->next;
    forget_placement(s, p);
  }
}

static void tell_riders(store *s, err e)
{
  while (s->riding) {
    rider *r = s->riding;
    s->riding = r->next;
    r->next = NULL;
    r->done(r->ctx, e);
  }
}

void store_ride(store *s, rider *r)
{
  rider **at = &s->riders;
  while (*at) at = &(*at)->next;
  r->next = NULL;
  *at = r;
  s->hurry = 1;
}

static int batch_done(void *ctx, db_job *j)
{
  store *s = ctx;
  char text[300];
  unsigned wait;
  s->in_flight = 0;
  s->took_ms = time_since(time_mono_ms(), s->sent_ms);
  if (j->result == ERR_OK) { s->batches++; s->stored_at = time_wall_sec(); } else s->failures++;
  tell_riders(s, j->result);
  if (j->result == ERR_OK) {
    if (s->tries) {
      log_info("saving works again");
      if (s->trouble) s->trouble(s->trouble_ctx, "Saving works again.");
    }
    s->tries = 0;
    drop_sent(s);
    return 0;
  }
  wait = 1000u << (s->hasty ? 0 : s->tries < 6 ? s->tries : 6);
  s->tries++;
  s->failed = j;
  s->retry_ms = time_mono_ms() + wait;
  (void)snprintf(text, sizeof text, "The world could not be saved: %s (%.160s). Next try in %u seconds.", err_text(j->result), j->why, wait / 1000u);
  log_error("%s", text);
  if (s->trouble) s->trouble(s->trouble_ctx, text);
  return 1;
}

err store_save(store *s)
{
  const rider *r;
  db_job *j;
  err e;
  if (s->in_flight || s->failed) return ERR_BUSY;
  j = db_job_new(batch_done, s, 0);
  if (!j) return ERR_NOMEM;
  for (r = s->riders; r; r = r->next) if (r->first) r->put(r->ctx, j);
  e = store_collect(s, j);
  for (r = s->riders; r; r = r->next) if (!r->first) r->put(r->ctx, j);
  if (e == ERR_OK) e = db_send(s->d, j);
  if (e != ERR_OK) { db_job_free(j); return e; }
  s->in_flight = 1;
  s->sent_ms = time_mono_ms();
  s->riding = s->riders;
  s->riders = NULL;
  store_took(s);
  return ERR_OK;
}

static void try_again(store *s)
{
  if (db_send(s->d, s->failed) == ERR_OK) { s->failed = NULL; s->in_flight = 1; s->sent_ms = time_mono_ms(); }
}

/* Unloading ---------------------------------------------------------------- */

static int inside_is_settled(const container *c)
{
  const ref *r;
  if (c->dirty.next || c->touched.next) return 0;
  for (r = c->first; r; r = r->next) if (r->owns && !inside_is_settled(r->owns)) return 0;
  return 1;
}

static int is_settled(const chunk *c)
{
  unsigned i;
  if (c->dirty.next || c->pcs) return 0;
  for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->at[i] && !inside_is_settled(c->at[i])) return 0;
  return 1;
}

/* The chunks next to players stay, and are read ahead when they are not here. */
static void keep_near(store *s)
{
  world *w = s->w;
  const link *l;
  EACH(l, w->all_pcs) {
    const pc *p = LINK_OWNER(const pc, all, l);
    int dx, dy;
    for (dy = -1; dy <= 1; dy++) for (dx = -1; dx <= 1; dx++) {
      location at = p->at;
      chunk *c;
      at.x += dx * CHUNK_SIDE;
      at.y += dy * CHUNK_SIDE;
      c = location_valid(&at) ? chunk_loaded(w, &at) : NULL;
      if (c) c->used_ms = w->now_ms;
      else if (location_valid(&at) && !p->home->near_read) db_warm(s->d, READ_CHUNK, p->home->cx + dx, p->home->cy + dy, at.z);
    }
    p->home->near_read = 1;
  }
}

static unsigned unload(store *s, uint64_t idle_ms, int all)
{
  world *w = s->w;
  idnode *n, *next;
  unsigned gone = 0;
  if (s->in_flight || s->failed) return 0;     /* the database may still be older than memory */
  for (n = idmap_next(&w->chunks, NULL); n; n = next) {
    chunk *c = (chunk *)(void *)n;
    next = idmap_next(&w->chunks, n);
    if ((!all && w->now_ms - c->used_ms <= idle_ms) || !is_settled(c)) continue;
    chunk_discard(w, c);
    gone++;
  }
  return gone;
}

unsigned store_unload(store *s, uint64_t idle_ms)
{
  keep_near(s);
  return unload(s, idle_ms, 0);
}

void store_hurry(store *s) { s->hurry = 1; }

int store_has(const store *s, const container *c) { return !s->in_flight && !s->failed && inside_is_settled(c); }

/* World memory: 3 is three quarters full, 7 is seven eighths. */
static int short_of(int parts)
{
  uint64_t limit = mem_limit(MEM_WORLD);
  return limit && mem_used(MEM_WORLD) > (parts == 3 ? limit / 4 * 3 : limit / 8 * 7);
}

int store_wants_room(void) { return short_of(3); }
void store_press(store *s) { s->press = 1; s->press_batch = s->batches + (s->in_flight != 0); }
int store_is_pressed(const store *s) { return s->press; }

void store_tick(store *s, uint64_t now)
{
  uint64_t every = (uint64_t)s->w->cfg->v[CFG_DB_SAVE_MS];
  if (s->failed && now >= s->retry_ms) try_again(s);
  if (!s->failed && (s->press || short_of(3))) s->hurry |= store_is_dirty(s);   /* only what is saved can be unloaded */
  if (!s->in_flight && !s->failed && (s->hurry || time_since(now, s->saved_ms) >= (store_is_dirty(s) ? every : QUIET_SAVE_MS))) {
    err e = store_save(s);
    if (e != ERR_OK) { log_error("cannot put a batch together: %s", err_text(e)); s->saved_ms = now; s->hurry = 0; }
  }
  if (time_since(now, s->looked_ms) >= (s->press || short_of(7) ? 100u : 1000u)) {
    uint64_t idle = (uint64_t)s->w->cfg->v[CFG_WORLD_UNLOAD_SEC] * 1000u;
    s->looked_ms = now;
    if (short_of(3) && idle > 10000u) idle = 10000u;
    if (s->press || short_of(7)) idle = 0;
    if (!s->in_flight && !s->failed && (s->batches > s->press_batch || !store_is_dirty(s))) s->press = 0;    /* this time */
    (void)store_unload(s, idle);
    if (short_of(7) && !s->in_flight && !s->failed && time_since(now, s->warned_ms) >= 60000u) {
      s->warned_ms = now;
      log_warn("the world needs %lu of its %lu MB although all idle parts are unloaded", UL(mem_used(MEM_WORLD) >> 20), UL(mem_limit(MEM_WORLD) >> 20));
    }
  }
}

static err flush(store *s, uint64_t end)
{
  for (;;) {
    uint64_t now = time_mono_ms();
    if (!s->in_flight && !s->failed) {
      err e;
      if (!store_is_dirty(s)) return ERR_OK;
      e = store_save(s);
      if (e != ERR_OK) return e;
    }
    /* A damaged file does not get better by waiting. */
    if (s->failed) {
      if (now >= end || s->failed->result == ERR_CORRUPT) return s->failed->result;
      if (now < s->retry_ms) { time_sleep_ms(s->retry_ms - now < 50 ? (unsigned)(s->retry_ms - now) : 50); continue; }
      try_again(s);
    }
    if (!db_wait_idle(s->d, now < end ? (unsigned)(end - now) : 0)) return ERR_TIMEOUT;
  }
}

err store_flush(store *s, unsigned ms)
{
  uint64_t now = time_mono_ms();
  err e;
  s->hasty = 1;
  s->retry_ms = now;
  e = flush(s, now + ms);
  s->hasty = 0;
  return e;
}

void store_make_room(store *s) { (void)unload(s, 0, 1); }

/* What maps have placed ---------------------------------------------------- */

static uint64_t hash_place(const char *map, const location *at, const str *object)
{
  uint64_t v[3];
  v[0] = hash_bytes(map, strlen(map));
  v[1] = location_id(ID_LOCATION, at);
  v[2] = hash_bytes(object->data, object->len);
  return hash_bytes(v, sizeof v);
}

static placement *find_place(store *s, const char *map, const location *at, const str *object, uint64_t *id)
{
  for (*id = hash_place(map, at, object);; ++*id) {
    placement *p = (placement *)(void *)idmap_find(&s->placed, *id);
    if (!p || (location_same(&p->at, at) && str_is(p->map, map, strlen(map)) && str_is(p->object, object->data, object->len))) return p;
  }
}

int store_was_placed(void *ctx, const char *map, const location *at, const str *object)
{
  store *s = ctx;
  uint64_t id;
  db_rows q;
  err e;
  if (find_place(s, map, at, object, &id)) return 1;
  db_ask(&q, db_main(s->d), READ_IS_PLACED);
  db_ask_text(&q, map, strlen(map));
  db_ask_int(&q, at->x);
  db_ask_int(&q, at->y);
  db_ask_int(&q, at->z);
  db_ask_text(&q, object->data, object->len);
  e = db_next(&q);
  db_end(&q);
  /* If it cannot be read: rather a missing chest than two. */
  return e != ERR_NOT_FOUND;
}

typedef struct undo_place { store *s; placement *p; } undo_place;

static void place_back(void *ctx, void *payload)
{
  undo_place *u = payload;
  placement **at = &u->s->placed_first;
  (void)ctx;
  while (*at != u->p) at = &(*at)->next;
  *at = u->p->next;
  forget_placement(u->s, u->p);
}

err store_place(void *ctx, const char *map, const location *at, const str *object)
{
  static const undo_ops ops = { place_back, NULL };
  store *s = ctx;
  undo_place *u;
  uint64_t id;
  placement *p;
  if (find_place(s, map, at, object, &id)) return ERR_OK;
  p = mem_zalloc(MEM_DB, sizeof *p);
  if (!p) return ERR_NOMEM;
  p->map = str_new(map, strlen(map));
  p->object = str_new(object->data, object->len);
  p->at = *at;
  u = p->map && p->object ? world_undo(s->w, &ops, sizeof *u) : NULL;
  if (!u) { str_unref(p->map); str_unref(p->object); mem_free(p); return ERR_NOMEM; }
  u->s = s;
  u->p = p;
  p->by_id.id = id;
  idmap_add(&s->placed, &p->by_id);
  p->next = s->placed_first;
  s->placed_first = p;
  return ERR_OK;
}

/* Checking ----------------------------------------------------------------- */

typedef struct pair { uint64_t a, b; } pair;
typedef struct pairs { pair *v; size_t count, cap; } pairs;

typedef struct checking {
  findings f;
  pairs refs;                          /* reference, the container it lies in or 0 */
  pairs owned;                         /* container, the reference that owns it */
  pairs rows;                          /* container, owner_ref */
  pairs totals;                        /* object, copies found */
  uint64_t next_id;
  uint64_t in;                         /* what is being read: a container, */
  int32_t cx, cy, cz;                  /* or a chunk with its terrain */
  const uint32_t *terrain;
} checking;

static err add_pair(pairs *p, uint64_t a, uint64_t b)
{
  if (p->count == p->cap) {
    size_t cap = p->cap ? p->cap * 2 : 256;
    pair *v = mem_resize(MEM_DB, p->v, cap * sizeof *v);
    if (!v) return ERR_NOMEM;
    p->v = v;
    p->cap = cap;
  }
  p->v[p->count].a = a;
  p->v[p->count++].b = b;
  return ERR_OK;
}

static int by_a(const void *x, const void *y)
{
  const pair *p = x, *q = y;
  return p->a != q->a ? (p->a < q->a ? -1 : 1) : p->b != q->b ? (p->b < q->b ? -1 : 1) : 0;
}

static void sort_pairs(pairs *p) { if (p->count) qsort(p->v, p->count, sizeof *p->v, by_a); }

static const pair *find_pair(const pairs *p, uint64_t a)
{
  size_t low = 0, high = p->count;
  while (low < high) {
    size_t mid = low + (high - low) / 2;
    if (p->v[mid].a < a) low = mid + 1; else high = mid;
  }
  return low < p->count && p->v[low].a == a ? &p->v[low] : NULL;
}

static err check_ref(void *ctx, unsigned loc, const stored_ref *r)
{
  checking *k = ctx;
  err e = add_pair(&k->refs, r->id, k->in);
  if (r->terrain) {
    location at;
    at.x = k->cx * CHUNK_SIDE + (int32_t)(loc % CHUNK_SIDE);
    at.y = k->cy * CHUNK_SIDE + (int32_t)(loc / CHUNK_SIDE);
    at.z = k->cz;
    if (r->id != location_id(ID_TERRAIN, &at) || r->obj != k->terrain[loc]) found_wrong(&k->f, "changed terrain belongs to another place or object", r->id);
  } else {
    if (r->id >= k->next_id || (r->id < FIRST_FREE_ID && k->in != WORLD_DATA_CONTAINER)) found_wrong(&k->f, "a copy has a number that was never given out", r->id);
    if (e == ERR_OK) e = add_pair(&k->totals, r->obj, r->count);
  }
  if (e == ERR_OK && r->owns) e = add_pair(&k->owned, r->owns, r->id);
  return e;
}

static err check_containers(checking *k, db_conn *c)
{
  db_rows q;
  err e;
  db_ask(&q, c, READ_ALL_CONTAINERS);
  while ((e = db_next(&q)) == ERR_OK) {
    size_t n;
    const char *p = db_text(&q, 4, &n);
    uint64_t id = (uint64_t)db_int(&q, 0), left;
    int64_t kind = db_int(&q, 1);
    (void)snprintf(k->f.where, sizeof k->f.where, "container %lu", UL(id));
    if (kind != CONT_CHARACTER && kind != CONT_LOCATION) found_wrong(&k->f, "has no known kind", (uint64_t)kind);
    if (id >= k->next_id) found_wrong(&k->f, "has a number that was never given out", id);
    e = add_pair(&k->rows, id, (uint64_t)db_int(&q, 2));
    k->in = id;
    if (e == ERR_OK) e = blob_get_container(p, n, id, &left, check_ref, k);
    if (e == ERR_CORRUPT) { found_wrong(&k->f, "cannot be read", id); e = ERR_OK; }
    if (e != ERR_OK) break;
  }
  db_end(&q);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

static err check_chunks(checking *k, db_conn *c)
{
  uint32_t *locs = mem_alloc(MEM_DB, 2 * CHUNK_LOCATIONS * sizeof *locs);
  db_rows q;
  err e;
  size_t i;
  if (!locs) return ERR_NOMEM;
  k->in = 0;
  k->terrain = locs;
  db_ask(&q, c, READ_ALL_CHUNKS);
  while ((e = db_next(&q)) == ERR_OK) {
    size_t n;
    const char *p = db_text(&q, 3, &n);
    int32_t x = (int32_t)db_int(&q, 0), y = (int32_t)db_int(&q, 1), z = (int32_t)db_int(&q, 2);
    k->cx = x;
    k->cy = y;
    k->cz = z;
    (void)snprintf(k->f.where, sizeof k->f.where, "chunk at (%ld, %ld, %ld)", (long)x * CHUNK_SIDE, (long)y * CHUNK_SIDE, (long)z);
    e = blob_get_chunk(p, n, x, y, z, locs, locs + CHUNK_LOCATIONS, check_ref, k);
    if (e == ERR_CORRUPT) { found_wrong(&k->f, "cannot be read", 0); e = ERR_OK; continue; }
    for (i = 0; i < 2 * CHUNK_LOCATIONS && e == ERR_OK; i++) {
      size_t run = 1;
      while (i + run < 2 * CHUNK_LOCATIONS && locs[i + run] == locs[i]) run++;
      if (locs[i]) e = add_pair(&k->totals, locs[i], run);
      i += run - 1;
    }
    if (e != ERR_OK) break;
  }
  db_end(&q);
  mem_free(locs);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

static err check_objects(checking *k, db_conn *c)
{
  db_rows q;
  err e;
  size_t i, j;
  uint64_t known = 0;
  int any = 0;
  sort_pairs(&k->totals);
  for (i = j = 0; i < k->totals.count; i = j) {           /* add up what was found */
    uint64_t sum = 0;
    for (j = i; j < k->totals.count && k->totals.v[j].a == k->totals.v[i].a; j++) sum += k->totals.v[j].b;
    k->totals.v[known].a = k->totals.v[i].a;
    k->totals.v[known++].b = sum;
  }
  k->totals.count = (size_t)known;
  (void)strcpy(k->f.where, "objects");
  db_ask(&q, c, READ_OBJECTS);
  while ((e = db_next(&q)) == ERR_OK) {
    uint64_t id = (uint64_t)db_int(&q, 0), total = (uint64_t)db_int(&q, 2);
    const pair *p = find_pair(&k->totals, id);
    const char *what = object_problem(&q);
    any = 1;
    if (what) found_wrong(&k->f, what, id);
    else if ((p ? p->b : 0) != total) {
      size_t n;
      const char *name = db_text(&q, 1, &n);
      char says[160];
      (void)snprintf(says, sizeof says, "%.*s should have %lu copies and has %lu", (int)n, name, UL(total), UL(p ? p->b : 0));
      found_wrong(&k->f, says, id);
    }
    if (p) known--;
  }
  db_end(&q);
  if (known) found_wrong(&k->f, "copies belong to objects that do not exist", known);
  if (!any && e == ERR_NOT_FOUND) {
    db_ask(&q, c, READ_IN_USE);
    e = db_next(&q);
    if (e == ERR_OK && (db_int(&q, 0) || db_int(&q, 1))) found_wrong(&k->f, "there is none, but something is stored", 0);
    db_end(&q);
  }
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

/* How many containers this one is in, up to the most that can be loaded. */
static unsigned depth_of(const checking *k, const pair *row)
{
  unsigned deep = 0;
  while (row && row->b && deep <= NEST_MAX) {
    const pair *owner = find_pair(&k->refs, row->b);
    deep++;
    row = owner && owner->b ? find_pair(&k->rows, owner->b) : NULL;
  }
  return deep;
}

static err check_owners(checking *k, db_conn *c)
{
  db_rows q;
  err e;
  size_t i;
  (void)strcpy(k->f.where, "containers");
  db_ask(&q, c, READ_ALL_BODIES);
  while ((e = db_next(&q)) == ERR_OK) {
    if (db_int(&q, 1) == CONT_LOCATION) found_wrong(&k->f, "has a character, but not the kind for one", (uint64_t)db_int(&q, 0));
    e = add_pair(&k->owned, (uint64_t)db_int(&q, 0), 0);
    if (e != ERR_OK) break;
  }
  db_end(&q);
  if (e != ERR_NOT_FOUND) return e;
  e = add_pair(&k->owned, WORLD_DATA_CONTAINER, 0);
  if (e != ERR_OK) return e;
  sort_pairs(&k->owned);
  sort_pairs(&k->rows);
  sort_pairs(&k->refs);
  (void)strcpy(k->f.where, "copies");
  for (i = 1; i < k->refs.count; i++) if (k->refs.v[i].a == k->refs.v[i - 1].a) found_wrong(&k->f, "one copy is in two places", k->refs.v[i].a);
  (void)strcpy(k->f.where, "containers");
  for (i = 0; i < k->owned.count; i++) {
    const pair *row = find_pair(&k->rows, k->owned.v[i].a);
    if (i > 0 && k->owned.v[i].a == k->owned.v[i - 1].a) found_wrong(&k->f, "has two owners", k->owned.v[i].a);
    if (!row) { if (k->owned.v[i].a != WORLD_DATA_CONTAINER) found_wrong(&k->f, "is missing", k->owned.v[i].a); }
    else if (row->b != k->owned.v[i].b) found_wrong(&k->f, "names another owner", k->owned.v[i].a);
  }
  for (i = 0; i < k->rows.count; i++) {
    if (!find_pair(&k->owned, k->rows.v[i].a)) found_wrong(&k->f, "belongs to nothing", k->rows.v[i].a);
    if (depth_of(k, &k->rows.v[i]) > NEST_MAX) found_wrong(&k->f, "is inside itself, or in too many others", k->rows.v[i].a);
  }
  return ERR_OK;
}

err store_check(db_conn *c, buffer *report)
{
  checking k;
  db_rows q;
  err e;
  int seen = 0;
  memset(&k, 0, sizeof k);
  k.f.report = report;
  (void)strcpy(k.f.where, "counters");
  k.next_id = FIRST_FREE_ID;
  e = db_snapshot(c, 1);
  if (e != ERR_OK) return e;
  db_ask(&q, c, READ_META);
  while ((e = db_next(&q)) == ERR_OK) {
    int64_t v;
    int possible, which = counter_of(&q, &v, &possible);
    if (!possible) found_wrong(&k.f, which == SEEN_NEXT_ID ? "next_id has a value that is not possible" : "world_time_ms has a value that is not possible", (uint64_t)v);
    else if (which == SEEN_NEXT_ID) k.next_id = (uint64_t)v;
    seen |= which;
  }
  db_end(&q);
  if (e == ERR_NOT_FOUND && seen != SEEN_BOTH) {
    db_ask(&q, c, READ_IN_USE);
    e = db_next(&q);
    if (e == ERR_OK && (db_int(&q, 0) || db_int(&q, 1))) found_wrong(&k.f, "next_id or world_time_ms is missing", 0);
    db_end(&q);
    if (e == ERR_OK) e = ERR_NOT_FOUND;
  }
  if (e == ERR_NOT_FOUND) e = check_containers(&k, c);
  if (e == ERR_OK) e = check_chunks(&k, c);
  if (e == ERR_OK) e = check_objects(&k, c);
  if (e == ERR_OK) e = check_owners(&k, c);
  (void)db_snapshot(c, 0);
  mem_free(k.refs.v);
  mem_free(k.owned.v);
  mem_free(k.rows.v);
  mem_free(k.totals.v);
  return findings_end(&k.f, e);
}
