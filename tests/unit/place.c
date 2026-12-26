/* SPDX-License-Identifier: GPL-2.0-only */
#include "place.h"

#include "platform_time.h"

static const char *const object_names[OBJECTS] = { "coin", "sword", "bag", "goblin", "clock", "wall", "floor" };

static vtable *table1(const char *key, value v)
{
  vtable *t = vtable_new(1);
  if (!t) { val_release(v); return NULL; }
  t->e[0].key = val_str(str_new(key, strlen(key)));
  t->e[0].val = v;
  if (!t->e[0].key.as.s) { vtable_unref(t); return NULL; }
  return vtable_seal(t) == ERR_OK ? t : NULL;
}

static err add_listener(place *p, object_def *d, const char *activity, int scope)
{
  uint32_t a;
  listener *grown;
  err e = activity_add(&p->w, activity, strlen(activity), &a);
  if (e != ERR_OK) return e;
  grown = mem_resize(MEM_WORLD, d->listeners, (d->listener_count + 1) * sizeof *grown);
  if (!grown) return ERR_NOMEM;
  d->listeners = grown;
  memset(&grown[d->listener_count], 0, sizeof *grown);
  grown[d->listener_count].activity = a;
  grown[d->listener_count].scope = (uint8_t)scope;
  grown[d->listener_count].fn = (int)d->listener_count;
  d->listener_count++;
  return ERR_OK;
}

static err add_supply(object_def *d, const char *name, uint32_t count)
{
  supply *grown = mem_resize(MEM_WORLD, d->supplies, (d->supply_count + 1) * sizeof *grown);
  if (!grown) return ERR_NOMEM;
  d->supplies = grown;
  grown[d->supply_count].object = str_new(name, strlen(name));
  grown[d->supply_count].mods = NULL;
  grown[d->supply_count].count = count;
  if (!grown[d->supply_count].object) return ERR_NOMEM;
  d->supply_count++;
  return ERR_OK;
}

static err define_objects(place *p)
{
  int i;
  err e = ERR_OK;
  for (i = 0; i < OBJECTS && e == ERR_OK; i++) {
    object_def d;
    memset(&d, 0, sizeof d);
    p->o[i] = object_find(&p->w, object_names[i], strlen(object_names[i]));
    if (!p->o[i]) {
      e = object_add(&p->w, (uint32_t)i + 10, object_names[i], strlen(object_names[i]), &p->o[i]);
      if (e != ERR_OK) return e;
      object_dirty(&p->w, p->o[i]);
    }
    d.tags = tag_bit(&p->w, object_names[i], strlen(object_names[i]), 1, &e);
    if (e == ERR_OK && i == WALL) { d.base = table1("blocks_move", val_bool(1)); if (!d.base) e = ERR_NOMEM; }
    if (e == ERR_OK && i == SWORD) { d.max_copies = 9; d.base = table1("a", val_int(3)); if (!d.base) e = ERR_NOMEM; }
    if (i == BAG) d.owns = CONT_LOCATION;
    if (i == GOBLIN) {
      d.owns = CONT_CHARACTER;
      if (e == ERR_OK) e = add_supply(&d, "coin", 2);
      if (e == ERR_OK) e = add_supply(&d, "clock", 2);
    }
    if (i == CLOCK && e == ERR_OK) e = add_listener(p, &d, "timer", SCOPE_SELF);
    if (e == ERR_OK) object_define(&p->w, p->o[i], &d);
    object_def_free(&d);
  }
  return e;
}

static err add_player(place *p, int i, int32_t x, int32_t y)
{
  pc *q = &p->player[i];
  location at;
  err e;
  at.x = x;
  at.y = y;
  at.z = 0;
  e = container_new(&p->w, CONT_CHARACTER, &q->body);
  if (e != ERR_OK) return e;
  q->by_id.id = q->body->by_id.id;
  q->account_id = 1;
  q->is_new = 1;
  q->created_at = time_wall_sec();
  return pc_enter(&p->w, q, &at);
}

static err paint(void *ctx)
{
  place *p = ctx;
  location at;
  err e = ERR_OK;
  at.z = 0;
  for (at.y = -6; at.y <= 6 && e == ERR_OK; at.y++)
    for (at.x = -6; at.x <= 6 && e == ERR_OK; at.x++) e = location_set_terrain(&p->w, &at, p->o[FLOOR], NULL);
  if (e == ERR_OK) e = add_player(p, 0, 0, 0);
  if (e == ERR_OK) e = add_player(p, 1, -1, -1);
  return e;
}

/* Brings a stored player back. */
typedef struct coming { place *p; int i; location at; } coming;
static err come(void *ctx) { coming *c = ctx; return pc_enter(&c->p->w, &c->p->player[c->i], &c->at); }

err player_return(place *p, int i)
{
  pc *q = &p->player[i];
  coming c;
  db_rows r;
  err e;
  c.p = p;
  c.i = i;
  db_ask(&r, db_main(p->d), READ_CHARACTER_NAMED);
  db_ask_text(&r, q->name->data, q->name->len);
  e = db_next(&r);
  if (e == ERR_OK) {
    q->by_id.id = (uint64_t)db_int(&r, 0);
    q->account_id = (uint64_t)db_int(&r, 1);
    c.at.x = (int32_t)db_int(&r, 2);
    c.at.y = (int32_t)db_int(&r, 3);
    c.at.z = (int32_t)db_int(&r, 4);
  }
  db_end(&r);
  if (e == ERR_OK) e = store_load_body(&p->s, q->by_id.id, q);
  if (e != ERR_OK) return e;
  e = world_command(&p->w, 0, 0, come, &c);
  if (e != ERR_CORRUPT) return e;
  /* The chunk it was in cannot be read. As in the game, it comes back somewhere else. */
  c.at.x = c.at.y = 500;
  return world_command(&p->w, 0, 0, come, &c);
}

/* Takes a player out of the world and out of memory. */
void player_forget(place *p, int i)
{
  pc *q = &p->player[i];
  if (!q->body) return;
  if (q->home) pc_remove(&p->w, q);
  link_remove(&q->dirty);
  q->body->player = NULL;
  container_discard(&p->w, q->body);
  q->body = NULL;
}

void place_close(place *p)
{
  int i;
  char why[200];
  if (p->has_world && !world_check(&p->w, why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
  db_close(p->d);
  store_close(&p->s);
  for (i = 0; i < 2; i++) {
    if (p->has_world) player_forget(p, i);
    str_unref(p->player[i].name);
  }
  if (p->has_world) world_free(&p->w);
  memset(p, 0, sizeof *p);
}

static err begin(place *p)
{
  int i;
  err e;
  memset(p, 0, sizeof *p);
  config_defaults(&p->cfg);
  for (i = 0; i < 2; i++) if ((p->player[i].name = str_new(i ? "Bob" : "Alice", i ? 3 : 5)) == NULL) return ERR_NOMEM;
  e = world_init(&p->w, &p->cfg);
  if (e == ERR_OK) p->has_world = 1;
  return e;
}

/* When it fails, everything it made is gone again, the players' bodies too. */
static err paint_all(place *p)
{
  err e = world_command(&p->w, 0, 0, paint, p);
  if (e != ERR_OK) p->player[0].body = p->player[1].body = NULL;
  return e;
}

err place_open(place *p)
{
  err e = begin(p);
  if (e == ERR_OK) e = define_objects(p);
  return e == ERR_OK ? paint_all(p) : e;
}

static int account_made(void *ctx, db_job *j) { *(err *)ctx = j->result; return 0; }

/* The players need somebody to belong to. */
static err add_account(place *p)
{
  err e = ERR_NOMEM, sent;
  db_job *j = db_job_new(account_made, &e, 0);
  if (!j) return ERR_NOMEM;
  db_put(j, WRITE_ACCOUNT_ADD);
  db_put_text(j, "tester", 6);
  db_put_text(j, "no hash", 7);
  db_put_int(j, time_wall_sec());
  sent = db_send(p->d, j);
  if (sent != ERR_OK) { db_job_free(j); return sent; }
  CHECK(db_wait_idle(p->d, 20000));
  return e;
}

err place_open_stored(place *p, const char *dir, buffer *why)
{
  err e = begin(p);
  int i;
  if (e == ERR_OK) e = db_open(&p->d, dir, NULL, why);
  if (e == ERR_OK) e = store_open(&p->s, &p->w, p->d, why);
  if (e == ERR_OK) e = world_make_data(&p->w);
  if (e == ERR_OK) e = define_objects(p);
  if (e != ERR_OK) return e;
  if (!store_is_new(&p->s)) { for (i = 0; i < 2 && e == ERR_OK; i++) e = player_return(p, i); return e; }
  e = add_account(p);
  if (e == ERR_EXISTS) e = ERR_OK;                         /* it got this far before */
  if (e == ERR_OK) e = paint_all(p);
  return e == ERR_OK ? store_flush(&p->s, 20000) : e;
}

container *loc(place *p, int32_t x, int32_t y)
{
  location at;
  container *c;
  at.x = x;
  at.y = y;
  at.z = 0;
  return location_container(&p->w, &at, &c) == ERR_OK ? c : NULL;
}

err set_int(world *w, ref **r, const char *key, int64_t n)
{
  str *k = str_new(key, strlen(key));
  value v = val_int(n);
  err e = k ? ref_set(w, r, k, &v) : ERR_NOMEM;
  str_unref(k);
  return e;
}

err unset(world *w, ref **r, const char *key)
{
  str *k = str_new(key, strlen(key));
  value v = val_nil();
  err e = k ? ref_set(w, r, k, &v) : ERR_NOMEM;
  str_unref(k);
  return e;
}

int64_t get_int(const ref *r, const char *key)
{
  const value *v = ref_get(r, key, strlen(key));
  return v && v->kind == VAL_INT ? v->as.i : -1;
}
