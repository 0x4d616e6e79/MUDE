/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What scripts can reach: references, characters, locations, events and the
 * world. DESIGN.md section 7.2.
 *
 * Every change runs in an undo mark of its own, so a script that catches an
 * error never keeps half of a change. And nothing here holds memory while it
 * calls Lua, because a Lua error would leak it.
 */
#include "script_int.h"

#include <math.h>
#include <string.h>

#include "markup.h"
#include "platform_time.h"
#include "random.h"

enum {
  K_REF = 1 << P_REF, K_BASE = 1 << P_BASE, K_CHAR = 1 << P_CHARACTER, K_LOC = 1 << P_LOCATION,
  K_EVENT = 1 << P_EVENT, K_SESSION = 1 << P_SESSION
};
static const char *const kind_names[P_KINDS] = {
  "", "reference", "object", "character", "location", "event", "session", "text"
};

const char *a_kind(const proxy *p)
{
  static const char *const kinds[P_KINDS] = {
    "nothing", "a reference", "an object", "a character", "a location", "an event", "a session", "the text of a character"
  };
  return kinds[p->kind < P_KINDS ? p->kind : 0];
}

/* nil has to be pushed: tostring(f()) fails when f returns no value at all. */
static int nothing(lua_State *L) { lua_pushnil(L); return 1; }

/* Proxies ------------------------------------------------------------------ */

void push_proxy(lua_State *L, int kind, uint64_t id)
{
  proxy *p = lua_newuserdatauv(L, sizeof *p, 0);
  p->magic = PROXY_MAGIC;
  p->kind = (uint32_t)kind;
  p->id = id;
  lua_rawgeti(L, LUA_REGISTRYINDEX, script_of(L)->metatables[kind]);
  lua_setmetatable(L, -2);
}

proxy *to_proxy(lua_State *L, int idx)
{
  proxy *p;
  if (lua_type(L, idx) != LUA_TUSERDATA || lua_rawlen(L, idx) != sizeof *p) return NULL;
  p = lua_touserdata(L, idx);
  return p->magic == PROXY_MAGIC ? p : NULL;
}

static proxy *check_proxy(lua_State *L, int idx, int kinds)
{
  proxy *p = to_proxy(L, idx);
  if (!p || !((1 << p->kind) & kinds)) {
    int k;
    for (k = 1; k < P_KINDS && !((1 << k) & kinds); k++) {}
    luaL_typeerror(L, idx, kind_names[k < P_KINDS ? k : 0]);
  }
  return p;
}

world *need_world(lua_State *L)
{
  script *s = script_of(L);
  if (s->w->log.depth == 0) luaL_error(L, "the world cannot be used while a script loads");
  return s->w;
}

void push_container(lua_State *L, const container *c)
{
  if (!c) lua_pushnil(L);
  else push_proxy(L, c->kind == CONT_CHARACTER ? P_CHARACTER : P_LOCATION, c->by_id.id);
}

void push_named(lua_State *L, uint64_t id)
{
  world *w = script_of(L)->w;
  view v;
  const container *c;
  if (ID_KIND(id) == ID_LOCATION) { push_proxy(L, P_LOCATION, id); return; }
  c = world_container(w, id);
  if (c) { push_container(L, c); return; }
  if (world_view(w, id, &v) == ERR_OK) { push_proxy(L, P_REF, id); return; }
  lua_pushnil(L);
}

/* Values ------------------------------------------------------------------- */

static void push_table(lua_State *L, const vtable *t)
{
  uint32_t i;
  luaL_checkstack(L, 4, NULL);
  lua_createtable(L, 0, t ? (int)t->count : 0);
  for (i = 0; t && i < t->count; i++) {
    push_value(L, &t->e[i].key);
    push_value(L, &t->e[i].val);
    lua_rawset(L, -3);
  }
}

void push_value(lua_State *L, const value *v)
{
  if (!v) { lua_pushnil(L); return; }
  switch (v->kind) {
    case VAL_BOOL: lua_pushboolean(L, v->as.i != 0); break;
    case VAL_INT: lua_pushinteger(L, (lua_Integer)v->as.i); break;
    case VAL_NUM: lua_pushnumber(L, v->as.n); break;
    case VAL_STR: lua_pushlstring(L, v->as.s->data, v->as.s->len); break;
    case VAL_REF: push_named(L, v->as.ref_id); break;
    case VAL_TABLE: push_table(L, v->as.t); break;
    default: lua_pushnil(L); break;
  }
}

/* What a value may still cost, counted as val_measure does. Checked while it is
 * copied, because a small table that holds itself twice, twenty levels deep,
 * is a million tables once copied. */
typedef struct budget { size_t bytes; unsigned depth; } budget;

#define NAME_TOO_LONG "the name of a value has at most 64 bytes"

static budget one_value(const script *s)
{
  budget b;
  b.bytes = (size_t)s->cfg->v[CFG_VALUE_BYTES_MAX];
  b.depth = (unsigned)s->cfg->v[CFG_VALUE_DEPTH_MAX];
  return b;
}

static err refuse(script *s, err e, const char *why)
{
  (void)snprintf(s->why, sizeof s->why, "%s", why);
  return e;
}

static err too_large(script *s)
{
  (void)snprintf(s->why, sizeof s->why, "a value has at most %lu bytes (value.bytes_max)", UL(s->cfg->v[CFG_VALUE_BYTES_MAX]));
  return ERR_LIMIT;
}

int raise_value(lua_State *L, err e, const char *what)
{
  script *s = script_of(L);
  if (!s->why[0] || e == ERR_NOMEM || e == ERR_TIMEOUT) return raise_err(L, e, what);
  return luaL_error(L, "%s: %s", what, s->why);
}

static err spend(script *s, budget *b, size_t n)
{
  if (n > b->bytes) return too_large(s);
  b->bytes -= n;
  return ERR_OK;
}

static err table_value(lua_State *L, int idx, vtable **out, budget *b, size_t entries);

static err any_value(lua_State *L, int idx, value *out, budget *b)
{
  script *s = script_of(L);
  const proxy *p;
  size_t n;
  const char *z;
  err e;
  *out = val_nil();
  switch (lua_type(L, idx)) {
    case LUA_TNIL: return spend(s, b, 1);
    case LUA_TBOOLEAN: *out = val_bool(lua_toboolean(L, idx)); return spend(s, b, 1);
    case LUA_TNUMBER:
      if (lua_isinteger(L, idx)) *out = val_int((int64_t)lua_tointeger(L, idx));
      else {
        double v = lua_tonumber(L, idx);
        if (v != v) return refuse(s, ERR_ARG, "the result of 0/0 is not a number");
        *out = val_num(v);
      }
      return spend(s, b, 9);
    case LUA_TSTRING: {
      str *made;
      z = lua_tolstring(L, idx, &n);
      e = spend(s, b, 5 + n);
      if (e != ERR_OK) return e;
      made = str_new(z, n);
      if (!made) return ERR_NOMEM;
      *out = val_str(made);
      return ERR_OK;
    }
    case LUA_TUSERDATA:
      p = to_proxy(L, idx);
      if (!p || !((1 << p->kind) & (K_REF | K_CHAR | K_LOC))) {
        (void)snprintf(s->why, sizeof s->why, "%s cannot be stored", p ? a_kind(p) : "this");
        return ERR_ARG;
      }
      *out = val_ref(p->id);
      return spend(s, b, 9);
    case LUA_TTABLE: {
      vtable *t;
      if (b->depth == 0) {
        (void)snprintf(s->why, sizeof s->why, "tables go at most %lu deep (value.depth_max)", UL(s->cfg->v[CFG_VALUE_DEPTH_MAX]));
        return ERR_DEPTH;
      }
      e = spend(s, b, 5);
      if (e != ERR_OK) return e;
      b->depth--;
      e = table_value(L, idx, &t, b, b->bytes / 6);        /* no entry costs less than 6 */
      b->depth++;
      if (e == ERR_OK) *out = val_table(t);
      return e;
    }
    default:
      (void)snprintf(s->why, sizeof s->why, "a %s cannot be stored", luaL_typename(L, idx));
      return ERR_ARG;
  }
}

/* At most so many entries. Without a budget each entry is a value of its own. */
static err table_value(lua_State *L, int idx, vtable **out, budget *b, size_t entries)
{
  script *s = script_of(L);
  size_t count = 0, i = 0;
  vtable *t;
  err e = ERR_OK;
  int inside;
  *out = NULL;
  if (!lua_checkstack(L, 8)) return ERR_NOMEM;
  table_inside(L, idx);
  inside = lua_gettop(L);
  lua_pushnil(L);
  while (count <= entries && lua_next(L, inside)) { count++; lua_pop(L, 1); }
  if (count > entries) {
    lua_settop(L, inside - 1);
    if (b) return too_large(s);
    (void)snprintf(s->why, sizeof s->why, "there are more than %lu of them", UL(entries));
    return ERR_LIMIT;
  }
  if (script_work(s, count * 400)) { lua_settop(L, inside - 1); return ERR_TIMEOUT; }
  t = vtable_new(count);
  if (!t) { lua_settop(L, inside - 1); return ERR_NOMEM; }
  lua_pushnil(L);
  while (e == ERR_OK && lua_next(L, inside)) {
    int type = lua_type(L, -2);
    budget own = one_value(s), name, *pays = b ? b : &own;
    name.bytes = 5 + VALUE_NAME_MAX;
    name.depth = 0;
    if (type != LUA_TSTRING && !lua_isinteger(L, -2)) e = refuse(s, ERR_ARG, "the names in a table must be text or whole numbers");
    else {
      e = any_value(L, lua_gettop(L) - 1, &t->e[i].key, b ? b : &name);
      if (e == ERR_LIMIT && !b) (void)refuse(s, e, NAME_TOO_LONG);
      if (e == ERR_OK) e = any_value(L, lua_gettop(L), &t->e[i].val, pays);
      i++;
    }
    lua_pop(L, 1);
  }
  lua_settop(L, inside - 1);
  if (e == ERR_OK) e = vtable_seal(t);
  if (e != ERR_OK) { vtable_unref(t); return e; }
  *out = t;
  return ERR_OK;
}

err to_value(lua_State *L, int idx, value *out)
{
  budget b = one_value(script_of(L));
  script_of(L)->why[0] = 0;
  if (lua_isnone(L, idx)) { *out = val_nil(); return ERR_OK; }       /* an argument left out */
  return any_value(L, lua_absindex(L, idx), out, &b);
}

err to_values(lua_State *L, int idx, size_t entries, vtable **out)
{
  uint32_t i;
  script *s = script_of(L);
  err e;
  *out = NULL;
  s->why[0] = 0;
  if (lua_isnoneornil(L, idx)) return ERR_OK;
  if (!lua_istable(L, idx)) return refuse(s, ERR_ARG, "they must be in a table, such as { value = 5 }");
  e = table_value(L, lua_absindex(L, idx), out, NULL, entries);
  if (e != ERR_OK) return e;
  for (i = 0; i < (*out)->count; i++) {
    const value *k = &(*out)->e[i].key;
    if (k->kind == VAL_STR && !reserved_name(L, k->as.s->data, k->as.s->len)) continue;
    if (k->kind != VAL_STR) (void)refuse(s, ERR_ARG, "every value needs a name, such as { value = 5 }");
    else (void)snprintf(s->why, sizeof s->why, "'%s' already means something on every reference", k->as.s->data);
    vtable_unref(*out);
    *out = NULL;
    return ERR_ARG;
  }
  if ((*out)->count == 0) { vtable_unref(*out); *out = NULL; }
  return ERR_OK;
}

err to_mods(lua_State *L, int idx, vtable **out)
{
  return to_values(L, idx, (size_t)script_of(L)->cfg->v[CFG_OBJ_MODS_MAX], out);
}

void push_escaped(lua_State *L, const char *p, size_t n)
{
  script *s = script_of(L);
  if (!memchr(p, '{', n)) { lua_pushlstring(L, p, n); return; }
  buf_clear(&s->tmp);
  text_escape(&s->tmp, p, n);
  push_buffer(L, &s->tmp);
}

err to_supplies(lua_State *L, int idx, supply **out, uint32_t *count, const char **why)
{
  int list, top = lua_gettop(L);
  lua_Integer i, n;
  supply *v;
  err e = ERR_OK;
  static const char *const names[] = { "count", NULL };
  script *s = script_of(L);
  *out = NULL;
  *count = 0;
  if (lua_isnoneornil(L, idx)) return ERR_OK;
  *why = "must be a list such as { { \"dagger\" }, { \"coin\", { value = 1 }, count = 5 } }";
  if (!lua_istable(L, idx)) return ERR_ARG;
  if (!lua_checkstack(L, 10)) return ERR_NOMEM;
  table_inside(L, idx);
  list = lua_gettop(L);
  n = (lua_Integer)lua_rawlen(L, list);
  if (n > 1000) { *why = "can have at most 1000 entries"; lua_settop(L, top); return ERR_LIMIT; }
  if (stray_key(L, list, n, NULL)) {
    (void)snprintf(s->why, sizeof s->why, "is a list and has no place for '%.60s'", shown(L, lua_gettop(L)));
    *why = s->why;
    lua_settop(L, top);
    return ERR_ARG;
  }
  if (n == 0) { lua_settop(L, top); return ERR_OK; }
  v = mem_zalloc(MEM_WORLD, (size_t)n * sizeof *v);
  if (!v) { lua_settop(L, top); return ERR_NOMEM; }
  for (i = 0; i < n && e == ERR_OK; i++) {
    int item;
    size_t len;
    const char *name;
    v[i].count = 1;
    lua_rawgeti(L, list, i + 1);
    if (lua_istable(L, -1)) {
      table_inside(L, lua_gettop(L));
      item = lua_gettop(L);
      lua_rawgeti(L, item, 1);
      lua_rawgeti(L, item, 2);
      lua_pushliteral(L, "count");
      lua_rawget(L, item);
      e = to_mods(L, item + 2, &v[i].mods);
      if (e != ERR_OK) {
        char text[sizeof s->why];
        strcpy(text, s->why);
        (void)snprintf(s->why, sizeof s->why, "has a wrong value: %.100s", text);
        *why = s->why;
      }
      if (e == ERR_OK && stray_key(L, item, 2, names)) {
        e = ERR_ARG;
        if (lua_type(L, -1) != LUA_TNUMBER) {              /* a number is most likely a count without its name */
          name = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &len) : NULL;
          if (!name || !object_name_valid(name, len)) name = "something else";      /* v is held: nothing here may raise an error */
          (void)snprintf(s->why, sizeof s->why, "has a thing with '%.64s', but besides its values only count can be there", name);
          *why = s->why;
        }
      }
      if (!lua_isnil(L, item + 3)) {
        lua_Integer c = lua_isinteger(L, item + 3) ? lua_tointeger(L, item + 3) : 0;
        if (e != ERR_OK) { }
        else if (c >= 1 && c <= 1000000) v[i].count = (uint32_t)c;
        else { e = ERR_ARG; *why = "has a count that is not a whole number from 1 to 1000000"; }
      }
      lua_settop(L, item + 1);
    }
    if (lua_type(L, -1) != LUA_TSTRING) e = ERR_ARG;
    if (e == ERR_OK) {
      name = lua_tolstring(L, -1, &len);
      if (len > VALUE_NAME_MAX) e = ERR_ARG;               /* no object has such a name */
      else v[i].object = str_new(name, len);
      if (e == ERR_OK && !v[i].object) e = ERR_NOMEM;
    }
    lua_settop(L, list);
  }
  lua_settop(L, top);
  if (e != ERR_OK) {
    object_def d;
    memset(&d, 0, sizeof d);
    d.supplies = v;
    d.supply_count = (uint32_t)n;
    object_def_free(&d);
    return e;
  }
  *out = v;
  *count = (uint32_t)n;
  return ERR_OK;
}

/* Finding what a proxy means ----------------------------------------------- */

static void need_view(lua_State *L, int idx, view *v)
{
  const proxy *p = check_proxy(L, idx, K_REF);
  err e = world_view(need_world(L), p->id, v);
  if (e == ERR_NOT_FOUND) luaL_error(L, "this reference is gone: it was deleted, or its place is not loaded");
  if (e != ERR_OK) raise_err(L, e, "cannot reach the reference");
}

/* The stored form, made if it must be. Call it inside an undo mark. */
static err stored(world *w, uint64_t id, ref **out)
{
  view v;
  err e = world_view(w, id, &v);
  *out = v.r;
  if (e != ERR_OK) return e;
  if (v.r) return ERR_OK;
  return ID_KIND(id) == ID_TERRAIN ? location_terrain_ref(w, &v.at, out) : ERR_DENIED;
}

/* A container that exists, or for a bare location NULL and where it is. */
static container *need_container(lua_State *L, int idx, location *at)
{
  const proxy *p = to_proxy(L, idx);
  world *w = need_world(L);
  container *c;
  if (p && p->kind == P_REF) {                          /* a chest means its contents */
    view v;
    need_view(L, idx, &v);
    if (v.r && v.r->owns) return v.r->owns;
    luaL_argerror(L, idx, "this reference holds nothing: it has no contents");
  }
  p = check_proxy(L, idx, K_CHAR | K_LOC);
  c = world_container(w, p->id);
  if (c) return c;
  if (ID_KIND(p->id) == ID_LOCATION) {                      /* bare, or far from everybody and not loaded yet */
    chunk *home;
    err e;
    *at = location_of_id(p->id);
    e = chunk_get(w, at, &home);
    if (e != ERR_OK) raise_err(L, e, "cannot look at this location");
    return world_container(w, p->id);
  }
  luaL_error(L, "this %s is no longer here", kind_names[p->kind]);
  return NULL;
}

container *check_character(lua_State *L, int idx)
{
  const proxy *p = check_proxy(L, idx, K_CHAR);
  container *c = world_container(need_world(L), p->id);
  if (!c) luaL_error(L, "this character is no longer here");
  return c;
}

int place_of(lua_State *L, int idx, location *at)
{
  const proxy *p = check_proxy(L, idx, K_LOC | K_CHAR | K_REF);
  if (p->kind == P_REF) {
    view v;
    need_view(L, idx, &v);
    if (v.r && !v.r->terrain) return container_where(v.r->in, at);
    *at = v.at;
    return 1;
  }
  if (ID_KIND(p->id) == ID_LOCATION) { *at = location_of_id(p->id); return 1; }        /* only where, so nothing is loaded */
  return container_where(need_container(L, idx, at), at);
}

static void need_place(lua_State *L, int idx, location *at)
{
  if (!place_of(L, idx, at)) luaL_argerror(L, idx, "this is not anywhere on the map");
}

static void push_location(lua_State *L, const location *at) { push_proxy(L, P_LOCATION, location_id(ID_LOCATION, at)); }

static object *check_object(lua_State *L, int idx)
{
  const proxy *p = to_proxy(L, idx);
  object *o;
  size_t n;
  const char *z;
  if (p && p->kind == P_BASE) o = object_by_id(need_world(L), (uint32_t)p->id);
  else {
    z = luaL_checklstring(L, idx, &n);
    o = object_find(need_world(L), z, n);
  }
  if (!o || !o->has_def) luaL_error(L, "there is no object '%s'", p && o ? o->name->data : shown(L, idx));
  return o;
}

static int check_dir(lua_State *L, int idx)
{
  size_t n;
  const char *z = luaL_checklstring(L, idx, &n);
  int d = dir_parse(z, n);
  if (d == DIR_NONE) luaL_error(L, "'%s' is not a direction", shown(L, idx));
  return d;
}

/* Wrapping changes --------------------------------------------------------- */

static void finish(lua_State *L, world *w, undo_mark m, err e, const char *what)
{
  if (e == ERR_OK) { world_commit(w, m); return; }
  world_rollback(w, m);
  raise_err(L, e, what);
}

/* Searching ---------------------------------------------------------------- */

#define NAMES_MAX 16

typedef struct filter {
  int impossible;                    /* asks for something that does not exist */
  uint64_t tags, id;
  object *objects[NAMES_MAX];
  unsigned object_count;
  const char *like;                  /* a name as a player types it */
  size_t like_len;
  int64_t limit;
  size_t held;                       /* what comparing one reference with script.held may cost */
} filter;

#define LIKE_MAX 256u                /* longer than anyone types */

static void filter_names(lua_State *L, int idx, filter *f, int is_tag)
{
  world *w = script_of(L)->w;
  int i, n = 1, list = lua_istable(L, idx);
  unsigned known = 0;
  if (list) n = (int)luaL_len(L, idx);
  if (n > 64) luaL_error(L, "too many names in a search");
  for (i = 1; i <= n; i++) {
    size_t len;
    const char *z;
    if (list) lua_geti(L, idx, i); else lua_pushvalue(L, idx);
    need_option(L, lua_type(L, -1) == LUA_TSTRING, is_tag ? "tag" : "object", "a name or a list of names");
    z = lua_tolstring(L, -1, &len);
    if (is_tag) {
      uint64_t bit = tag_bit(w, z, len, 0, NULL);
      f->tags |= bit;
      known += bit != 0;
    } else {
      object *o = object_find(w, z, len);
      if (o) {
        if (f->object_count == NAMES_MAX) luaL_error(L, "too many names in a search");
        f->objects[f->object_count++] = o;
        known++;
      }
    }
    lua_pop(L, 1);
  }
  if (known == 0) f->impossible = 1;
}

static err to_values_here(lua_State *L, vtable **out)
{
  return table_value(L, lua_gettop(L), out, NULL, (size_t)script_of(L)->cfg->v[CFG_OBJ_MODS_MAX]);
}

/* The limit at the top of the stack. */
static lua_Integer opt_limit(lua_State *L)
{
  int whole;
  lua_Integer n = lua_tointegerx(L, -1, &whole);
  need_option(L, whole, "limit", "a whole number");
  return n;
}

static const char *const filter_words[] = { "tag", "object", "ref", "match", "where", "limit" };

/* The options are at idx. What else they hold is kept in script.held. */
static void read_filter(lua_State *L, int idx, filter *f, int64_t limit)
{
  script *s = script_of(L);
  size_t i;
  err e;
  memset(f, 0, sizeof *f);
  f->limit = limit;
  vtable_unref(s->held);
  s->held = NULL;
  if (lua_isnoneornil(L, idx)) return;
  luaL_checktype(L, idx, LUA_TTABLE);
  if (lua_getfield(L, idx, "tag") != LUA_TNIL) filter_names(L, lua_gettop(L), f, 1);
  if (lua_getfield(L, idx, "object") != LUA_TNIL) filter_names(L, lua_gettop(L), f, 0);
  if (lua_getfield(L, idx, "ref") != LUA_TNIL) {
    const proxy *p = to_proxy(L, lua_gettop(L));
    need_option(L, p && p->kind == P_REF, "ref", "a reference");
    f->id = p->id;
  }
  if (lua_getfield(L, idx, "limit") != LUA_TNIL) f->limit = opt_limit(L);
  if (lua_getfield(L, idx, "match") != LUA_TNIL) {
    need_option(L, lua_type(L, -1) == LUA_TSTRING, "match", "text");
    f->like = lua_tolstring(L, -1, &f->like_len);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, "mud.match");       /* keeps it alive */
    if (f->like_len == 0 || f->like_len > LIKE_MAX) f->impossible = 1;
  }
  lua_pop(L, 5);
  /* The rest is compared with values. */
  lua_newtable(L);
  table_inside(L, idx);
  lua_pushnil(L);
  while (lua_next(L, -2)) {
    int skip = 0;
    if (lua_type(L, -2) == LUA_TSTRING)
      for (i = 0; i < ARRAY_LEN(filter_words); i++) if (strcmp(lua_tostring(L, -2), filter_words[i]) == 0) skip = 1;
    if (skip) { lua_pop(L, 1); continue; }
    if (lua_type(L, -2) != LUA_TSTRING) luaL_error(L, "a search needs names, such as tag = \"weapon\"");
    lua_pushvalue(L, -2);
    lua_insert(L, -2);
    lua_rawset(L, -5);
  }
  lua_pop(L, 1);
  e = to_values_here(L, &s->held);
  lua_pop(L, 1);
  if (e != ERR_OK) raise_value(L, e, "cannot search for this");
  for (i = 0; s->held && i < s->held->count; i++) {
    size_t bytes;
    unsigned depth;
    val_measure(&s->held->e[i].val, &bytes, &depth);
    f->held += 30 + bytes * (depth ? 4 : 1);
  }
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* "rus sw" finds "rusty iron sword": each word typed begins a word of the name. */
static int name_matches(const char *want, size_t wn, const char *name, size_t nn)
{
  size_t i = 0, any = 0;
  for (;;) {
    size_t from, len, at = 0;
    int found = 0;
    while (i < wn && want[i] == ' ') i++;
    if (i == wn) return any > 0;
    from = i;
    while (i < wn && want[i] != ' ') i++;
    len = i - from;
    while (at < nn && !found) {
      size_t k = 0;
      while (at + k < nn && k < len && lower((unsigned char)name[at + k]) == lower((unsigned char)want[from + k])) k++;
      found = k == len;
      while (at < nn && name[at] != ' ' && name[at] != '-') at++;
      while (at < nn && (name[at] == ' ' || name[at] == '-')) at++;
    }
    if (!found) return 0;
    any++;
  }
}

/* A name as it is seen, and as several of them are called: "swords" finds a
 * {red}sword{/}. The scratch buffer has room for both from the start. */
static int name_seen_matches(script *s, const filter *f, const str *name)
{
  buffer *b = &s->tmp;
  size_t one;
  if (name_matches(f->like, f->like_len, name->data, name->len)) return 1;
  if (name->len > NAME_SEEN_MAX) return 0;
  buf_clear(b);
  text_strip(b, name->data, name->len);
  one = b->len;
  if (one != name->len && name_matches(f->like, f->like_len, b->data, one)) return 1;
  if (!buf_space(b, one + PLURAL_ROOM)) return 0;               /* so that the text stays where it is */
  text_plural(b, b->data, one);
  return name_matches(f->like, f->like_len, b->data + one, b->len - one);
}

static int fits(script *s, const filter *f, const view *v)
{
  uint32_t i;
  unsigned k;
  if (script_work(s, 30 + f->held)) return 0;
  if (f->id && v->id != f->id) return 0;
  if (f->tags && !(v->obj->def.tags & f->tags)) return 0;
  if (f->object_count) {
    for (k = 0; k < f->object_count && f->objects[k] != v->obj; k++) {}
    if (k == f->object_count) return 0;
  }
  if (f->like) {
    const value *name = view_get(v, "name", 4);
    if (!name || name->kind != VAL_STR || script_work(s, (f->like_len + 40) * name->as.s->len)) return 0;
    if (!name_seen_matches(s, f, name->as.s)) return 0;
  }
  for (i = 0; s->held && i < s->held->count; i++) {
    const str *key = s->held->e[i].key.as.s;
    const value *have = view_get(v, key->data, key->len);
    if (!have || !val_equal(have, &s->held->e[i].val)) return 0;
  }
  return 1;
}

static int fits_ref(script *s, const filter *f, ref *r)
{
  view v;
  v.id = r->by_id.id;
  v.obj = r->obj;
  v.r = r;
  return fits(s, f, &v);
}

/* Leaves a list of what fits at the top. With a function to decide, limit has to
 * wait for apply_where(). */
static int collect(lua_State *L, int64_t limit)
{
  script *s = script_of(L);
  location at;
  container *c = need_container(L, 1, &at);
  filter f;
  lua_Integer n = 0;
  ref *r;
  int where = 0;
  lua_settop(L, 2);
  if (lua_istable(L, 2) && lua_getfield(L, 2, "where") != LUA_TNIL) {
    need_option(L, lua_isfunction(L, -1), "where", "a function");
    where = lua_gettop(L);
  }
  read_filter(L, 2, &f, limit);
  f.limit = where ? I64_MAX : limit;
  lua_newtable(L);
  if (!c || f.impossible) return where;
  container_masks(s->w, c);
  if (f.tags && !(c->tag_mask & f.tags)) return where;
  for (r = c->first; r && n < f.limit && !must_stop(s); r = r->next) {
    if (!fits_ref(s, &f, r)) continue;
    push_proxy(L, P_REF, r->by_id.id);
    lua_rawseti(L, -2, ++n);
  }
  return where;
}

/* Keeps those for which where(ref) is true. The list is at the top. */
static void apply_where(lua_State *L, int where, lua_Integer limit)
{
  int list = lua_gettop(L);
  lua_Integer i, kept = 0, n = (lua_Integer)lua_rawlen(L, list);
  if (!where) return;
  lua_newtable(L);
  for (i = 1; i <= n && kept < limit; i++) {
    int yes;
    lua_pushvalue(L, where);
    lua_rawgeti(L, list, i);
    lua_call(L, 1, 1);
    yes = lua_toboolean(L, -1);
    lua_pop(L, 1);
    if (!yes) continue;
    lua_rawgeti(L, list, i);
    lua_rawseti(L, -2, ++kept);
  }
}

static lua_Integer asked_limit(lua_State *L)
{
  lua_Integer n = (lua_Integer)I64_MAX;
  if (lua_istable(L, 2)) {
    if (lua_getfield(L, 2, "limit") != LUA_TNIL) n = opt_limit(L);
    lua_pop(L, 1);
  }
  return n;
}

/* Leaves the list that a script asked for at the top. */
static void search(lua_State *L, lua_Integer most)
{
  lua_Integer limit = asked_limit(L);
  if (limit > most) limit = most;
  apply_where(L, collect(L, limit), limit);
}

static int cont_find(lua_State *L)
{
  search(L, (lua_Integer)I64_MAX);
  return 1;
}

static int cont_find_one(lua_State *L)
{
  search(L, 1);
  lua_rawgeti(L, -1, 1);
  return 1;
}

static int cont_count(lua_State *L)
{
  world *w = need_world(L);
  lua_Integer i, n, sum = 0;
  search(L, (lua_Integer)I64_MAX);
  n = (lua_Integer)lua_rawlen(L, -1);
  for (i = 1; i <= n; i++) {
    const ref *r;
    lua_rawgeti(L, -1, i);
    r = world_ref(w, to_proxy(L, -1)->id);
    if (r) sum += r->count;
    lua_pop(L, 1);
  }
  lua_pushinteger(L, sum);
  return 1;
}

static int next_each(lua_State *L)
{
  world *w = need_world(L);
  lua_Integer i = lua_tointeger(L, lua_upvalueindex(2));
  for (;;) {
    i++;
    if (lua_rawgeti(L, lua_upvalueindex(1), i) == LUA_TNIL) return 1;
    lua_pushinteger(L, i);
    lua_replace(L, lua_upvalueindex(2));
    if (world_ref(w, to_proxy(L, -1)->id)) return 1;           /* skips those gone meanwhile */
    lua_pop(L, 1);
  }
}

static int cont_each(lua_State *L)
{
  search(L, (lua_Integer)I64_MAX);
  lua_pushinteger(L, 0);
  lua_pushcclosure(L, next_each, 2);
  return 1;
}

/* Containers --------------------------------------------------------------- */

static err real_container(world *w, container *c, const location *at, container **out)
{
  *out = c;
  return c ? ERR_OK : location_container(w, at, out);
}

static int make_in(lua_State *L, const char *what, int values, int count)
{
  world *w = need_world(L);
  location at;
  container *c = need_container(L, 1, &at);
  object *o = check_object(L, 2);
  lua_Integer n = luaL_optinteger(L, count, 1);
  vtable *mods;
  ref *made = NULL;
  undo_mark m;
  err e;
  if (n < 1 || (uint64_t)n > UINT32_MAX) return luaL_argerror(L, count, "must be 1 to 4294967295");
  e = to_mods(L, values, &mods);
  if (e != ERR_OK) return raise_value(L, e, "cannot use these values");
  m = world_begin(w);
  e = real_container(w, c, &at, &c);
  if (e == ERR_OK) e = ref_create(w, c, o, mods, (uint64_t)n, &made);
  vtable_unref(mods);
  finish(L, w, m, e, what);
  push_proxy(L, P_REF, made->by_id.id);
  return 1;
}

static int cont_create(lua_State *L) { return make_in(L, "cannot create it", 3, 4); }

/* emit("name", distance, data), the subject being the container or reference. */
static int emit_from(lua_State *L, uint64_t origin, uint8_t kind, uint64_t subject)
{
  world *w = need_world(L);
  size_t n;
  const char *name = luaL_checklstring(L, 2, &n);
  lua_Integer radius = luaL_optinteger(L, 3, 0);
  uint32_t a = activity_find(w, name, n);
  event ev;
  undo_mark m;
  value data;
  err e;
  if (a != ACT_UNKNOWN && a < ACT_BUILT_IN) return luaL_error(L, "'%s' is emitted by the server itself", name);
  if (radius < 0) return luaL_argerror(L, 3, "must not be negative");
  if (radius > w->cfg->v[CFG_ACT_DISTANCE_MAX]) radius = (lua_Integer)w->cfg->v[CFG_ACT_DISTANCE_MAX];
  e = to_value(L, 4, &data);
  if (e == ERR_OK) e = value_allowed(w, &data);
  if (e != ERR_OK) { val_release(data); return raise_value(L, e, "cannot send this data"); }
  event_init(&ev);
  ev.activity = a;
  ev.origin = origin;
  ev.subject_kind = kind;
  ev.subject = subject;
  ev.radius = (uint32_t)radius;
  ev.data = data;
  m = world_begin(w);
  finish(L, w, m, fact_push(w, &ev), "cannot emit it");
  lua_settop(L, 1);
  return 1;
}

static int cont_emit(lua_State *L)
{
  location at;
  const container *c = need_container(L, 1, &at);
  uint64_t id = c ? c->by_id.id : location_id(ID_LOCATION, &at);
  if (!c || c->kind == CONT_LOCATION) return emit_from(L, id, SUBJ_LOCATION, id);
  if (c->owner) return emit_from(L, id, SUBJ_REF, c->owner->by_id.id);
  return emit_from(L, id, SUBJ_CHARACTER, id);
}

/* get, set and add: one number or word kept in an object of its own, such as
 * a statistic. */
static ref *first_of(container *c, const object *o)
{
  ref *r = c ? c->first : NULL;
  while (r && r->obj != o) r = r->next;
  return r;
}

static int cont_get(lua_State *L)
{
  location at;
  container *c = need_container(L, 1, &at);
  size_t n, kn;
  const char *name = luaL_checklstring(L, 2, &n), *key = luaL_optlstring(L, 3, "value", &kn);
  const object *o = object_find(need_world(L), name, n);
  const ref *r = o ? first_of(c, o) : NULL;
  push_value(L, r ? ref_get(r, key, kn) : NULL);
  return 1;
}

static int put_value(lua_State *L, container *c, const location *at, object *o, const char *key, size_t kn, value v)
{
  world *w = need_world(L);
  ref *r = first_of(c, o);
  str *k;
  undo_mark m;
  err e = ERR_OK;
  if (reserved_name(L, key, kn)) { val_release(v); return luaL_error(L, "'%s' cannot be set", key); }
  if (kn > VALUE_NAME_MAX) { val_release(v); return luaL_error(L, NAME_TOO_LONG); }
  k = str_new(key, kn);
  if (!k) { val_release(v); return raise_err(L, ERR_NOMEM, "cannot set it"); }
  m = world_begin(w);
  if (!r) {
    e = real_container(w, c, at, &c);
    if (e == ERR_OK) e = ref_create(w, c, o, NULL, 1, &r);
  }
  if (e == ERR_OK) e = ref_set(w, &r, k, &v);
  str_unref(k);
  val_release(v);
  finish(L, w, m, e, "cannot set it");
  lua_settop(L, 1);
  return 1;
}

static int cont_set(lua_State *L)
{
  location at;
  container *c = need_container(L, 1, &at);
  object *o = check_object(L, 2);
  size_t kn;
  const char *key = luaL_optlstring(L, 4, "value", &kn);
  value v;
  err e = to_value(L, 3, &v);
  if (e != ERR_OK) return raise_value(L, e, "cannot store this");
  return put_value(L, c, &at, o, key, kn, v);
}

static int cont_add(lua_State *L)
{
  location at;
  container *c = need_container(L, 1, &at);
  object *o = check_object(L, 2);
  size_t kn;
  const char *key = luaL_optlstring(L, 4, "value", &kn);
  const ref *r = first_of(c, o);
  const value *max = r ? ref_get(r, "max", 3) : vtable_get(o->def.base, "max", 3);
  luaL_checknumber(L, 3);
  if (r) push_value(L, ref_get(r, key, kn)); else lua_pushinteger(L, 0);
  if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_pushinteger(L, 0); }
  if (lua_type(L, -1) != LUA_TNUMBER) return luaL_error(L, "'%s' holds %s, not a number", kn > VALUE_NAME_MAX ? "it" : key, shown(L, lua_gettop(L)));
  if (lua_isinteger(L, -1) && lua_isinteger(L, 3)) {       /* riches never turn into debts */
    lua_Integer a = lua_tointeger(L, -1), b = lua_tointeger(L, 3);
    lua_pushinteger(L, (lua_Integer)(b > 0 && a > I64_MAX - b ? I64_MAX : b < 0 && a < I64_MIN - b ? I64_MIN : a + b));
  } else { lua_pushvalue(L, 3); lua_arith(L, LUA_OPADD); }
  if (max && (max->kind == VAL_INT || max->kind == VAL_NUM) && kn == 5 && memcmp(key, "value", 5) == 0) {
    push_value(L, max);
    if (lua_compare(L, -1, -2, LUA_OPLT)) lua_remove(L, -2); else lua_pop(L, 1);
  }
  {
    value v;
    err e = to_value(L, -1, &v);
    if (e != ERR_OK) return raise_value(L, e, "cannot store this");
    lua_insert(L, 1);                                      /* the answer, kept below */
    (void)put_value(L, c, &at, o, key, kn, v);
  }
  return 1;
}

/* References --------------------------------------------------------------- */

static int ref_id_text(lua_State *L)
{
  char text[32];
  size_t n = sizeof text;
  uint64_t id = lua_touserdata(L, 1) ? to_proxy(L, 1)->id : 0;
  text[--n] = 0;
  do { text[--n] = (char)('0' + id % 10); id /= 10; } while (id);
  lua_pushstring(L, text + n);
  return 1;
}

static const object *object_of(lua_State *L)
{
  const proxy *p = check_proxy(L, 1, K_REF | K_BASE);
  view v;
  if (p->kind == P_BASE) return check_object(L, 1);
  need_view(L, 1, &v);
  return v.obj;
}

static int ref_object(lua_State *L)
{
  const object *o = object_of(L);
  lua_pushlstring(L, o->name->data, o->name->len);
  return 1;
}

static int ref_count(lua_State *L)
{
  view v;
  need_view(L, 1, &v);
  lua_pushinteger(L, v.r ? (lua_Integer)v.r->count : 1);
  return 1;
}

static int ref_base(lua_State *L)
{
  push_proxy(L, P_BASE, object_of(L)->by_id.id);
  return 1;
}

static int base_copies(lua_State *L)
{
  lua_pushinteger(L, (lua_Integer)object_of(L)->ref_total);
  return 1;
}

static int ref_spawned(lua_State *L)
{
  view v;
  need_view(L, 1, &v);
  lua_pushinteger(L, v.r ? (lua_Integer)v.r->spawned : 0);
  return 1;
}

static int ref_container(lua_State *L)
{
  view v;
  need_view(L, 1, &v);
  if (v.r && !v.r->terrain) push_container(L, v.r->in); else push_location(L, &v.at);
  return 1;
}

static int ref_contents(lua_State *L)
{
  view v;
  need_view(L, 1, &v);
  push_container(L, v.r ? v.r->owns : NULL);
  return 1;
}

static int any_location(lua_State *L)
{
  location at;
  if (place_of(L, 1, &at)) push_location(L, &at); else lua_pushnil(L);
  return 1;
}

static int ref_holder(lua_State *L)
{
  view v;
  const container *c;
  need_view(L, 1, &v);
  c = v.r && !v.r->terrain ? v.r->in : NULL;
  while (c && c->kind != CONT_CHARACTER) c = c->owner ? c->owner->in : NULL;
  push_container(L, c);
  return 1;
}

static int ref_timer_left(lua_State *L)
{
  view v;
  need_view(L, 1, &v);
  if (!v.r || !v.r->due_ms) return nothing(L);
  {
    uint64_t now = script_of(L)->w->now_ms;
    lua_pushnumber(L, v.r->due_ms > now ? (lua_Number)(v.r->due_ms - now) / 1000.0 : 0.0);
  }
  return 1;
}

static int ref_has_tag(lua_State *L)
{
  const object *o = object_of(L);
  size_t n;
  const char *z = luaL_checklstring(L, 2, &n);
  lua_pushboolean(L, (o->def.tags & tag_bit(script_of(L)->w, z, n, 0, NULL)) != 0);
  return 1;
}

static int ref_tags(lua_State *L)
{
  const object *o = object_of(L);
  const world *w = script_of(L)->w;
  unsigned i;
  lua_Integer n = 0;
  lua_newtable(L);
  for (i = 0; i < ARRAY_LEN(w->tags); i++) {
    if (!(o->def.tags & (uint64_t)1 << i)) continue;
    lua_pushlstring(L, w->tags[i]->data, w->tags[i]->len);
    lua_rawseti(L, -2, ++n);
  }
  return 1;
}

static int ref_values(lua_State *L)
{
  const proxy *p = check_proxy(L, 1, K_REF | K_BASE);
  const vtable *own = NULL;
  const object *o = object_of(L);
  uint32_t i;
  if (p->kind == P_REF) {
    view v;
    need_view(L, 1, &v);
    if (v.r) own = v.r->mods;
  }
  push_table(L, o->def.base);
  for (i = 0; own && i < own->count; i++) {
    push_value(L, &own->e[i].key);
    push_value(L, &own->e[i].val);
    lua_rawset(L, -3);
  }
  return 1;
}

static int ref_pairs(lua_State *L)
{
  lua_pushcfunction(L, safe_next);
  (void)ref_values(L);
  lua_pushnil(L);
  return 3;
}

static int ref_split_off(lua_State *L)
{
  world *w = need_world(L);
  view v;
  ref *made = NULL;
  lua_Integer n = luaL_checkinteger(L, 2);
  undo_mark m;
  need_view(L, 1, &v);
  if (!v.r || n < 1 || (uint64_t)n > v.r->count) return luaL_error(L, "cannot split off that many");
  if ((uint64_t)n == v.r->count) { lua_settop(L, 1); return 1; }        /* all of it */
  m = world_begin(w);
  finish(L, w, m, ref_split(w, v.r, (uint64_t)n, &made), "cannot split it");
  push_proxy(L, P_REF, made->by_id.id);
  return 1;
}

/* What lies on the map as its ground or its region stays there. */
static void need_loose(lua_State *L, const view *v)
{
  if (!v->r || v->r->terrain) luaL_error(L, "this is part of the map: change it with set_terrain or set_region");
}

static int ref_move_to(lua_State *L)
{
  world *w = need_world(L);
  view v;
  location at;
  container *to;
  undo_mark m;
  err e;
  need_view(L, 1, &v);
  need_loose(L, &v);
  to = need_container(L, 2, &at);
  m = world_begin(w);
  e = real_container(w, to, &at, &to);
  if (e == ERR_OK) e = ref_move(w, v.r, to);
  finish(L, w, m, e, "cannot move it");
  lua_settop(L, 1);
  return 1;
}

static int ref_replace_with(lua_State *L)
{
  world *w = need_world(L);
  object *o = check_object(L, 2);
  vtable *mods;
  ref *r, *made = NULL;
  undo_mark m;
  view v;
  err e;
  need_view(L, 1, &v);
  e = to_mods(L, 3, &mods);
  if (e != ERR_OK) return raise_value(L, e, "cannot use these values");
  m = world_begin(w);
  e = stored(w, v.id, &r);
  if (e == ERR_OK) e = ref_replace(w, r, o, mods, &made);
  vtable_unref(mods);
  finish(L, w, m, e, "cannot replace it");
  if (made) to_proxy(L, 1)->id = made->by_id.id;         /* the variable follows the change */
  lua_settop(L, 1);
  return 1;
}

static int ref_delete_it(lua_State *L)
{
  world *w = need_world(L);
  view v;
  undo_mark m;
  need_view(L, 1, &v);
  need_loose(L, &v);
  m = world_begin(w);
  finish(L, w, m, ref_delete(w, v.r), "cannot delete it");
  return 0;
}

static int set_timer(lua_State *L, uint64_t due)
{
  world *w = need_world(L);
  view v;
  ref *r;
  undo_mark m;
  err e;
  need_view(L, 1, &v);
  m = world_begin(w);
  e = stored(w, v.id, &r);
  if (e == ERR_OK) e = ref_timer(w, &r, due);
  finish(L, w, m, e, "cannot set the timer");
  to_proxy(L, 1)->id = r->by_id.id;
  lua_settop(L, 1);
  return 1;
}

static int ref_after(lua_State *L)
{
  lua_Number sec = luaL_checknumber(L, 2);
  uint64_t ms;
  if (!(sec >= 0 && sec <= 3e9)) return luaL_argerror(L, 2, "must be a number of seconds, not negative");
  ms = (uint64_t)(sec * 1000.0);
  return set_timer(L, need_world(L)->now_ms + (ms ? ms : 1));
}

static int ref_cancel_timer(lua_State *L) { return set_timer(L, 0); }

static int ref_emit(lua_State *L)
{
  view v;
  need_view(L, 1, &v);
  return emit_from(L, v.r && !v.r->terrain ? v.r->in->by_id.id : location_id(ID_LOCATION, &v.at), SUBJ_REF, v.id);
}

static int ref_spawn_one(lua_State *L)
{
  world *w = need_world(L);
  object *o = check_object(L, 2);
  vtable *mods;
  ref *r, *made = NULL;
  view v;
  undo_mark m;
  err e;
  need_view(L, 1, &v);
  e = to_mods(L, 3, &mods);
  if (e != ERR_OK) return raise_value(L, e, "cannot use these values");
  m = world_begin(w);
  e = stored(w, v.id, &r);
  if (e == ERR_OK && r->count > 1) {                      /* the one that spawns is one copy */
    ref *one;
    e = ref_split(w, r, 1, &one);
    r = one;
  }
  if (e == ERR_OK) e = ref_spawn(w, r, o, mods, &made);
  vtable_unref(mods);
  finish(L, w, m, e, "cannot spawn it");
  to_proxy(L, 1)->id = r->by_id.id;
  push_proxy(L, P_REF, made->by_id.id);
  return 1;
}

/* One value, with the name at key and the value at val on the stack. */
static void set_one(lua_State *L, world *w, int key, int val)
{
  proxy *p = to_proxy(L, 1);
  size_t n;
  const char *z = luaL_checklstring(L, key, &n);
  value v;
  str *k;
  ref *r = NULL;
  undo_mark m;
  err e;
  if (reserved_name(L, z, n)) luaL_error(L, "'%s' cannot be set", z);
  if (n > VALUE_NAME_MAX) luaL_error(L, "cannot set '%s': " NAME_TOO_LONG, shown(L, key));
  e = to_value(L, val, &v);
  if (e != ERR_OK) { lua_pushfstring(L, "cannot store '%s'", shown(L, key)); raise_value(L, e, lua_tostring(L, -1)); }
  k = str_new(z, n);
  m = world_begin(w);
  if (!k) e = ERR_NOMEM;
  else if (p->kind == P_BASE) e = object_set_base(w, object_by_id(w, (uint32_t)p->id), k, &v);
  else {
    e = stored(w, p->id, &r);
    if (e == ERR_OK) e = ref_set(w, &r, k, &v);
  }
  str_unref(k);
  val_release(v);
  if (e != ERR_OK) lua_pushfstring(L, "cannot set '%s'", shown(L, key));
  finish(L, w, m, e, e == ERR_OK ? "" : lua_tostring(L, -1));
  if (r) p->id = r->by_id.id;                             /* one copy left its stack */
}

static int ref_set_many(lua_State *L)
{
  world *w = need_world(L);
  proxy *p = check_proxy(L, 1, K_REF | K_BASE);
  vtable *mods;
  ref *r = NULL;
  undo_mark m;
  size_t i;
  err e;
  (void)object_of(L);
  luaL_checktype(L, 2, LUA_TTABLE);
  e = to_mods(L, 2, &mods);                               /* all of them are good, or none is set */
  if (e != ERR_OK) return raise_value(L, e, "cannot use these values");
  m = world_begin(w);
  if (p->kind == P_REF) e = stored(w, p->id, &r);
  for (i = 0; mods && i < mods->count && e == ERR_OK; i++) {
    if (p->kind == P_BASE) e = object_set_base(w, object_by_id(w, (uint32_t)p->id), mods->e[i].key.as.s, &mods->e[i].val);
    else e = ref_set(w, &r, mods->e[i].key.as.s, &mods->e[i].val);
  }
  vtable_unref(mods);
  finish(L, w, m, e, "cannot set these values");
  if (r) p->id = r->by_id.id;
  lua_settop(L, 1);
  return 1;
}

/* Locations ---------------------------------------------------------------- */

/* Pushes nil and returns 0 when the location is a chest. */
static int on_map(lua_State *L, location *at)
{
  const container *c = need_container(L, 1, at);
  if (!c) return 1;
  if (!c->home) { lua_pushnil(L); return 0; }
  *at = chunk_location(c->home, c->loc);
  return 1;
}

static int loc_x(lua_State *L) { location at; if (on_map(L, &at)) lua_pushinteger(L, at.x); return 1; }
static int loc_y(lua_State *L) { location at; if (on_map(L, &at)) lua_pushinteger(L, at.y); return 1; }
static int loc_z(lua_State *L) { location at; if (on_map(L, &at)) lua_pushinteger(L, at.z); return 1; }

static int layer(lua_State *L, unsigned kind)
{
  world *w = need_world(L);
  location at;
  view v;
  err e;
  if (!on_map(L, &at)) return 1;
  e = world_view(w, location_id(kind, &at), &v);
  if (e == ERR_NOT_FOUND) lua_pushnil(L);
  else if (e != ERR_OK) return raise_err(L, e, "cannot read the map");
  else push_proxy(L, P_REF, v.id);
  return 1;
}

static int loc_terrain(lua_State *L) { return layer(L, ID_TERRAIN); }
static int loc_region(lua_State *L) { return layer(L, ID_REGION); }

static void need_location(lua_State *L, location *at)
{
  const container *c = need_container(L, 1, at);
  if (!c) return;
  if (!c->home) luaL_error(L, "this location is not on the map");
  *at = chunk_location(c->home, c->loc);
}

static int loc_set_terrain(lua_State *L)
{
  world *w = need_world(L);
  location at;
  object *o;
  vtable *mods;
  undo_mark m;
  err e;
  need_location(L, &at);
  o = check_object(L, 2);
  e = to_mods(L, 3, &mods);
  if (e != ERR_OK) return raise_value(L, e, "cannot use these values");
  m = world_begin(w);
  e = location_set_terrain(w, &at, o, mods);
  vtable_unref(mods);
  finish(L, w, m, e, "cannot change the terrain");
  lua_settop(L, 1);
  return 1;
}

static int loc_set_region(lua_State *L)
{
  world *w = need_world(L);
  location at;
  undo_mark m;
  object *o;
  need_location(L, &at);
  o = lua_isnoneornil(L, 2) ? NULL : check_object(L, 2);
  m = world_begin(w);
  finish(L, w, m, location_set_region(w, &at, o), "cannot change the region");
  lua_settop(L, 1);
  return 1;
}

static int loc_characters(lua_State *L)
{
  world *w = need_world(L);
  location at;
  const container *c = need_container(L, 1, &at);
  const ref *r;
  lua_Integer n = 0;
  lua_newtable(L);
  if (!c || c->home) {
    chunk *k;
    const pc *p;
    if (c) at = chunk_location(c->home, c->loc);
    if (chunk_get(w, &at, &k) == ERR_OK)
      for (p = k->pcs; p && !script_work(script_of(L), 5); p = p->next) {
        if (!location_same(&p->at, &at)) continue;
        push_container(L, p->body);
        lua_rawseti(L, -2, ++n);
      }
  }
  for (r = c ? c->first : NULL; r && !script_work(script_of(L), 5); r = r->next) {
    if (!r->owns || r->owns->kind != CONT_CHARACTER) continue;
    push_container(L, r->owns);
    lua_rawseti(L, -2, ++n);
  }
  return 1;
}

static int loc_neighbor(lua_State *L)
{
  location at, to;
  need_location(L, &at);
  if (location_step(&at, check_dir(L, 2), &to)) push_location(L, &to); else lua_pushnil(L);
  return 1;
}

static int loc_exits(lua_State *L)
{
  world *w = need_world(L);
  location at, to;
  int d, ok;
  lua_Integer n = 0;
  need_location(L, &at);
  lua_newtable(L);
  for (d = 0; d < DIR_COUNT; d++) {
    if (step_allowed(w, &at, d, &to, &ok) != ERR_OK || !ok) continue;
    lua_pushstring(L, dir_name(d));
    lua_rawseti(L, -2, ++n);
  }
  return 1;
}

static int blocks(lua_State *L, unsigned what)
{
  location at;
  unsigned b;
  err e;
  if (!on_map(L, &at)) return 1;
  e = location_blocks(need_world(L), &at, &b);
  if (e != ERR_OK) return raise_err(L, e, "cannot read the map");
  lua_pushboolean(L, (b & what) != 0);
  return 1;
}

static int loc_blocks_move(lua_State *L) { return blocks(L, BLOCKS_MOVE); }
static int loc_blocks_actions(lua_State *L) { return blocks(L, BLOCKS_ACTIONS); }

/* Is the container with this ID among the exceptions, one or a list? */
static int excepted(lua_State *L, int idx, uint64_t id)
{
  lua_Integer i, n;
  const proxy *p = to_proxy(L, idx);
  if (p) return p->id == id;
  if (!lua_istable(L, idx)) return 0;
  n = luaL_len(L, idx);
  for (i = 1; i <= n && i <= 1000; i++) {
    int same;
    if (script_work(script_of(L), 50)) return 1;
    lua_geti(L, idx, i);
    p = to_proxy(L, -1);
    same = p && p->id == id;
    lua_pop(L, 1);
    if (same) return 1;
  }
  return 0;
}

static int loc_tell(lua_State *L)
{
  script *s = script_of(L);
  world *w = need_world(L);
  location at;
  chunk *k;
  const pc *p;
  size_t n;
  const char *z = luaL_checklstring(L, 2, &n);
  const container *c = need_container(L, 1, &at);
  if (c && !c->home) { lua_settop(L, 1); return 1; }
  if (c) at = chunk_location(c->home, c->loc);
  k = chunk_loaded(w, &at);
  for (p = k ? k->pcs : NULL; p && !script_work(s, 10); p = p->next) {
    err e;
    if (!location_same(&p->at, &at) || excepted(L, 3, p->body->by_id.id)) continue;
    e = tell_later(s, p->body->by_id.id, SAY_LINE, z, n);
    if (e != ERR_OK) return raise_err(L, e, "cannot send this");
  }
  lua_settop(L, 1);
  return 1;
}

/* Characters --------------------------------------------------------------- */

static int char_name(lua_State *L)
{
  const container *c = check_character(L, 1);
  if (c->player) lua_pushlstring(L, c->player->name->data, c->player->name->len);
  else push_value(L, c->owner ? ref_get(c->owner, "name", 4) : NULL);
  return 1;
}

static int char_is_pc(lua_State *L) { lua_pushboolean(L, check_character(L, 1)->player != NULL); return 1; }

static int char_is_muted(lua_State *L)
{
  const container *c = check_character(L, 1);
  lua_pushboolean(L, c->player && (c->player->muted_until < 0 || c->player->muted_until > time_wall_sec()));
  return 1;
}

static int char_level(lua_State *L)
{
  const container *c = check_character(L, 1);
  lua_pushinteger(L, c->player ? c->player->level : 0);
  return 1;
}

static int char_idle(lua_State *L)
{
  const container *c = check_character(L, 1);
  const session *se = term_session(script_of(L), term_of(c));
  uint64_t now = time_mono_ms();
  lua_pushinteger(L, se && now > se->input_ms ? (lua_Integer)((now - se->input_ms) / 1000) : 0);
  return 1;
}

static int char_online(lua_State *L)
{
  lua_pushboolean(L, term_session(script_of(L), term_of(check_character(L, 1))) != NULL);
  return 1;
}

static int cont_owner(lua_State *L)
{
  location at;
  const container *c = need_container(L, 1, &at);
  if (c && c->owner) push_proxy(L, P_REF, c->owner->by_id.id); else lua_pushnil(L);
  return 1;
}

static int char_act(lua_State *L)
{
  script *s = script_of(L);
  world *w = need_world(L);
  request q;
  static const char *const names[] = { "action", "direction", "distance", "filter", "target", "data", NULL };
  int opts = 2, allowed, nobody = 0;
  size_t n;
  const char *name;
  value data;
  err e;
  memset(&q, 0, sizeof q);
  q.actor = check_character(L, 1);
  if (lua_type(L, 2) == LUA_TSTRING) {                    /* act("search", { ... }) */
    if (lua_isnoneornil(L, 3)) { lua_settop(L, 2); lua_newtable(L); }
    opts = 3;
    lua_pushvalue(L, 2);
  } else {
    luaL_checktype(L, 2, LUA_TTABLE);
    if (lua_getfield(L, 2, "action") != LUA_TSTRING) return luaL_error(L, "act needs an action = \"name\"");
  }
  luaL_checktype(L, opts, LUA_TTABLE);
  only_options(L, opts, names, "act");
  name = lua_tolstring(L, -1, &n);
  q.activity = activity_find(w, name, n);
  if (q.activity != ACT_UNKNOWN && q.activity < ACT_BUILT_IN) return luaL_error(L, "'%s' is emitted by the server itself", name);
  q.dir = DIR_ALL;
  if (lua_getfield(L, opts, "direction") != LUA_TNIL) {
    const char *z;
    need_option(L, lua_type(L, -1) == LUA_TSTRING, "direction", "text, such as \"north\" or \"all\"");
    z = lua_tolstring(L, -1, &n);
    q.dir = n == 3 && memcmp(z, "all", 3) == 0 ? DIR_ALL : check_dir(L, lua_gettop(L));
  }
  if (lua_getfield(L, opts, "distance") != LUA_TNIL) {
    int whole;
    lua_Integer d = lua_tointegerx(L, -1, &whole);
    need_option(L, whole, "distance", "a whole number");
    if (d < 0) return luaL_error(L, "distance must not be negative");
    q.distance = d > w->cfg->v[CFG_ACT_DISTANCE_MAX] ? (unsigned)w->cfg->v[CFG_ACT_DISTANCE_MAX] : (unsigned)d;
  }
  if (q.dir != DIR_ALL && q.distance == 0) q.distance = 1;
  if (lua_getfield(L, opts, "filter") != LUA_TNIL) {
    filter f;
    memset(&f, 0, sizeof f);
    filter_names(L, lua_gettop(L), &f, 1);
    q.filter = f.tags;
    nobody = f.impossible;                                /* nothing has such a tag */
  }
  if (lua_getfield(L, opts, "target") != LUA_TNIL) {
    const proxy *p = to_proxy(L, lua_gettop(L));
    need_option(L, p && ((1 << p->kind) & (K_REF | K_CHAR)), "target", "a reference or a character");
    q.target = p->id;
  }
  if (nobody && !q.target) q.activity = ACT_UNKNOWN;      /* a target replaces the filter */
  (void)lua_getfield(L, opts, "data");
  e = to_value(L, lua_gettop(L), &data);
  if (e == ERR_OK) e = value_allowed(w, &data);
  if (e != ERR_OK) { val_release(data); return raise_value(L, e, "cannot send this data"); }
  q.data = data;
  e = request_run(w, &q, &allowed);
  val_release(data);
  if (e != ERR_OK || must_stop(s)) return raise_err(L, e == ERR_OK ? ERR_TIMEOUT : e, "the action failed");
  lua_pushboolean(L, allowed);
  return 1;
}

static err move_character(world *w, container *c, const location *to)
{
  container *loc;
  err e;
  if (c->player) return pc_move(w, c->player, to);
  if (!c->owner) return ERR_NOT_FOUND;
  e = location_container(w, to, &loc);
  return e == ERR_OK ? ref_move(w, c->owner, loc) : e;
}

static int char_step(lua_State *L)
{
  world *w = need_world(L);
  container *c = check_character(L, 1);
  int d = check_dir(L, 2), ok = 0;
  location at, to;
  undo_mark m;
  err e;
  if (!container_where(c, &at) || (c->owner && !c->owner->in->home)) { lua_pushboolean(L, 0); return 1; }
  e = step_allowed(w, &at, d, &to, &ok);
  if (e != ERR_OK) return raise_err(L, e, "cannot step there");
  if (ok) {
    m = world_begin(w);
    finish(L, w, m, move_character(w, c, &to), "cannot step there");
  }
  lua_pushboolean(L, ok);
  return 1;
}

static int char_move_to(lua_State *L)
{
  world *w = need_world(L);
  container *c = check_character(L, 1), *to;
  location at;
  undo_mark m;
  err e;
  if (to_proxy(L, 2) && to_proxy(L, 2)->kind == P_CHARACTER) { need_place(L, 2, &at); to = NULL; }
  else to = need_container(L, 2, &at);
  if (to && to->home) { at = chunk_location(to->home, to->loc); to = NULL; }
  if (to && c->player) return luaL_argerror(L, 2, "a player can only be moved to a place on the map");
  m = world_begin(w);
  e = to ? ref_move(w, c->owner, to) : move_character(w, c, &at);
  finish(L, w, m, e, "cannot move there");
  lua_settop(L, 1);
  return 1;
}

typedef struct leaving { script *s; uint64_t who; } leaving;

static void leave_now(void *ctx, void *payload)
{
  const leaving *l = payload;
  (void)ctx;
  if (l->s->hooks.leave_game) l->s->hooks.leave_game(l->s->hooks.ctx, l->who);
}

static int char_leave_game(lua_State *L)
{
  static const undo_ops ops = { NULL, leave_now };
  const container *c = check_character(L, 1);
  leaving *l;
  lua_settop(L, 1);
  if (!c->player) return 1;
  l = world_undo(need_world(L), &ops, sizeof *l);
  if (!l) return raise_err(L, ERR_NOMEM, "cannot leave");
  l->s = script_of(L);
  l->who = c->by_id.id;
  return 1;
}

/* Events ------------------------------------------------------------------- */

static event *need_event(lua_State *L)
{
  const proxy *p = check_proxy(L, 1, K_EVENT);
  const live_event *l = script_of(L)->events;
  while (l && l->serial != p->id) l = l->up;
  if (!l) luaL_error(L, "an event can only be used until its handler returns");
  return l->e;
}

static int ev_activity(lua_State *L)
{
  const str *z = activity_name(script_of(L)->w, need_event(L)->activity);
  if (z) lua_pushlstring(L, z->data, z->len); else lua_pushnil(L);
  return 1;
}

static int ev_actor(lua_State *L)
{
  const event *e = need_event(L);
  push_container(L, e->actor ? world_container(script_of(L)->w, e->actor) : NULL);
  return 1;
}

static int ev_subject(lua_State *L)
{
  const event *e = need_event(L);
  switch (e->subject_kind) {
    case SUBJ_REF: push_proxy(L, P_REF, e->subject); break;
    case SUBJ_CHARACTER: push_proxy(L, P_CHARACTER, e->subject); break;
    case SUBJ_LOCATION: push_proxy(L, P_LOCATION, e->subject); break;
    default: lua_pushnil(L); break;
  }
  return 1;
}

static int ev_origin(lua_State *L) { push_named(L, need_event(L)->origin); return 1; }
static int ev_distance(lua_State *L) { lua_pushinteger(L, (lua_Integer)need_event(L)->distance); return 1; }
static int ev_depth(lua_State *L) { lua_pushinteger(L, (lua_Integer)need_event(L)->depth); return 1; }
static int ev_old(lua_State *L) { push_value(L, &need_event(L)->old); return 1; }
static int ev_new(lua_State *L) { push_value(L, &need_event(L)->now); return 1; }
static int ev_data(lua_State *L) { push_value(L, &need_event(L)->data); return 1; }
static int ev_late(lua_State *L) { lua_pushnumber(L, (lua_Number)need_event(L)->late_ms / 1000.0); return 1; }
static int ev_is_request(lua_State *L) { lua_pushboolean(L, need_event(L)->request); return 1; }
static int ev_cancelled(lua_State *L) { lua_pushboolean(L, need_event(L)->cancelled); return 1; }

static int ev_key(lua_State *L)
{
  const str *z = need_event(L)->key;
  if (z) lua_pushlstring(L, z->data, z->len); else lua_pushnil(L);
  return 1;
}

static int ev_cancel(lua_State *L)
{
  event *e = need_event(L);
  if (!e->request) return luaL_error(L, "this has already happened and cannot be cancelled");
  e->cancelled = 1;
  return 0;
}

/* The member tables -------------------------------------------------------- */

typedef struct member { const char *name; lua_CFunction fn; int kinds, is_value; } member;

static const member members[] = {
  { "id", ref_id_text, K_REF | K_CHAR | K_LOC, 1 },
  { "object", ref_object, K_REF | K_BASE, 1 },
  { "count", ref_count, K_REF, 1 },
  { "base", ref_base, K_REF | K_BASE, 1 },
  { "copies", base_copies, K_REF | K_BASE, 1 },
  { "spawned", ref_spawned, K_REF, 1 },
  { "container", ref_container, K_REF, 1 },
  { "contents", ref_contents, K_REF, 1 },
  { "location", any_location, K_REF | K_CHAR | K_LOC, 1 },
  { "holder", ref_holder, K_REF, 1 },
  { "timer", ref_timer_left, K_REF, 1 },
  { "has_tag", ref_has_tag, K_REF | K_BASE, 0 },
  { "tags", ref_tags, K_REF | K_BASE, 0 },
  { "values", ref_values, K_REF | K_BASE, 0 },
  { "set", ref_set_many, K_REF | K_BASE, 0 },
  { "split", ref_split_off, K_REF, 0 },
  { "move_to", ref_move_to, K_REF, 0 },
  { "replace", ref_replace_with, K_REF, 0 },
  { "delete", ref_delete_it, K_REF, 0 },
  { "after", ref_after, K_REF, 0 },
  { "cancel_timer", ref_cancel_timer, K_REF, 0 },
  { "emit", ref_emit, K_REF, 0 },
  { "spawn", ref_spawn_one, K_REF, 0 },

  { "find", cont_find, K_CHAR | K_LOC, 0 },
  { "find_one", cont_find_one, K_CHAR | K_LOC, 0 },
  { "count", cont_count, K_CHAR | K_LOC, 0 },
  { "each", cont_each, K_CHAR | K_LOC, 0 },
  { "create", cont_create, K_CHAR | K_LOC, 0 },
  { "emit", cont_emit, K_CHAR | K_LOC, 0 },
  { "get", cont_get, K_CHAR | K_LOC, 0 },
  { "set", cont_set, K_CHAR | K_LOC, 0 },
  { "add", cont_add, K_CHAR | K_LOC, 0 },
  { "owner", cont_owner, K_CHAR | K_LOC, 1 },

  { "x", loc_x, K_LOC, 1 },
  { "y", loc_y, K_LOC, 1 },
  { "z", loc_z, K_LOC, 1 },
  { "terrain", loc_terrain, K_LOC, 1 },
  { "region", loc_region, K_LOC, 1 },
  { "blocks_move", loc_blocks_move, K_LOC, 1 },
  { "blocks_actions", loc_blocks_actions, K_LOC, 1 },
  { "set_terrain", loc_set_terrain, K_LOC, 0 },
  { "set_region", loc_set_region, K_LOC, 0 },
  { "characters", loc_characters, K_LOC, 0 },
  { "neighbor", loc_neighbor, K_LOC, 0 },
  { "exits", loc_exits, K_LOC, 0 },
  { "tell", loc_tell, K_LOC, 0 },

  { "name", char_name, K_CHAR, 1 },
  { "is_pc", char_is_pc, K_CHAR, 1 },
  { "is_muted", char_is_muted, K_CHAR, 1 },
  { "level", char_level, K_CHAR, 1 },
  { "idle", char_idle, K_CHAR, 1 },
  { "online", char_online, K_CHAR, 1 },
  { "screen", term_screen, K_CHAR | K_SESSION, 1 },
  { "text", term_text, K_CHAR | K_SESSION, 1 },
  { "act", char_act, K_CHAR, 0 },
  { "step", char_step, K_CHAR, 0 },
  { "move_to", char_move_to, K_CHAR, 0 },
  { "leave_game", char_leave_game, K_CHAR, 0 },

  { "activity", ev_activity, K_EVENT, 1 },
  { "actor", ev_actor, K_EVENT, 1 },
  { "subject", ev_subject, K_EVENT, 1 },
  { "origin", ev_origin, K_EVENT, 1 },
  { "distance", ev_distance, K_EVENT, 1 },
  { "depth", ev_depth, K_EVENT, 1 },
  { "key", ev_key, K_EVENT, 1 },
  { "old", ev_old, K_EVENT, 1 },
  { "new", ev_new, K_EVENT, 1 },
  { "late", ev_late, K_EVENT, 1 },
  { "data", ev_data, K_EVENT, 1 },
  { "is_request", ev_is_request, K_EVENT, 1 },
  { "cancelled", ev_cancelled, K_EVENT, 1 },
  { "cancel", ev_cancel, K_EVENT, 0 }
};

int reserved_name(lua_State *L, const char *p, size_t n) { (void)L; return script_name_reserved(p, n); }

int script_name_reserved(const char *p, size_t n)
{
  size_t i;
  for (i = 0; i < ARRAY_LEN(members); i++)
    if ((members[i].kinds & (K_REF | K_BASE)) && strlen(members[i].name) == n && memcmp(members[i].name, p, n) == 0) return 1;
  return 0;
}

/* Upvalue 1 is the table of members for this kind. */
static int proxy_index(lua_State *L)
{
  const proxy *p = to_proxy(L, 1);
  int t;
  size_t n;
  const char *z;
  if (!p) return luaL_error(L, "bad proxy");
  lua_settop(L, 2);
  lua_pushvalue(L, 2);
  t = lua_rawget(L, lua_upvalueindex(1));
  if (t == LUA_TFUNCTION) return 1;
  if (t == LUA_TNUMBER) {
    lua_Integer i = lua_tointeger(L, -1);
    lua_pop(L, 1);
    return members[i].fn(L);
  }
  if (lua_type(L, 2) != LUA_TSTRING) return luaL_error(L, "%s is not a list; it has no [%s]", a_kind(p), shown(L, 2));
  z = lua_tolstring(L, 2, &n);
  if (p->kind == P_REF) {
    view v;
    need_view(L, 1, &v);
    push_value(L, view_get(&v, z, n));
    return 1;
  }
  if (p->kind == P_BASE) {
    push_value(L, vtable_get(check_object(L, 1)->def.base, z, n));
    return 1;
  }
  return luaL_error(L, "%s has no '%s'", a_kind(p), shown(L, 2));
}

static int proxy_newindex(lua_State *L)
{
  const proxy *p = to_proxy(L, 1);
  if (!p) return luaL_error(L, "bad proxy");
  if (p->kind != P_REF && p->kind != P_BASE)
    return luaL_error(L, "nothing can be stored in %s; put a reference in it instead", a_kind(p));
  if (lua_type(L, 2) != LUA_TSTRING) return luaL_error(L, "values need names");
  set_one(L, need_world(L), 2, 3);
  return 0;
}

static int proxy_eq(lua_State *L)
{
  const proxy *a = to_proxy(L, 1), *b = to_proxy(L, 2);
  lua_pushboolean(L, a && b && a->kind == b->kind && a->id == b->id);
  return 1;
}

static int proxy_tostring(lua_State *L)
{
  const proxy *p = to_proxy(L, 1);
  world *w = script_of(L)->w;
  view v;
  if (!p) return luaL_error(L, "bad proxy");
  if (p->kind == P_REF && w->log.depth && world_view(w, p->id, &v) == ERR_OK) {
    lua_pushlstring(L, v.obj->name->data, v.obj->name->len);
    lua_pushliteral(L, " #");
    (void)ref_id_text(L);
    lua_concat(L, 3);
  } else if (p->kind == P_LOCATION && ID_KIND(p->id) == ID_LOCATION) {
    location at = location_of_id(p->id);
    lua_pushfstring(L, "location (%d, %d, %d)", (int)at.x, (int)at.y, (int)at.z);
  } else {
    lua_pushfstring(L, "%s #", kind_names[p->kind]);
    (void)ref_id_text(L);
    lua_concat(L, 2);
  }
  return 1;
}

static void make_kind(lua_State *L, int kind)
{
  size_t i;
  lua_newtable(L);                                        /* the metatable */
  lua_newtable(L);                                        /* the members */
  if (kind == P_CHARACTER || kind == P_SESSION) add_terminal(L, lua_gettop(L));
  if (kind == P_CHARACTER) add_tasks(L, lua_gettop(L));
  if (kind == P_TEXT) add_text(L, lua_gettop(L));
  for (i = 0; i < ARRAY_LEN(members); i++) {
    if (!(members[i].kinds & 1 << kind)) continue;
    if (members[i].is_value) lua_pushinteger(L, (lua_Integer)i); else lua_pushcfunction(L, members[i].fn);
    lua_setfield(L, -2, members[i].name);
  }
  lua_pushcclosure(L, kind == P_TEXT ? text_index : proxy_index, 1);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, proxy_newindex);
  lua_setfield(L, -2, "__newindex");
  lua_pushcfunction(L, proxy_eq);
  lua_setfield(L, -2, "__eq");
  lua_pushcfunction(L, proxy_tostring);
  lua_setfield(L, -2, "__tostring");
  if (kind == P_REF || kind == P_BASE) {
    lua_pushcfunction(L, ref_pairs);
    lua_setfield(L, -2, "__pairs");
  }
  lua_pushstring(L, kind_names[kind]);
  lua_setfield(L, -2, "__name");
  lua_pushboolean(L, 0);
  lua_setfield(L, -2, "__metatable");
  script_of(L)->metatables[kind] = luaL_ref(L, LUA_REGISTRYINDEX);
}

/* world.* ------------------------------------------------------------------ */

static int w_location(lua_State *L)
{
  lua_Integer v[3];
  location at;
  int i;
  for (i = 0; i < 3; i++) {
    v[i] = i == 2 ? luaL_optinteger(L, 3, 0) : luaL_checkinteger(L, i + 1);
    if (v[i] < -WORLD_XY_LIMIT || v[i] >= WORLD_XY_LIMIT) return luaL_error(L, "that is outside the world");
  }
  at.x = (int32_t)v[0];
  at.y = (int32_t)v[1];
  at.z = (int32_t)v[2];
  if (!location_valid(&at)) return luaL_error(L, "that is outside the world");
  push_location(L, &at);
  return 1;
}

static int w_object(lua_State *L)
{
  size_t n;
  const char *z = luaL_checklstring(L, 1, &n);
  const object *o = object_find(need_world(L), z, n);
  if (o && o->has_def) push_proxy(L, P_BASE, o->by_id.id); else lua_pushnil(L);
  return 1;
}

static int w_objects(lua_State *L)
{
  world *w = need_world(L);
  size_t n;
  const char *z = luaL_optlstring(L, 1, NULL, &n);
  uint64_t bit = z ? tag_bit(w, z, n, 0, NULL) : 0;
  const idnode *i = NULL;
  lua_Integer k = 0;
  lua_newtable(L);
  while ((!z || bit) && (i = idmap_next(&w->objects, i)) != NULL) {
    const object *o = (const object *)(const void *)i;
    if (script_work(script_of(L), 20)) break;
    if (!o->has_def || (z && !(o->def.tags & bit)) || o->by_id.id == WORLD_DATA_OBJECT) continue;
    lua_pushlstring(L, o->name->data, o->name->len);
    lua_rawseti(L, -2, ++k);
  }
  return 1;
}

static int w_find(lua_State *L)
{
  script *s = script_of(L);
  world *w = need_world(L);
  filter f;
  const idnode *i = NULL;
  lua_Integer n = 0;
  lua_Integer limit = 100;
  int where = 0;
  lua_settop(L, 1);
  if (lua_istable(L, 1) && lua_getfield(L, 1, "limit") != LUA_TNIL) limit = opt_limit(L);
  lua_settop(L, 1);
  if (lua_istable(L, 1) && lua_getfield(L, 1, "where") != LUA_TNIL) {
    need_option(L, lua_isfunction(L, -1), "where", "a function");
    where = lua_gettop(L);
  }
  read_filter(L, 1, &f, limit);
  if (where) f.limit = I64_MAX;
  lua_newtable(L);
  while (!f.impossible && n < f.limit && !must_stop(s) && (i = idmap_next(&w->refs, i)) != NULL) {
    ref *r = (ref *)(void *)(size_t)i;
    if (!fits_ref(s, &f, r) || r->by_id.id == WORLD_DATA_REF) continue;
    push_proxy(L, P_REF, r->by_id.id);
    lua_rawseti(L, -2, ++n);
  }
  apply_where(L, where, limit);
  return 1;
}

static int w_ref(lua_State *L)
{
  const char *z = luaL_checkstring(L, 1);
  uint64_t id = 0;
  view v;
  for (; *z >= '0' && *z <= '9'; z++) {
    if (id > (U64_MAX - 9) / 10) return nothing(L);
    id = id * 10 + (uint64_t)(*z - '0');
  }
  if (*z || world_view(need_world(L), id, &v) != ERR_OK) return nothing(L);
  push_proxy(L, P_REF, id);
  return 1;
}

static int w_pcs(lua_State *L)
{
  world *w = need_world(L);
  const link *l;
  lua_Integer n = 0;
  lua_newtable(L);
  for (l = w->all_pcs.next; l != &w->all_pcs; l = l->next) {
    push_container(L, LINK_OWNER(const pc, all, l)->body);
    lua_rawseti(L, -2, ++n);
  }
  return 1;
}

static int w_find_pc(lua_State *L)
{
  size_t n;
  const char *z = luaL_checklstring(L, 1, &n);
  const pc *p = world_find_pc(need_world(L), z, n);
  push_container(L, p ? p->body : NULL);
  return 1;
}

static void look_around(lua_State *L)
{
  script *s = script_of(L);
  location at;
  lua_Integer d = luaL_checkinteger(L, 2);
  int dir = lua_isnoneornil(L, 3) ? DIR_ALL : check_dir(L, 3);
  err e;
  need_place(L, 1, &at);
  if (d < 0) luaL_argerror(L, 2, "must not be negative");
  if (d > s->cfg->v[CFG_ACT_DISTANCE_MAX]) d = (lua_Integer)s->cfg->v[CFG_ACT_DISTANCE_MAX];
  s->seen.count = 0;
  e = sight_locations(s->w, &at, (unsigned)d, dir, &s->seen);
  if (e != ERR_OK) raise_err(L, e, "cannot look around");
}

static int w_locations_in_range(lua_State *L)
{
  const script *s = script_of(L);
  size_t i;
  look_around(L);
  lua_createtable(L, (int)s->seen.count, 0);
  for (i = 0; i < s->seen.count; i++) {
    push_location(L, &s->seen.v[i].at);
    lua_rawseti(L, -2, (lua_Integer)i + 1);
  }
  return 1;
}

static int w_pcs_in_range(lua_State *L)
{
  script *s = script_of(L);
  size_t i;
  lua_Integer n = 0;
  look_around(L);
  lua_newtable(L);
  for (i = 0; i < s->seen.count; i++) {
    const chunk *c = chunk_loaded(s->w, &s->seen.v[i].at);
    const pc *p;
    for (p = c ? c->pcs : NULL; p && !script_work(s, 4); p = p->next) {
      if (!location_same(&p->at, &s->seen.v[i].at)) continue;
      push_container(L, p->body);
      lua_rawseti(L, -2, ++n);
    }
  }
  return 1;
}

static int w_can_see(lua_State *L)
{
  location a, b;
  int yes = 0;
  err e;
  need_place(L, 1, &a);
  need_place(L, 2, &b);
  e = sight_between(script_of(L)->w, &a, &b, &yes);
  if (e != ERR_OK) return raise_err(L, e, "cannot look");
  lua_pushboolean(L, yes);
  return 1;
}

static int w_distance(lua_State *L)
{
  location a, b;
  unsigned d;
  if (!place_of(L, 1, &a) || !place_of(L, 2, &b)) return nothing(L);
  d = location_distance(&a, &b);
  if (d >= LEVELS_APART) return nothing(L);
  lua_pushinteger(L, (lua_Integer)d);
  return 1;
}

static int w_direction(lua_State *L)
{
  location a, b;
  int d;
  if (!place_of(L, 1, &a) || !place_of(L, 2, &b)) return nothing(L);
  d = location_direction(&a, &b);
  if (d == DIR_NONE) return nothing(L);
  lua_pushstring(L, dir_name(d));
  return 1;
}

static int w_path(lua_State *L)
{
  unsigned char dirs[1000];
  location a, b;
  unsigned n = 0, i;
  lua_Integer max = luaL_optinteger(L, 3, 50);
  err e;
  need_place(L, 1, &a);
  need_place(L, 2, &b);
  if (max < 1) return nothing(L);
  if (max > (lua_Integer)sizeof dirs) max = (lua_Integer)sizeof dirs;
  e = sight_path(script_of(L)->w, &a, &b, (unsigned)max, dirs, &n);
  if (e != ERR_OK) return raise_err(L, e, "cannot find a way");
  if (n == 0 && !location_same(&a, &b)) return nothing(L);
  lua_createtable(L, (int)n, 0);
  for (i = 0; i < n; i++) {
    lua_pushstring(L, dir_name(dirs[i]));
    lua_rawseti(L, -2, (lua_Integer)i + 1);
  }
  return 1;
}

static int w_tell_all(lua_State *L)
{
  script *s = script_of(L);
  const world *w = need_world(L);
  size_t n;
  const char *z = luaL_checklstring(L, 1, &n);
  const link *l;
  for (l = w->all_pcs.next; l != &w->all_pcs && !must_stop(s); l = l->next) {
    uint64_t id = LINK_OWNER(const pc, all, l)->body->by_id.id;
    err e = excepted(L, 2, id) ? ERR_OK : tell_later(s, id, SAY_LINE, z, n);
    if (e != ERR_OK) return raise_err(L, e, "cannot send this");
  }
  return 0;
}

static int w_time(lua_State *L)
{
  lua_pushnumber(L, (lua_Number)script_of(L)->w->now_ms / 1000.0);
  return 1;
}

static void put_int(lua_State *L, const char *key, lua_Integer v) { lua_pushinteger(L, v); lua_setfield(L, -2, key); }

static int w_date(lua_State *L)
{
  static const char *const days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
  int64_t now = time_wall_sec();
  wall_date d;
  time_local(now, &d);
  lua_createtable(L, 0, 8);
  put_int(L, "year", d.year);
  put_int(L, "month", d.month);
  put_int(L, "day", d.day);
  put_int(L, "hour", d.hour);
  put_int(L, "minute", d.minute);
  put_int(L, "second", d.second);
  put_int(L, "unix", (lua_Integer)now);
  lua_pushstring(L, days[d.weekday]);
  lua_setfield(L, -2, "weekday");
  return 1;
}

/* Chance ------------------------------------------------------------------- */

static int g_random(lua_State *L)
{
  lua_Integer low = 1, high;
  if (lua_isnoneornil(L, 1)) { lua_pushnumber(L, random_unit()); return 1; }
  if (lua_isnoneornil(L, 2)) high = luaL_checkinteger(L, 1);
  else { low = luaL_checkinteger(L, 1); high = luaL_checkinteger(L, 2); }
  if (low > high) return luaL_error(L, "random(%I, %I): the first must not be larger", low, high);
  lua_pushinteger(L, (lua_Integer)random_between(low, high));
  return 1;
}

static int g_chance(lua_State *L)
{
  lua_pushboolean(L, random_unit() * 100.0 < luaL_checknumber(L, 1));
  return 1;
}

static int g_pick(lua_State *L)
{
  lua_Integer n, i;
  luaL_checktype(L, 1, LUA_TTABLE);
  n = luaL_len(L, 1);
  if (n < 1) return nothing(L);
  i = (lua_Integer)random_between(1, n);
  lua_geti(L, 1, i);
  lua_pushinteger(L, i);
  return 2;
}

static int g_pick_weighted(lua_State *L)
{
  lua_Number total = 0, at;
  script *s = script_of(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 1);
  table_inside(L, 1);
  lua_pushnil(L);
  while (lua_next(L, 2)) {
    if (lua_type(L, -1) != LUA_TNUMBER || !(lua_tonumber(L, -1) >= 0)) return luaL_error(L, "weights must be numbers, not negative");
    total += lua_tonumber(L, -1);
    lua_pop(L, 1);
    if (script_work(s, 20)) return 0;
  }
  if (!(total > 0)) return nothing(L);
  at = random_unit() * total;
  lua_pushnil(L);
  while (lua_next(L, 2)) {
    at -= lua_tonumber(L, -1);
    lua_pop(L, 1);
    if (script_work(s, 20)) return 0;
    if (at < 0) return 1;                                  /* the key */
  }
  return nothing(L);
}

#define SHUFFLE_MAX 100000

static int g_shuffle(lua_State *L)
{
  lua_Integer i, n;
  luaL_checktype(L, 1, LUA_TTABLE);
  n = luaL_len(L, 1);
  if (n > SHUFFLE_MAX) return luaL_error(L, "too long to shuffle, at most %d", (int)SHUFFLE_MAX);
  if (n > 0 && script_work(script_of(L), (size_t)n * 100)) return 0;
  lua_createtable(L, (int)n, 0);                           /* a new list: the old may be read-only */
  for (i = 1; i <= n; i++) { lua_geti(L, 1, i); lua_rawseti(L, -2, i); }
  for (i = n; i > 1; i--) {
    lua_Integer k = (lua_Integer)random_between(1, i);
    lua_rawgeti(L, -1, i);
    lua_rawgeti(L, -2, k);
    lua_rawseti(L, -3, i);
    lua_rawseti(L, -2, k);
  }
  return 1;
}

/* "2d6+1", "d20", "3d4+2d6-1" */
static int g_dice(lua_State *L)
{
  size_t len;
  const char *text = luaL_checklstring(L, 1, &len), *z = text;
  lua_Integer total = 0;
  int sign = 1, terms = 0;
  for (;;) {
    lua_Integer n = 0, sides = 0, i;
    int digits = 0;
    while (*z == ' ') z++;
    for (; *z >= '0' && *z <= '9' && digits < 7; z++, digits++) n = n * 10 + (*z - '0');
    if (*z == 'd' || *z == 'D') {
      if (!digits) n = 1;
      for (z++, digits = 0; *z >= '0' && *z <= '9' && digits < 7; z++, digits++) sides = sides * 10 + (*z - '0');
      if (sides < 1 || n > 1000) break;
      (void)script_work(script_of(L), (size_t)n * 30);
      for (i = 0; i < n; i++) total += sign * (lua_Integer)random_between(1, sides);
    } else {
      if (!digits) break;
      total += sign * n;
    }
    while (*z == ' ') z++;
    if (z == text + len) { lua_pushinteger(L, total); return 1; }
    if ((*z != '+' && *z != '-') || ++terms > 20) break;
    sign = *z++ == '-' ? -1 : 1;
  }
  return luaL_error(L, "'%s' is not a dice roll such as \"2d6+1\"", shown(L, 1));
}

static int g_clamp(lua_State *L)
{
  luaL_checknumber(L, 1);
  luaL_checknumber(L, 2);
  luaL_checknumber(L, 3);
  lua_pushvalue(L, lua_compare(L, 1, 2, LUA_OPLT) ? 2 : lua_compare(L, 3, 1, LUA_OPLT) ? 3 : 1);
  return 1;
}

static int g_round(lua_State *L)
{
  lua_Integer digits = luaL_optinteger(L, 2, 0);
  lua_Number v = luaL_checknumber(L, 1), scale;
  if (lua_isinteger(L, 1) && digits >= 0) { lua_settop(L, 1); return 1; }
  if (digits > 15) digits = 15;                            /* a double has no more */
  if (digits < -15) digits = -15;
  scale = pow(10, (double)(digits < 0 ? -digits : digits));
  if (digits > 0) {
    lua_Number r = floor(v * scale + 0.5) / scale;
    lua_pushnumber(L, r - r == 0 ? r : v);                 /* too large to have such digits */
    return 1;
  }
  v = digits < 0 ? floor(v / scale + 0.5) * scale : floor(v + 0.5);
  if (v >= -9e15 && v <= 9e15) lua_pushinteger(L, (lua_Integer)v); else lua_pushnumber(L, v);
  return 1;
}

/* log("a", 5, ref): one line in the script log. */
static int to_log(lua_State *L, log_level level)
{
  int i, n = lua_gettop(L);
  luaL_Buffer b;
  lua_Debug ar;
  const char *z;
  size_t len;
  for (i = 1; i <= n; i++) { (void)luaL_tolstring(L, i, NULL); lua_replace(L, i); }
  luaL_buffinit(L, &b);
  for (i = 1; i <= n; i++) {
    if (i > 1) luaL_addchar(&b, ' ');
    lua_pushvalue(L, i);
    luaL_addvalue(&b);
  }
  luaL_pushresult(&b);
  z = lua_tolstring(L, -1, &len);
  if (len > 4096) len = 4096;
  if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar)) log_script(level, ar.short_src, ar.currentline, z, len);
  else log_script(level, "?", 0, z, len);
  return 0;
}

static int g_log(lua_State *L) { return to_log(L, LOG_INFO); }
static int g_warn(lua_State *L) { return to_log(L, LOG_WARN); }

void open_api(lua_State *L)
{
  static const luaL_Reg in_world[] = {
    { "location", w_location }, { "object", w_object }, { "objects", w_objects }, { "find", w_find },
    { "ref", w_ref }, { "pcs", w_pcs }, { "find_pc", w_find_pc }, { "pcs_in_range", w_pcs_in_range },
    { "locations_in_range", w_locations_in_range }, { "can_see", w_can_see }, { "distance", w_distance },
    { "direction", w_direction }, { "path", w_path }, { "tell_all", w_tell_all }, { "time", w_time },
    { "date", w_date }, { NULL, NULL }
  };
  static const luaL_Reg global[] = {
    { "random", g_random }, { "chance", g_chance }, { "pick", g_pick }, { "pick_weighted", g_pick_weighted },
    { "shuffle", g_shuffle }, { "dice", g_dice }, { "clamp", g_clamp }, { "round", g_round },
    { "log", g_log }, { "print", g_log }, { "warn", g_warn }, { NULL, NULL }
  };
  int k;
  for (k = P_REF; k < P_KINDS; k++) make_kind(L, k);
  luaL_setfuncs(L, global, 0);
  lua_newtable(L);
  luaL_setfuncs(L, in_world, 0);
  push_proxy(L, P_REF, WORLD_DATA_REF);
  lua_setfield(L, -2, "data");
  lua_setfield(L, -2, "world");
}
