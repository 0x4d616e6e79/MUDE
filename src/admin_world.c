/* SPDX-License-Identifier: GPL-2.0-only */
/* The world: locations, references, objects, maps and chunks. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "admin_int.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

#define CLEAR_MS 50u                   /* so long may one step of @object clear take */

/* Showing ------------------------------------------------------------------ */

static void add_value(buffer *out, const value *v)
{
  uint32_t i;
  switch (v->kind) {
    case VAL_NIL: buf_add_z(out, "nil"); break;
    case VAL_BOOL: buf_add_z(out, v->as.i ? "true" : "false"); break;
    case VAL_INT: buf_addf(out, "%ld", (long)v->as.i); break;
    case VAL_NUM: buf_addf(out, "%.14g", v->as.n); break;
    case VAL_REF: buf_addf(out, "#%lu", UL(v->as.ref_id)); break;
    case VAL_STR:
      buf_add_c(out, '"');
      add_escaped(out, v->as.s->data, v->as.s->len);
      buf_add_c(out, '"');
      break;
    default:
      buf_add_z(out, "{{ ");
      for (i = 0; i < v->as.t->count; i++) {
        const ventry *e = &v->as.t->e[i];
        if (i) buf_add_z(out, ", ");
        if (e->key.kind == VAL_STR) { add_escaped(out, e->key.as.s->data, e->key.as.s->len); buf_add_z(out, " = "); }
        add_value(out, &e->val);
      }
      buf_add_z(out, " }");
  }
}

static void add_values(buffer *out, const vtable *t)
{
  value v;
  v.kind = VAL_TABLE;
  v.as.t = (vtable *)(void *)(size_t)t;                   /* it is only read */
  add_value(out, &v);
}

void add_ref(buffer *out, const ref *r)
{
  buf_addf(out, "{cyan}#%lu{/} ", UL(r->by_id.id));
  add_escaped(out, r->obj->name->data, r->obj->name->len);
  if (r->count > 1) buf_addf(out, " x%lu", UL(r->count));
  if (!r->obj->has_def) buf_add_z(out, " {red}(script missing){/}");
  if (r->mods && r->mods->count) { buf_add_c(out, ' '); add_values(out, r->mods); }
}

static void add_inside(buffer *out, const container *c, unsigned depth)
{
  const ref *r;
  if (c->broken) { buf_addf(out, "%*s{red}cannot be read{/}\n", (int)depth * 2 + 2, ""); return; }
  for (r = c->first; r; r = r->next) {
    buf_addf(out, "%*s", (int)depth * 2 + 2, "");
    add_ref(out, r);
    if (r->due_ms) buf_add_z(out, " {dim}timer{/}");
    buf_add_c(out, '\n');
    if (r->owns) add_inside(out, r->owns, depth + 1);     /* never deeper than obj.nest_max */
  }
}

void add_contents(buffer *out, const world *w, const container *c)
{
  (void)w;
  if (c && (c->first || c->broken)) add_inside(out, c, 0); else buf_add_z(out, "  nothing\n");
}

static void add_owner(buffer *out, const container *c)
{
  const container *root = container_root(c);
  location at;
  if (c->owner) { buf_add_z(out, "in "); add_ref(out, c->owner); buf_add_z(out, ", "); }
  if (root->player) { buf_addf(out, "carried by %s, ", root->player->name->data); }
  if (container_where(c, &at)) { buf_add_z(out, "at "); add_place(out, &at); } else buf_add_z(out, "nowhere on the map");
}

/* Locations ---------------------------------------------------------------- */

static err prepare_place(op *o) { return word_place(o, 0, &o->at); }

static void run_look(op *o)
{
  world *w = o->a->w;
  chunk *c;
  const object *t, *region;
  const pc *p;
  const container *at;
  unsigned i, blocks;
  buffer b;
  err e = chunk_get(w, &o->at, &c);
  if (e == ERR_OK) e = location_blocks(w, &o->at, &blocks);
  if (e != ERR_OK) { op_end(o, e); return; }
  i = chunk_index(&o->at);
  at = c->at[i];
  t = location_terrain(w, c, i);
  region = location_region(w, c, i);
  buf_init(&b, MEM_GENERAL, 0);
  buf_add_z(&b, "Place\t");
  add_place(&b, &o->at);
  if (c->broken) buf_add_z(&b, " {bold red}this chunk cannot be read{/}");
  buf_add_z(&b, "\nTerrain\t");
  if (at && at->terrain) add_ref(&b, at->terrain);
  else if (t) buf_addf(&b, "{cyan}#%lu{/} %s", UL(location_id(ID_TERRAIN, &o->at)), t->name->data);
  else buf_add_z(&b, "none");
  buf_add_c(&b, '\n');
  buf_addf(&b, "Region\t%s\n", region ? region->name->data : "none");
  buf_addf(&b, "Blocks\t%s%s%s\n", blocks & BLOCKS_MOVE ? "movement" : "", blocks == (BLOCKS_MOVE | BLOCKS_ACTIONS) ? " and " : blocks ? "" : "nothing", blocks & BLOCKS_ACTIONS ? "actions" : "");
  buf_add_z(&b, "Characters\t");
  for (p = c->pcs, i = 0; p; p = p->next) if (location_same(&p->at, &o->at)) buf_addf(&b, "%s%s #%lu", i++ ? ", " : "", p->name->data, UL(p->by_id.id));
  buf_add_z(&b, i ? "\n" : "none\n");
  if (buf_err(&b) == ERR_OK) add_table(o, NULL, b.data, b.len);
  buf_free(&b);
  buf_add_z(&o->out, "Things\n");
  add_contents(&o->out, w, at);
  op_end(o, ERR_OK);
}

static err prepare_location(op *o)
{
  object *thing;
  err e = word_object(o, 0, &thing);
  if (e == ERR_OK) e = word_place(o, 1, &o->at);
  if (e != ERR_OK) return e;
  if (!thing->has_def) return op_say(o, ERR_NOT_FOUND, "The script of that object is missing.");
  o->object = (uint32_t)thing->by_id.id;
  return ERR_OK;
}

static err set_terrain(void *ctx) { op *o = ctx; return location_set_terrain(o->a->w, &o->at, object_by_id(o->a->w, o->object), NULL); }
static err set_region(void *ctx) { op *o = ctx; return location_set_region(o->a->w, &o->at, object_by_id(o->a->w, o->object)); }
static void run_terrain(op *o) { op_world(o, 0, set_terrain); }
static void run_region(op *o) { op_world(o, 0, set_region); }

/* Characters --------------------------------------------------------------- */

static uint64_t own_character(const op *o)
{
  const session *s = op_session(o);
  return s && visitor_of(s)->c ? visitor_of(s)->c->p.by_id.id : 0;
}

static err online(op *o, size_t i)
{
  err e = word_character(o, i, &o->c);
  if (e == ERR_OK && !o->c.online) e = op_say(o, ERR_NOT_FOUND, "%s is not in the world.", o->c.name);
  return e;
}

/* A character that is there, or a place. A place is a number first. */
static err char_or_place(op *o, size_t i)
{
  char first = o->word[i].p[0];
  if (first == '-' || (first >= '0' && first <= '9') || word_is(o, i, "here")) { o->c.id = 0; return word_place(o, i, &o->at); }
  return no_word(o, i + 1) == ERR_OK ? online(o, i) : ERR_ARG;
}

static err move_pc(void *ctx)
{
  op *o = ctx;
  pc *p = world_pc(o->a->w, o->id);
  return p ? pc_move(o->a->w, p, &o->at) : ERR_NOT_FOUND;
}

static err prepare_goto(op *o)
{
  err e = char_or_place(o, 0);
  if (e == ERR_OK && o->c.id) o->at = o->c.at;
  o->id = own_character(o);
  return e;
}

static void run_goto(op *o) { op_world(o, o->id, move_pc); }

static err prepare_summon(op *o)
{
  const pc *me = world_pc(o->a->w, own_character(o));
  err e = online(o, 0);
  if (e != ERR_OK) return e;
  if (!me) return ERR_NOT_FOUND;
  o->id = o->c.id;
  o->at = me->at;
  return ERR_OK;
}

static void run_summon(op *o) { op_world(o, o->id, move_pc); }

/* References --------------------------------------------------------------- */

static err prepare_ref(op *o) { return word_ref(o, 0, &o->id); }

static void show_ref(op *o)
{
  world *w = o->a->w;
  view v;
  const ref *r;
  buffer b;
  err e = world_view(w, o->id, &v);
  if (e != ERR_OK) { op_end(o, e); return; }
  r = v.r;
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "Reference\t{cyan}#%lu{/} %s%s\n", UL(o->id), v.obj->name->data, v.obj->has_def ? "" : " {red}(script missing){/}");
  if (!r) {
    buf_addf(&b, "Kind\t%s without values of its own\nPlace\t", ID_KIND(o->id) == ID_TERRAIN ? "terrain" : "region");
    add_place(&b, &v.at);
    buf_add_c(&b, '\n');
  } else {
    buf_addf(&b, "Copies\t%lu\nPlace\t", UL(r->count));
    if (r->terrain) { buf_add_z(&b, "terrain at "); add_place(&b, &v.at); } else add_owner(&b, r->in);
    buf_add_c(&b, '\n');
    if (r->due_ms) { buf_add_z(&b, "Timer\tin "); add_age(&b, r->due_ms > w->now_ms ? (r->due_ms - w->now_ms) / 1000u : 0); if (r->timer_by) buf_addf(&b, ", started by #%lu", UL(r->timer_by)); buf_add_c(&b, '\n'); }
    if (r->spawner_id) buf_addf(&b, "Spawned by\t#%lu%s\n", UL(r->spawner_id), world_ref(w, r->spawner_id) ? "" : ", which is gone or not loaded");
    if (r->spawned) buf_addf(&b, "Has spawned\t%lu living copies\n", UL(r->spawned));
    buf_add_z(&b, "Its values\t");
    if (r->mods) add_values(&b, r->mods); else buf_add_z(&b, "none");
    buf_add_c(&b, '\n');
  }
  buf_add_z(&b, "Values of the object\t");
  if (v.obj->def.base && v.obj->def.base->count) add_values(&b, v.obj->def.base); else buf_add_z(&b, "none");
  buf_add_c(&b, '\n');
  if (buf_err(&b) == ERR_OK) add_table(o, NULL, b.data, b.len); else o->out.failed = ERR_NOMEM;
  buf_free(&b);
  if (r && r->owns) { buf_add_z(&o->out, "It holds\n"); add_contents(&o->out, w, r->owns); }
  op_end(o, ERR_OK);
}

/* true, 12, 1.5, #123, or text, which may stand in quotes. */
static err read_value(op *o, size_t i, value *v)
{
  const char *p = o->word[i].p;
  size_t n = o->word[i].n;
  char *end, text[64];
  if (word_is(o, i, "true") || word_is(o, i, "false")) { *v = val_bool(p[0] == 't'); return ERR_OK; }
  if (p[0] == '#') {
    uint64_t id = 0;
    err e = word_ref(o, i, &id);
    *v = val_ref(id);
    return e;
  }
  if (n < sizeof text && ((p[0] >= '0' && p[0] <= '9') || ((p[0] == '-' || p[0] == '.') && n > 1))) {
    double d;
    long whole;
    memcpy(text, p, n);
    text[n] = 0;
    whole = strtol(text, &end, 10);
    if (*end == 0 && n < 19) { *v = val_int(whole); return ERR_OK; }
    d = strtod(text, &end);
    if (*end == 0 && d - d == 0) { *v = val_num(d); return ERR_OK; }
  }
  if (n >= 2 && p[0] == '"' && p[n - 1] == '"') { p++; n -= 2; }
  *v = val_str(str_new(p, n));
  return v->as.s ? ERR_OK : ERR_NOMEM;
}

static err prepare_set(op *o)
{
  err e = word_ref(o, 0, &o->id);
  const cell *key = &o->word[1];
  value v;
  size_t i;
  if (e != ERR_OK) return e;
  if (key->n > 64) return op_say(o, ERR_ARG, "That is too long for a key.");
  for (i = 0; i < key->n; i++) if ((unsigned char)key->p[i] <= 32 || key->p[i] == 127) return op_say(o, ERR_ARG, "That is not a key.");
  if (script_name_reserved(key->p, key->n)) return op_say(o, ERR_ARG, "Scripts could not read this key: every reference has something of that name.");
  if (ID_KIND(o->id) == ID_REGION) return op_say(o, ERR_ARG, "A region has only the values of its object.");
  if (o->words < 3) return ERR_OK;
  e = read_value(o, 2, &v);
  if (e != ERR_OK) return e;
  e = value_allowed(o->a->w, &v);
  val_release(v);
  return e == ERR_OK ? ERR_OK : op_say(o, ERR_ARG, "The value is too large.");
}

static err set_value(void *ctx)
{
  op *o = ctx;
  world *w = o->a->w;
  view v;
  value x = val_nil();
  str *key;
  ref *r;
  err e = world_view(w, o->id, &v);
  if (e == ERR_OK && !v.r) e = location_terrain_ref(w, &v.at, &v.r);
  if (e == ERR_OK && o->words > 2) e = read_value(o, 2, &x);
  if (e != ERR_OK) return e;
  key = str_new(o->word[1].p, o->word[1].n);
  r = v.r;
  e = key ? ref_set(w, &r, key, &x) : ERR_NOMEM;
  if (e == ERR_OK) o->id = r->by_id.id;                   /* one of a stack is now on its own */
  if (e == ERR_OK) { add_ref(&o->out, r); buf_add_c(&o->out, '\n'); }
  str_unref(key);
  val_release(x);
  return e;
}

static void run_set(op *o) { op_world(o, 0, set_value); }

static err thing(op *o, size_t i, view *v)
{
  err e = word_ref(o, i, &o->id);
  if (e == ERR_OK) e = world_view(o->a->w, o->id, v);
  if (e == ERR_OK && (!v->r || v->r->terrain)) e = op_say(o, ERR_ARG, "That is a part of a location. Use @terrain set or @region set.");
  if (e == ERR_OK && o->id == WORLD_DATA_REF) e = op_say(o, ERR_DENIED, "That holds what the scripts remember. It stays where it is.");
  return e;
}

static err prepare_move(op *o)
{
  view v;
  err e = thing(o, 0, &v);
  return e == ERR_OK ? char_or_place(o, 1) : e;
}

static err move_ref(void *ctx)
{
  op *o = ctx;
  world *w = o->a->w;
  ref *r = world_ref(w, o->id);
  container *to = NULL;
  err e = r ? ERR_OK : ERR_NOT_FOUND;
  if (e == ERR_OK && o->c.id) { const pc *p = world_pc(w, o->c.id); if (p) to = p->body; else e = ERR_NOT_FOUND; }
  else if (e == ERR_OK) e = location_container(w, &o->at, &to);
  return e == ERR_OK ? ref_move(w, r, to) : e;
}

static void run_move(op *o) { op_world(o, 0, move_ref); }

static err prepare_delete(op *o)
{
  view v;
  err e = thing(o, 0, &v);
  if (e != ERR_OK) return e;
  buf_add_z(&o->effect, "This is deleted: ");
  add_ref(&o->effect, v.r);
  buf_add_z(&o->effect, ", ");
  add_owner(&o->effect, v.r->in);
  buf_add_z(&o->effect, v.r->owns && v.r->owns->first ? ", with everything in it." : ".");
  return ERR_OK;
}

static err delete_ref(void *ctx)
{
  op *o = ctx;
  ref *r = world_ref(o->a->w, o->id);
  return r ? ref_delete(o->a->w, r) : ERR_NOT_FOUND;
}

static void run_delete(op *o) { op_world(o, 0, delete_ref); }

/* object, then a count or nothing, then a place or nothing */
static err prepare_spawn(op *o)
{
  object *what;
  size_t place = o->words == 2 || o->words == 5 || (o->words == 3 && word_is(o, 2, "here")) ? 2 : 1;
  err e = word_object(o, 0, &what);
  o->number = 1;
  if (o->words == 2 && word_is(o, 1, "here")) place = 1;
  if (e == ERR_OK && place == 2) e = word_number(o, 1, 1, 100000, &o->number);
  if (e == ERR_OK) e = word_place(o, place, &o->at);
  if (e != ERR_OK) return e;
  if (!what->has_def) return op_say(o, ERR_NOT_FOUND, "The script of that object is missing.");
  o->object = (uint32_t)what->by_id.id;
  return ERR_OK;
}

static err spawn(void *ctx)
{
  op *o = ctx;
  world *w = o->a->w;
  object *what = object_by_id(w, o->object);
  container *c;
  ref *r;
  err e = what ? location_container(w, &o->at, &c) : ERR_NOT_FOUND;
  if (e == ERR_OK) e = ref_create(w, c, what, NULL, (uint64_t)o->number, &r);
  return e;
}

static void run_spawn(op *o) { op_world(o, 0, spawn); }

/* Objects ------------------------------------------------------------------ */

static void list_objects(op *o)
{
  const world *w = o->a->w;
  const idnode *n = NULL;
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  while ((n = idmap_next(&w->objects, n)) != NULL) {
    const object *x = (const object *)(const void *)n;    /* by_id is the first member */
    if (o->words && !strstr(x->name->data, o->line)) continue;
    buf_addf(&b, "%s\t%lu\t", x->name->data, UL(x->ref_total));
    if (x->def.max_copies) buf_addf(&b, "%lu", UL(x->def.max_copies));
    buf_addf(&b, "\t%lu\t%s\n", UL(x->def.listener_count), x->has_def ? "" : "{red}script missing{/}");
  }
  if (b.len) add_table(o, "Object\tCopies\tAt most\tListeners\t", b.data, b.len); else (void)op_say(o, ERR_OK, "No object fits.");
  buf_free(&b);
  op_end(o, ERR_OK);
}

static err prepare_object(op *o)
{
  object *x;
  err e = word_object(o, 0, &x);
  if (e == ERR_OK) o->object = (uint32_t)x->by_id.id;
  return e;
}

static void show_object(op *o)
{
  static const char *const scopes[] = { "in reach", "itself", "here" };
  static const char *const actors[] = { "", ", from players", ", from others than players" };
  const world *w = o->a->w;
  const object *x = object_by_id(w, o->object);
  buffer b;
  uint32_t i;
  if (!x) { op_end(o, ERR_NOT_FOUND); return; }
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "Object\t{bold}%s{/}, number %lu%s\n", x->name->data, UL(x->by_id.id), x->has_def ? "" : ", {red}its script is missing{/}");
  buf_addf(&b, "Copies\t%lu", UL(x->ref_total));
  if (x->def.max_copies) buf_addf(&b, " of at most %lu", UL(x->def.max_copies));
  buf_add_z(&b, "\nTags\t");
  for (i = 0; i < ARRAY_LEN(w->tags); i++) if (x->def.tags >> i & 1u) { buf_add(&b, w->tags[i]->data, w->tags[i]->len); buf_add_c(&b, ' '); }
  buf_addf(&b, "\nBlocks\t%s%s\n", x->blocks & BLOCKS_MOVE ? "movement " : "", x->blocks & BLOCKS_ACTIONS ? "actions" : "");
  buf_add_z(&b, "Values\t");
  if (x->def.base) add_values(&b, x->def.base);
  buf_add_z(&b, "\nOwns\t");
  buf_add_z(&b, x->def.owns == CONT_CHARACTER ? "what it carries" : x->def.owns == CONT_LOCATION ? "what it holds" : "nothing");
  for (i = 0; i < x->def.supply_count; i++) buf_addf(&b, "%s%lu %s", i ? ", " : ": ", UL(x->def.supplies[i].count), x->def.supplies[i].object->data);
  buf_add_c(&b, '\n');
  for (i = 0; i < x->def.listener_count; i++) {
    const listener *l = &x->def.listeners[i];
    const str *a = activity_name(w, l->activity);
    buf_addf(&b, "Listener\t%s, ", a ? a->data : "?");
    if (l->scope == SCOPE_WITHIN) buf_addf(&b, l->within == 1 ? "within %u location" : "within %u locations", l->within);
    else buf_add_z(&b, scopes[l->scope < 3 ? l->scope : 0]);
    buf_addf(&b, "%s\n", actors[l->actor < 3 ? l->actor : 0]);
  }
  if (buf_err(&b) == ERR_OK) add_table(o, NULL, b.data, b.len); else o->out.failed = ERR_NOMEM;
  buf_free(&b);
  op_end(o, ERR_OK);
}

static void find_object(op *o)
{
  const world *w = o->a->w;
  const idnode *n = NULL;
  uint64_t copies = 0, locs = 0;
  unsigned shown = 0;
  while ((n = idmap_next(&w->refs, n)) != NULL) {
    const ref *r = (const ref *)(const void *)n;
    if (r->obj->by_id.id != o->object || r->terrain) continue;
    copies += r->count;
    if (shown++ >= 200) continue;
    add_ref(&o->out, r);
    buf_add_z(&o->out, ", ");
    add_owner(&o->out, r->in);
    buf_add_c(&o->out, '\n');
  }
  while ((n = idmap_next(&w->chunks, n)) != NULL) {
    const chunk *c = (const chunk *)(const void *)n;
    unsigned i;
    for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->terrain[i] == o->object || c->region[i] == o->object) locs++;
  }
  if (shown > 200) (void)op_say(o, ERR_OK, "and %u more.", shown - 200);
  (void)op_say(o, ERR_OK, "Loaded: %lu copies, and %lu locations of terrain or region. In the whole world: %lu.", UL(copies), UL(locs),
               UL(object_by_id(w, o->object) ? object_by_id(w, o->object)->ref_total : 0));
  op_end(o, ERR_OK);
}

/* Only what lies in a location itself. Nothing is said about what a character carries. */
static uint64_t copies_in(const chunk *c, uint32_t object_id)
{
  uint64_t n = 0;
  const ref *r;
  unsigned i;
  for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->at[i]) for (r = c->at[i]->first; r; r = r->next) if (r->obj->by_id.id == object_id) n += r->count;
  return n;
}

static err prepare_clear(op *o)
{
  object *what;
  chunk *c;
  location low, high;
  uint64_t n;
  err e = word_object(o, 0, &what);
  if (e == ERR_OK) e = word_place(o, 1, &o->at);
  if (e != ERR_OK) return e;
  e = chunk_get(o->a->w, &o->at, &c);
  if (e == ERR_OK && c->broken) e = ERR_CORRUPT;
  if (e != ERR_OK) return op_place_fails(o, e);
  o->object = (uint32_t)what->by_id.id;
  n = copies_in(c, o->object);
  if (n == 0) return op_say(o, ERR_NOT_FOUND, "There is no %s in the locations of that chunk.", what->name->data);
  low = chunk_location(c, 0);
  high = chunk_location(c, CHUNK_LOCATIONS - 1);
  buf_addf(&o->effect, "This is deleted, with everything in it: %lu of %s, from ", UL(n), what->name->data);
  add_place(&o->effect, &low);
  buf_add_z(&o->effect, " to ");
  add_place(&o->effect, &high);
  buf_add_c(&o->effect, '.');
  return ERR_OK;
}

/* One transaction, like every command, so it may not become too large: neither
 * for the undo log, nor for those who hear of it, nor for those who wait. */
typedef struct clearing { op *o; uint64_t copies, stay; unsigned most, done, untold; } clearing;

static err clear_locations(clearing *k)
{
  op *o = k->o;
  world *w = o->a->w;
  const size_t heard = (size_t)w->cfg->v[CFG_ACT_QUEUE_MAX] / 2;
  const uint64_t begun = time_mono_ms(), undo = mem_limit(MEM_UNDO) / 2;
  chunk *c;
  unsigned i;
  err e = chunk_get(w, &o->at, &c);
  for (i = 0; i < CHUNK_LOCATIONS && e == ERR_OK; i++) {
    ref *r, *next;
    for (r = c->at[i] ? c->at[i]->first : NULL; r && e == ERR_OK; r = next) {
      uint32_t count = r->count;
      next = r->next;
      if (r->obj->by_id.id != o->object) continue;
      if (k->done >= k->most) return ERR_OK;
      if (k->done && (w->fact_count - w->fact_first >= heard || mem_used(MEM_UNDO) > undo || time_since(time_mono_ms(), begun) >= CLEAR_MS)) return ERR_OK;
      e = ref_delete(w, r);
      if (e == ERR_CORRUPT) { e = ERR_OK; k->stay += count; continue; }      /* what cannot be read stays */
      k->done++;
      k->copies += count;
    }
  }
  return e;
}

static err clear_some(void *ctx)
{
  clearing *k = ctx;
  world *w = k->o->a->w;
  err e;
  k->copies = k->stay = k->done = 0;
  w->untold = 0;
  w->clearing = 1;
  e = clear_locations(k);
  w->clearing = 0;
  k->untold = w->untold;
  return e;
}

static void run_clear(op *o)
{
  chunk *c;
  uint64_t left;
  clearing k;
  err e;
  if (op_store_fails(o)) return;
  k.o = o;
  k.most = UINT_MAX;
  /* If those who hear of it need too much, it has to be less at a time. */
  while ((e = world_command(o->a->w, 0, 0, clear_some, &k)) != ERR_OK && k.done > 1) k.most = k.done / 8 + 1;
  if (e != ERR_OK) { (void)op_say(o, e, "Nothing was changed: %s.", err_text(e)); op_end(o, e); return; }
  left = chunk_get(o->a->w, &o->at, &c) == ERR_OK ? copies_in(c, o->object) : 0;
  if (left && left == k.stay) (void)op_say(o, ERR_OK, "%lu are deleted, and %lu that cannot be read stay.", UL(k.copies), UL(left));
  else if (left) (void)op_say(o, ERR_OK, "%lu are deleted, %lu are left. Give the order again to go on.", UL(k.copies), UL(left));
  else (void)op_say(o, ERR_OK, "%lu are deleted, and none is left.", UL(k.copies));
  if (k.untold) (void)op_say(o, ERR_OK, "There is no memory to load the spawners of %lu of them now. Those will not make others in their place.", UL(k.untold));
  op_ride(o, NULL, 0);
}

static err prepare_object_delete(op *o)
{
  const object *x;
  err e = prepare_object(o);
  if (e != ERR_OK) return e;
  x = object_by_id(o->a->w, o->object);
  if (x->has_def) return op_say(o, ERR_BUSY, "Its script is loaded. Remove the file, then reload it.");
  if (x->ref_total) return op_say(o, ERR_BUSY, "There are still %lu copies. @object find shows those that are loaded.", UL(x->ref_total));
  buf_addf(&o->effect, "The server forgets the object %s and its number.", x->name->data);
  return ERR_OK;
}

static void put_object_delete(void *ctx, db_job *j)
{
  const op *o = ctx;
  db_put(j, WRITE_OBJECT_DELETE);
  db_put_int(j, o->object);
}

static void run_object_delete(op *o)
{
  object *x = object_by_id(o->a->w, o->object);
  err e;
  if (op_store_fails(o)) return;
  e = x ? object_delete(o->a->w, x) : ERR_NOT_FOUND;
  if (e != ERR_OK) { op_end(o, e); return; }
  op_ride(o, put_object_delete, 1);                       /* first: a new object may have the name already */
}

/* Maps --------------------------------------------------------------------- */

static void add_report(buffer *out, const buffer *report)
{
  size_t n = report->len;
  while (n && report->data[n - 1] == '\n') n--;
  add_escaped_lines(out, report->data ? report->data : "", n);
  if (buf_err(report) != ERR_OK) out->failed = ERR_NOMEM;
}

static void show_maps(op *o)
{
  buffer rows, problems;
  map_list l;
  size_t i;
  err e;
  buf_init(&rows, MEM_GENERAL, 0);
  buf_init(&problems, MEM_GENERAL, 0);
  e = script_maps(o->a->scripts, &l, &problems);
  for (i = 0; i < l.count; i++) buf_addf(&rows, "%s\tmaps/%s.lua\n", script_map_name(l.v[i]->data), l.v[i]->data);
  if (l.count) add_table(o, "Map\tFile", rows.data ? rows.data : "", rows.len);
  else if (e == ERR_OK) (void)op_say(o, e, "There are no maps.");
  if (buf_err(&rows) != ERR_OK) o->out.failed = ERR_NOMEM;
  add_report(&o->out, &problems);
  script_maps_free(&l);
  buf_free(&rows);
  buf_free(&problems);
  op_end(o, e);
}

static err do_map(op *o, const char *path, int import, buffer *out)
{
  buffer report;
  map_hooks h;
  err e;
  h.ctx = o->a->st;
  h.placed = store_was_placed;
  h.place = store_place;
  buf_init(&report, MEM_GENERAL, 0);
  e = script_map(o->a->scripts, path, import, &h, &report);
  add_report(out, &report);
  buf_free(&report);
  return e;
}

static err find_map(op *o, char path[MAP_PATH_MAX], buffer *out)
{
  buffer problems;
  err e;
  buf_init(&problems, MEM_GENERAL, 0);
  e = script_map_find(o->a->scripts, o->line, path, &problems);
  add_report(out, &problems);
  buf_free(&problems);
  return e;
}

/* Every map, one after the other. Each is a command of its own, so a bad one
 * spoils no other, and players have their turn between two of them. */

#define MAPS_US 20000u                 /* of one tick */
#define MAPS_NAMED 100u                /* in a question */
#define ROOM_MS 10000u                 /* so long for the store to unload something */

typedef struct map_run {
  map_list list;
  size_t next, bad;
  int import, again;                   /* again: the next one has failed for memory once */
  uint64_t held_ms;                    /* waits for memory since then, or 0 */
  buffer failed, fine;
} map_run;

void map_run_free(map_run *m)
{
  if (!m) return;
  script_maps_free(&m->list);
  buf_free(&m->failed);
  buf_free(&m->fine);
  mem_free(m);
}

static void end_maps(op *o, int stopped)
{
  map_run *m = o->maps;
  size_t good = m->next - m->bad;
  const char *done = m->import ? "imported" : "good";
  int one = m->next == 1;
  o->step = NULL;
  o->result = stopped ? ERR_DB : m->bad ? ERR_SCRIPT : ERR_OK;
  if (stopped) (void)op_say(o, ERR_DB, "Nothing can be stored at the moment, so the other %lu map%s must wait. See @log server.", MANY(m->list.count - m->next));
  if (m->bad) (void)op_say(o, ERR_OK, "%lu of %lu map%s %s %s, and {red}%lu{/} not:", UL(good), MANY(m->next), good == 1 ? "is" : "are", done, UL(m->bad));
  else (void)op_say(o, ERR_OK, "%s%lu map%s %s %s.", m->next > 1 ? "All " : "", MANY(m->next), one ? "is" : "are", done);
  buf_add(&o->out, m->failed.data ? m->failed.data : "", m->failed.len);
  if (m->failed.len && m->fine.len) buf_add_c(&o->out, '\n');
  buf_add(&o->out, m->fine.data ? m->fine.data : "", m->fine.len);
  if (buf_err(&m->failed) != ERR_OK || buf_err(&m->fine) != ERR_OK) o->out.failed = ERR_NOMEM;
  if (m->import) log_info("%s imported %lu of %lu maps", o->who, UL(good), UL(m->list.count));
  if (m->import && !stopped) op_ride(o, NULL, 0); else op_end(o, o->result);
}

static void step_maps(op *o)
{
  map_run *m = o->maps;
  uint64_t began = time_mono_us(), now = time_mono_ms();
  if (!m->import && !op_session(o)) { op_end(o, ERR_CLOSED); return; }   /* nobody wants to know any more */
  while (m->next < m->list.count) {
    buffer one;
    err e;
    if (m->import && o->a->st->failed) { end_maps(o, 1); return; }
    if (!m->held_ms && (m->again || store_wants_room())) { store_press(o->a->st); m->held_ms = now; }
    if (m->held_ms && store_is_pressed(o->a->st) && time_since(now, m->held_ms) < ROOM_MS) return;
    if (time_mono_us() - began > MAPS_US) return;
    buf_init(&one, MEM_GENERAL, 0);
    e = do_map(o, m->list.v[m->next]->data, m->import, &one);
    m->held_ms = 0;
    m->again = e == ERR_NOMEM && !m->again;
    if (m->again) { buf_free(&one); continue; }
    m->next++;
    if (one.len) buf_add_c(&one, '\n');
    if (e != ERR_OK) m->bad++;
    buf_add(e == ERR_OK ? &m->fine : &m->failed, one.data ? one.data : "", one.len);
    buf_free(&one);
  }
  end_maps(o, 0);
}

static void start_maps(op *o, int import)
{
  map_run *m = mem_zalloc(MEM_GENERAL, sizeof *m);
  buffer problems;
  err e;
  if (!m) { op_end(o, ERR_NOMEM); return; }
  buf_init(&m->failed, MEM_GENERAL, 0);
  buf_init(&m->fine, MEM_GENERAL, 0);
  m->import = import;
  o->maps = m;
  buf_init(&problems, MEM_GENERAL, 0);
  e = script_maps(o->a->scripts, &m->list, &problems);
  add_report(&o->out, &problems);
  buf_free(&problems);
  if (e != ERR_OK) { op_end(o, e); return; }
  if (m->list.count == 0) { (void)op_say(o, ERR_OK, "There are no maps."); op_end(o, ERR_OK); return; }
  o->step = step_maps;
}

static void check_map(op *o)
{
  char path[MAP_PATH_MAX];
  err e;
  if (word_is(o, 0, "all")) { start_maps(o, 0); return; }
  e = find_map(o, path, &o->out);
  op_end(o, e == ERR_OK ? do_map(o, path, 0, &o->out) : e);
}

static err prepare_all(op *o)
{
  buffer problems;
  map_list l;
  size_t i;
  err e;
  buf_init(&problems, MEM_GENERAL, 0);
  e = script_maps(o->a->scripts, &l, &problems);
  add_report(&o->out, &problems);
  buf_free(&problems);
  if (e == ERR_OK && l.count == 0) e = op_say(o, ERR_NOT_FOUND, "There are no maps.");
  if (e == ERR_OK) buf_addf(&o->effect, "Imports %lu map%s, one after the other, each of them completely or not at all. What was placed before is not placed again:", MANY(l.count));
  for (i = 0; e == ERR_OK && i < l.count && i < MAPS_NAMED; i++) buf_addf(&o->effect, "%s %s", i ? "," : "", script_map_name(l.v[i]->data));
  if (e == ERR_OK && i < l.count) buf_addf(&o->effect, ", and %lu more", UL(l.count - i));
  script_maps_free(&l);
  return e;
}

static err prepare_import(op *o)
{
  char path[MAP_PATH_MAX];
  buffer report;
  err e;
  if (word_is(o, 0, "all")) return prepare_all(o);
  buf_init(&report, MEM_GENERAL, 0);
  e = find_map(o, path, &report);
  if (e == ERR_OK) e = do_map(o, path, 0, &report);
  buf_add(e == ERR_OK ? &o->effect : &o->out, report.data ? report.data : "", report.len);
  buf_free(&report);
  return e == ERR_ARG ? ERR_NOT_FOUND : e;
}

static void import_map(op *o)
{
  char path[MAP_PATH_MAX];
  err e;
  if (op_store_fails(o)) return;
  if (word_is(o, 0, "all")) { start_maps(o, 1); return; }
  e = find_map(o, path, &o->out);
  if (e == ERR_OK) e = do_map(o, path, 1, &o->out);
  if (e != ERR_OK) { op_end(o, e); return; }
  log_info("%s imported the map %s", o->who, o->line);
  op_ride(o, NULL, 0);
}

/* Chunks ------------------------------------------------------------------- */

static void measure(const chunk *c, unsigned *used, unsigned long *refs)
{
  unsigned i;
  *used = 0;
  *refs = 0;
  for (i = 0; i < CHUNK_LOCATIONS; i++) if (c->at[i]) { ++*used; *refs += c->at[i]->refs; }
}

static void add_chunk(buffer *b, const world *w, const chunk *c)
{
  unsigned used, people = 0;
  unsigned long refs;
  const pc *p;
  measure(c, &used, &refs);
  for (p = c->pcs; p; p = p->next) people++;
  buf_addf(b, "%ld %ld %ld\t%u\t%lu\t%u\t", (long)c->cx, (long)c->cy, (long)c->cz, used, refs, people);
  add_age(b, w->now_ms > c->used_ms ? (w->now_ms - c->used_ms) / 1000u : 0);
  buf_addf(b, "\t%s%s\n", c->broken ? "{bold red}cannot be read{/}" : c->stored ? "" : "new", c->dirty.next ? " to be saved" : "");
}

#define CHUNK_HEAD "Chunk\tLocations with things\tReferences\tCharacters\tIdle\tState"

static void list_chunks(op *o)
{
  const world *w = o->a->w;
  const idnode *n = NULL;
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  while ((n = idmap_next(&w->chunks, n)) != NULL) add_chunk(&b, w, (const chunk *)(const void *)n);
  if (b.len) add_table(o, CHUNK_HEAD, b.data, b.len); else (void)op_say(o, ERR_OK, "No chunk is loaded.");
  buf_free(&b);
  op_end(o, ERR_OK);
}

static void show_chunk(op *o)
{
  const chunk *c = chunk_loaded(o->a->w, &o->at);
  unsigned char shown[CHUNK_LOCATIONS];
  location low, high;
  buffer b;
  unsigned i, k;
  if (!c) { op_end(o, op_say(o, ERR_NOT_FOUND, "The chunk with that location is not loaded.")); return; }
  memset(shown, 0, sizeof shown);
  buf_init(&b, MEM_GENERAL, 0);
  add_chunk(&b, o->a->w, c);
  add_table(o, CHUNK_HEAD, b.data, b.len);
  buf_clear(&b);
  low = chunk_location(c, 0);
  high = chunk_location(c, CHUNK_LOCATIONS - 1);
  buf_add_z(&o->out, "Locations ");
  add_place(&o->out, &low);
  buf_add_z(&o->out, " to ");
  add_place(&o->out, &high);
  buf_add_c(&o->out, '\n');
  for (k = 0; k < 10; k++) {                              /* the fullest locations */
    location at;
    unsigned best = CHUNK_LOCATIONS;
    for (i = 0; i < CHUNK_LOCATIONS; i++) {
      if (!c->at[i] || !c->at[i]->refs || shown[i]) continue;
      if (best == CHUNK_LOCATIONS || c->at[i]->refs > c->at[best]->refs) best = i;
    }
    if (best == CHUNK_LOCATIONS) break;
    shown[best] = 1;
    at = chunk_location(c, best);
    add_place(&b, &at);
    buf_addf(&b, "\t%lu\n", UL(c->at[best]->refs));
  }
  add_table(o, "Fullest locations\tReferences", b.data, b.len);
  buf_free(&b);
  op_end(o, ERR_OK);
}

const admin_command world_commands[] = {
  { "look", NULL, A_VIEW, 0, 3, "[here|x y z]", "Everything about a location, with the number of every reference.", "@look 98 38 0", prepare_place, run_look },
  { "goto", NULL, A_PLAY, 1, 3, "<char|x y z>", "Moves you there.", "@goto Bob", prepare_goto, run_goto },
  { "summon", NULL, A_PLAY, 1, 1, "<char>", "Brings a character to you.", "@summon Bob", prepare_summon, run_summon },
  { "ref", "show", A_VIEW, 1, 1, "<ref>", "Everything about one reference.", "@ref show #1234", prepare_ref, show_ref },
  { "ref", "set", A_REST, 3, 3, "<ref> <key> <value>", "Changes a value of one copy.", "@ref set #1234 health 20", prepare_set, run_set },
  { "ref", "unset", 0, 2, 2, "<ref> <key>", "Removes a value, so that the object's counts again.", "@ref unset #1234 health", prepare_set, run_set },
  { "ref", "move", 0, 2, 4, "<ref> <char|x y z>", "Moves it, whatever it is in.", "@ref move #1234 Bob", prepare_move, run_move },
  { "ref", "delete", A_ASK, 1, 1, "<ref>", "Deletes it and what it owns.", "@ref delete #1234", prepare_delete, run_delete },
  { "spawn", NULL, 0, 1, 5, "<object> [count] [here|x y z]", "Makes copies of an object.", "@spawn goblin 3 98 38 0", prepare_spawn, run_spawn },
  { "object", "list", A_VIEW, 0, 1, "[part of a name]", "The objects and how many copies there are.", "@object list door", NULL, list_objects },
  { "object", "show", A_VIEW, 1, 1, "<object>", "Values, tags, limits and listeners.", "@object show goblin", prepare_object, show_object },
  { "object", "find", A_VIEW, 1, 1, "<object>", "Where its loaded copies are.", "@object find goblin", prepare_object, find_object },
  { "object", "clear", A_ASK, 1, 4, "<object> [here|x y z]", "Deletes the copies that lie in the locations of that chunk, with everything in them.", "@object clear goblin 98 38 0", prepare_clear, run_clear },
  { "object", "delete", A_ASK | A_PASS, 1, 1, "<object>", "Forgets an object that nobody uses and whose script is gone.", NULL, prepare_object_delete, run_object_delete },
  { "terrain", "set", 0, 1, 4, "<object> [x y z]", "Changes the terrain of a location.", "@terrain set plank_floor 98 38 0", prepare_location, run_terrain },
  { "region", "set", 0, 1, 4, "<object> [x y z]", "Changes the region of a location.", "@region set the_docks", prepare_location, run_region },
  { "map", "list", A_VIEW, 0, 0, "", "The maps that can be imported.", NULL, NULL, show_maps },
  { "map", "check", A_VIEW, 1, 1, "<map|all>", "Tells what an import would change.", "@map check harbor", NULL, check_map },
  { "map", "import", A_ASK, 1, 1, "<map|all>", "Imports it, or every one. What was placed before is not placed again.", "@map import harbor", prepare_import, import_map },
  { "chunk", "list", A_VIEW, 0, 0, "", "The loaded chunks.", NULL, NULL, list_chunks },
  { "chunk", "show", A_VIEW, 0, 3, "[x y z]", "The chunk of a location, and its fullest locations.", "@chunk show 98 38 0", prepare_place, show_chunk },
  { NULL, NULL, 0, 0, 0, NULL, NULL, NULL, NULL, NULL }
};
