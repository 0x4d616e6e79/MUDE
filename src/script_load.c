/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Loading content. New files are read into a set of their own; only when all
 * of it is good does the game switch to them, and that step cannot fail.
 */
#include "script_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "markup.h"
#include "platform_file.h"
#include "platform_time.h"

#define SCRIPT_BYTES 1048576u
#define HELP_MAX 65536u
#define BASE_MAX 1000u                 /* values of one object */

#define PROBLEM_MAX 400u

void add_problem(script *s, const char *path, const char *text)
{
  const char *end = strstr(text, "\nstack traceback:");
  size_t n = end ? (size_t)(end - text) : strlen(text), cut = PROBLEM_MAX;
  if (!s->problems) return;
  if (strncmp(text, path, strlen(path)) != 0) { log_escape(s->problems, path, strlen(path)); buf_add_z(s->problems, ": "); }
  while (n > PROBLEM_MAX && cut > PROBLEM_MAX - 4 && ((unsigned char)text[cut] & 0xC0) == 0x80) cut--;       /* not inside a character */
  log_escape(s->problems, text, n > PROBLEM_MAX ? cut : n);
  if (n > PROBLEM_MAX) buf_add_z(s->problems, "...");
  buf_add_c(s->problems, '\n');
}

/* Sets of files ------------------------------------------------------------ */

static err set_reserve(file_set *f, size_t cap)
{
  script_file **grown;
  if (cap <= f->cap) return ERR_OK;
  grown = mem_resize(MEM_GENERAL, f->v, cap * sizeof *grown);
  if (!grown) return ERR_NOMEM;
  f->v = grown;
  f->cap = cap;
  return ERR_OK;
}

static void drop_ref(script *s, int *ref)
{
  luaL_unref(s->cur, LUA_REGISTRYINDEX, *ref);
  *ref = LUA_NOREF;
}

static void free_listeners(script *s, object_def *d)
{
  uint32_t i;
  for (i = 0; i < d->listener_count; i++) drop_ref(s, &d->listeners[i].fn);
}

void free_file(script *s, script_file *f)
{
  unsigned i;
  if (!f) return;
  free_listeners(s, &f->def);
  object_def_free(&f->def);
  str_unref(f->object_name);
  str_unref(f->cmd.name);
  str_unref(f->cmd.help);
  for (i = 0; i < f->cmd.alias_count; i++) str_unref(f->cmd.aliases[i]);
  for (i = 0; i < f->use_count; i++) str_unref(f->uses[i]);
  mem_free(f->uses);
  drop_ref(s, &f->env);
  drop_ref(s, &f->handle);
  drop_ref(s, &f->cmd.fn);
  drop_ref(s, &f->fn_chargen);
  drop_ref(s, &f->fn_migrate);
  drop_ref(s, &f->fn_prompt);
  mem_free(f);
}

static object *object_of_file(const script *s, const script_file *f)
{
  return f->object_name ? object_find(s->w, f->object_name->data, f->object_name->len) : NULL;
}

/* Also takes objects out of the game when these are the files in use. */
void free_files(script *s, file_set *set)
{
  size_t i;
  for (i = 0; i < set->count; i++) {
    script_file *f = set->v[i];
    object *o = object_of_file(s, f);
    if (o && o->has_def && o->def.script == f) object_undefine(s->w, o, &f->def);
    free_file(s, f);
  }
  mem_free(set->v);
  memset(set, 0, sizeof *set);
}

/* object { } --------------------------------------------------------------- */

script_file *opening(lua_State *L, int kind, const char *what)
{
  script_file *f = script_of(L)->opening;
  if (!f || f->kind != kind) luaL_error(L, "%s can only be used while a file of that kind loads", what);
  return f;
}

static void need_err(lua_State *L, err e, const char *what) { if (e != ERR_OK) raise_err(L, e, what); }

/* Checks what the core itself reads, and leaves the rest alone. */
static void check_base_value(lua_State *L, const char *key)     /* the value is on top */
{
  size_t n;
  const char *z;
  style_change st;
  if (strcmp(key, "name") == 0 || strcmp(key, "glyph") == 0 || strcmp(key, "glyph_wide") == 0) {
    if (lua_type(L, -1) != LUA_TSTRING) luaL_error(L, "%s must be text", key);
    z = lua_tolstring(L, -1, &n);
    if (key[0] == 'g' && text_width(z, n) != 1 && !(key[5] && text_width(z, n) == 2)) luaL_error(L, "%s must be one character", key);
  } else if (strcmp(key, "color") == 0) {
    z = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &n) : NULL;
    if (!z || !style_parse(z, n, &st)) luaL_error(L, "color must be a color or style, such as \"green\"");
  } else if (strcmp(key, "blocks_move") == 0 || strcmp(key, "blocks_actions") == 0) {
    if (!lua_isboolean(L, -1)) luaL_error(L, "%s must be true or false", key);
  }
}

/* New files number their tags for themselves; place_tags finds the place of
 * each in the world's list. */
static uint64_t tag_for(lua_State *L, const char *p, size_t n)
{
  script *s = script_of(L);
  unsigned i;
  for (i = 0; i < s->tag_count; i++) if (str_is(s->tags[i], p, n)) return (uint64_t)1 << i;
  if (i == ARRAY_LEN(s->tags)) luaL_error(L, "there can be at most 64 different tags");
  s->tags[i] = str_new(p, n);
  if (!s->tags[i]) raise_err(L, ERR_NOMEM, "cannot add a tag");
  s->tag_count++;
  return (uint64_t)1 << i;
}

static int l_object(lua_State *L)
{
  static const char *const own[] = { "id", "tags", "max_copies", "carries", "holds" };
  script *s = script_of(L);
  script_file *f = opening(L, FILE_OBJECT, "object");
  object_def *d = &f->def;
  const char *z, *why;
  size_t n, i;
  lua_Integer k, count;
  int base;
  err e;
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 1);
  if (f->has_object) return luaL_error(L, "there can be only one object { } in a file");
  f->has_object = 1;
  if (lua_getfield(L, 1, "id") != LUA_TSTRING) return luaL_error(L, "object needs an id = \"name\"");
  z = lua_tolstring(L, -1, &n);
  if (!object_name_valid(z, n)) return luaL_error(L, "'%s' is not a good id: use small letters, digits and _", shown(L, -1));
  if (strlen(path_name(f->path)) != n + 4 || memcmp(path_name(f->path), z, n) != 0) return luaL_error(L, "the id is '%s', but the file is %s", z, f->path);
  f->object_name = str_new(z, n);
  if (!f->object_name) return raise_err(L, ERR_NOMEM, "cannot load the object");
  if (lua_getfield(L, 1, "tags") != LUA_TNIL) {
    need_option(L, lua_istable(L, -1), "tags", "a list of names");
    count = luaL_len(L, -1);
    if (count > (lua_Integer)ARRAY_LEN(s->tags)) return luaL_error(L, "an object can have at most %d tags", (int)ARRAY_LEN(s->tags));
    only_list(L, -1, count, "tags");
    for (k = 1; k <= count; k++) {
      if (lua_geti(L, -1, k) != LUA_TSTRING) return luaL_error(L, "tags must be a list of names");
      z = lua_tolstring(L, -1, &n);
      if (!object_name_valid(z, n)) return luaL_error(L, "'%s' is not a good tag", shown(L, -1));
      d->tags |= tag_for(L, z, n);
      lua_pop(L, 1);
    }
  }
  if (lua_getfield(L, 1, "max_copies") != LUA_TNIL) {
    if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 1) return luaL_error(L, "max_copies must be a whole number above 0");
    d->max_copies = (uint64_t)lua_tointeger(L, -1);
  }
  lua_settop(L, 1);
  if (lua_getfield(L, 1, "carries") != LUA_TNIL) d->owns = CONT_CHARACTER;
  if (lua_getfield(L, 1, "holds") != LUA_TNIL) {
    if (d->owns) return luaL_error(L, "an object can have carries or holds, not both");
    d->owns = CONT_LOCATION;
  }
  e = to_supplies(L, d->owns == CONT_CHARACTER ? 2 : 3, &d->supplies, &d->supply_count, &why);
  if (e != ERR_OK) return luaL_error(L, "%s %s", d->owns == CONT_CHARACTER ? "carries" : "holds", e == ERR_NOMEM ? err_text(e) : why);
  /* Everything else is a shared value. */
  lua_settop(L, 1);
  lua_newtable(L);
  base = lua_gettop(L);
  table_inside(L, 1);
  lua_pushnil(L);
  while (lua_next(L, -2)) {
    int skip = 0;
    if (lua_type(L, -2) != LUA_TSTRING) return luaL_error(L, "every value of an object needs a name");
    z = lua_tolstring(L, -2, &n);
    for (i = 0; i < ARRAY_LEN(own); i++) skip |= strcmp(own[i], z) == 0;
    if (!skip) {
      if (reserved_name(L, z, n)) return luaL_error(L, "'%s' already means something on every reference; use another name", shown(L, -2));
      check_base_value(L, z);
      lua_pushvalue(L, -2);
      lua_pushvalue(L, -2);
      lua_rawset(L, base);
    }
    lua_pop(L, 1);
  }
  e = to_values(L, base, BASE_MAX, &d->base);
  if (e != ERR_OK) return raise_value(L, e, "the values of the object");
  for (i = 0; d->base && i < d->base->count; i++) need_err(L, value_allowed(s->w, &d->base->e[i].val), "a value of the object is too large");
  d->script = f;
  return 0;
}

/* listen { } --------------------------------------------------------------- */

static int one_of(lua_State *L, const char *key, const char *const *names, const char *what)
{
  int i;
  const char *z = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
  for (i = 0; names[i]; i++) if (strcmp(z, names[i]) == 0) return i;
  need_option(L, 0, key, what);
  return 0;
}

static int l_listen(lua_State *L)
{
  static const char *const keys[] = { "activity", "scope", "actor", "actor_tag", "handler", NULL };
  static const char *const scopes[] = { "reach", "self", "here", NULL };
  static const char *const actors[] = { "any", "pc", "npc", NULL };
  script *s = script_of(L);
  script_file *f = opening(L, FILE_OBJECT, "listen");
  object_def *d = &f->def;
  listener l, *grown;
  const char *z;
  size_t n;
  memset(&l, 0, sizeof l);
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 1);
  only_options(L, 1, keys, "listen");
  if (d->listener_count >= 64) return luaL_error(L, "too many listeners");
  if (lua_getfield(L, 1, "activity") != LUA_TSTRING) return luaL_error(L, "listen needs an activity = \"name\"");
  z = lua_tolstring(L, -1, &n);
  if (!object_name_valid(z, n)) return luaL_error(L, "'%s' is not a good name for an activity", shown(L, -1));
  need_err(L, activity_add(s->w, z, n, &l.activity), "cannot listen");
  l.scope = SCOPE_REACH;
  if (lua_getfield(L, 1, "scope") == LUA_TNUMBER) {
    lua_Integer c = lua_isinteger(L, -1) ? lua_tointeger(L, -1) : -1;
    if (c < 0 || c > s->cfg->v[CFG_ACT_DISTANCE_MAX]) return luaL_error(L, "scope must be self, here, reach or a number of locations");
    l.scope = SCOPE_WITHIN;
    l.within = (uint8_t)c;
  } else if (!lua_isnil(L, -1)) {
    static const uint8_t codes[] = { SCOPE_REACH, SCOPE_SELF, SCOPE_HERE };
    l.scope = codes[one_of(L, "scope", scopes, "self, here, reach or a number of locations")];
  }
  if (lua_getfield(L, 1, "actor") != LUA_TNIL) {
    static const uint8_t codes[] = { ACTOR_ANY, ACTOR_PC, ACTOR_NPC };
    l.actor = codes[one_of(L, "actor", actors, "any, pc or npc")];
  }
  if (lua_getfield(L, 1, "actor_tag") != LUA_TNIL) {
    need_option(L, lua_type(L, -1) == LUA_TSTRING, "actor_tag", "the name of a tag");
    z = lua_tolstring(L, -1, &n);
    if (!object_name_valid(z, n)) return luaL_error(L, "'%s' is not a good tag", shown(L, -1));
    l.actor_tag = tag_for(L, z, n);
  }
  if (lua_getfield(L, 1, "handler") != LUA_TSTRING) return luaL_error(L, "listen needs a handler = \"function name\"");
  l.fn = luaL_ref(L, LUA_REGISTRYINDEX);                  /* the name, until the file has run */
  grown = mem_resize(MEM_WORLD, d->listeners, (d->listener_count + 1) * sizeof *grown);
  if (!grown) { luaL_unref(L, LUA_REGISTRYINDEX, l.fn); return raise_err(L, ERR_NOMEM, "cannot listen"); }
  d->listeners = grown;
  grown[d->listener_count++] = l;
  return 0;
}

/* command { } -------------------------------------------------------------- */

static int command_name_valid(const char *z, size_t n)
{
  const unsigned char *p = (const unsigned char *)z;
  size_t i;
  if (n == 0 || n > 32) return 0;
  for (i = 0; i < n; i++) if (p[i] <= ' ' || p[i] >= 127 || p[i] == '@' || p[i] == '{' || (p[i] >= 'A' && p[i] <= 'Z')) return 0;
  return 1;
}

static int l_command(lua_State *L)
{
  static const char *const keys[] = { "aliases", "level", "help", NULL };
  script_file *f = opening(L, FILE_COMMAND, "command");
  command *c = &f->cmd;
  lua_Integer i, n;
  size_t len;
  const char *z;
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 1);
  only_options(L, 1, keys, "command");
  if (f->has_object) return luaL_error(L, "there can be only one command { } in a file");
  f->has_object = 1;
  if (lua_getfield(L, 1, "level") != LUA_TNIL) {
    if (!lua_isinteger(L, -1)) return luaL_error(L, "level must be a whole number");
    c->level = (int64_t)lua_tointeger(L, -1);
  }
  if (lua_getfield(L, 1, "help") != LUA_TNIL) {
    need_option(L, lua_type(L, -1) == LUA_TSTRING, "help", "text");
    z = lua_tolstring(L, -1, &len);
    if (len > HELP_MAX) return luaL_error(L, "help can have at most %d bytes", (int)HELP_MAX);
    c->help = str_in(MEM_GENERAL, z, len);
    if (!c->help) return raise_err(L, ERR_NOMEM, "cannot load the command");
  }
  if (lua_getfield(L, 1, "aliases") == LUA_TNIL) return 0;
  need_option(L, lua_istable(L, -1), "aliases", "a list of words");
  n = luaL_len(L, -1);
  if (n > ALIASES_MAX) return luaL_error(L, "a command can have at most %d aliases", (int)ALIASES_MAX);
  only_list(L, -1, n, "aliases");
  for (i = 1; i <= n; i++) {
    str *a;
    if (lua_geti(L, -1, i) != LUA_TSTRING) return luaL_error(L, "aliases must be a list of words");
    z = lua_tolstring(L, -1, &len);
    if (!command_name_valid(z, len)) return luaL_error(L, "'%s' cannot be an alias", shown(L, -1));
    a = str_in(MEM_GENERAL, z, len);
    if (!a) return raise_err(L, ERR_NOMEM, "cannot load the command");
    c->aliases[c->alias_count++] = a;
    lua_pop(L, 1);
  }
  return 0;
}

/* use("lib/combat") -------------------------------------------------------- */

static int handle_write(lua_State *L) { return luaL_error(L, "a shared library is read-only"); }

/* Remembers it, so that nobody can take the library away. */
static err note_use(script_file *f, const char *path)
{
  unsigned i;
  size_t n = strlen(path);
  str **grown;
  for (i = 0; i < f->use_count; i++) if (str_is(f->uses[i], path, n)) return ERR_OK;
  grown = mem_resize(MEM_GENERAL, f->uses, (f->use_count + 1) * sizeof *grown);
  if (!grown) return ERR_NOMEM;
  f->uses = grown;
  grown[f->use_count] = str_in(MEM_GENERAL, path, n);
  if (!grown[f->use_count]) return ERR_NOMEM;
  f->use_count++;
  return ERR_OK;
}

static int l_use(lua_State *L)
{
  script *s = script_of(L);
  size_t n;
  const char *z = luaL_checklstring(L, 1, &n);
  char path[128];
  script_file *f;
  err e;
  if (n > 4 && memcmp(z + n - 4, ".lua", 4) == 0) n -= 4;
  if (n < 5 || n > 100 || memcmp(z, "lib/", 4) != 0) return luaL_error(L, "use needs a path such as \"lib/combat\"");
  if (!content_path_valid(z + 4, n - 4)) return luaL_error(L, "'%s' is not a good path", shown(L, 1));
  (void)snprintf(path, sizeof path, "%.*s.lua", (int)n, z);
  f = s->staging ? find_file(&s->staged, path) : NULL;
  if (f && f->busy) return luaL_error(L, "%s and this file use each other", path);
  if (!f && s->staging != 2) f = find_file(&s->files, path);
  if (!f) {
    if (!s->opening) return luaL_error(L, "there is no %s", path);
    e = load_file(s, path, FILE_LIB, &f);
    if (e != ERR_OK) return luaL_error(L, "%s could not be loaded", path);
  }
  if (s->opening) need_err(L, note_use(s->opening, path), "cannot use a library");
  lua_rawgeti(L, LUA_REGISTRYINDEX, f->handle);
  return 1;
}

void open_loader(lua_State *L)
{
  static const luaL_Reg fns[] = {
    { "object", l_object }, { "listen", l_listen }, { "command", l_command }, { "use", l_use }, { "map", make_map },
    { NULL, NULL }
  };
  luaL_setfuncs(L, fns, 0);
}

/* One file ----------------------------------------------------------------- */

typedef struct reading { script *s; script_file *f; const char *text; size_t n; } reading;

/* A function the file must or may define. */
static int find_function(lua_State *L, int env, const char *name, int needed)
{
  int t;
  lua_pushstring(L, name);
  t = lua_rawget(L, env);
  if (t == LUA_TFUNCTION) return luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pop(L, 1);
  if (needed || t != LUA_TNIL) {
    lua_pushstring(L, name);
    luaL_error(L, "this file must define function %s", shown(L, -1));
  }
  return LUA_NOREF;
}

static void make_handle(lua_State *L, script_file *f, int target)
{
  lua_newtable(L);
  lua_newtable(L);
  lua_pushvalue(L, target);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, handle_write);
  lua_setfield(L, -2, "__newindex");
  lua_pushboolean(L, 0);
  lua_setfield(L, -2, "__metatable");
  lua_setmetatable(L, -2);
  f->handle = luaL_ref(L, LUA_REGISTRYINDEX);
}

static int run_file(lua_State *L)
{
  reading *r = lua_touserdata(L, 1);
  script *s = r->s;
  script_file *f = r->f;
  char where[140];
  int env, results;
  uint32_t i;
  (void)snprintf(where, sizeof where, "@%s", f->path);
  if (luaL_loadbufferx(L, r->text, r->n, where, "t") != LUA_OK) return lua_error(L);
  lua_newtable(L);
  env = lua_gettop(L);
  lua_newtable(L);
  lua_rawgeti(L, LUA_REGISTRYINDEX, s->globals);
  lua_setfield(L, -2, "__index");
  lua_pushboolean(L, 0);
  lua_setfield(L, -2, "__metatable");
  lua_setmetatable(L, env);
  lua_pushvalue(L, env);
  if (!lua_setupvalue(L, env - 1, 1)) lua_pop(L, 1);
  lua_pushvalue(L, env - 1);
  lua_call(L, 0, 1);
  results = lua_gettop(L);
  switch (f->kind) {
    case FILE_OBJECT:
      if (!f->has_object) return luaL_error(L, "this file must describe an object { id = ... }");
      for (i = 0; i < f->def.listener_count; i++) {
        int fn;
        lua_rawgeti(L, LUA_REGISTRYINDEX, f->def.listeners[i].fn);
        fn = find_function(L, env, lua_tostring(L, -1), 1);
        luaL_unref(L, LUA_REGISTRYINDEX, f->def.listeners[i].fn);
        f->def.listeners[i].fn = fn;
        lua_pop(L, 1);
      }
      break;
    case FILE_COMMAND: {
      char name[80];
      const char *word = path_name(f->path);
      size_t n = strlen(word) - 4;                        /* .lua */
      if (!f->cmd.name) f->cmd.name = str_in(MEM_GENERAL, word, n);
      if (!f->cmd.name) return raise_err(L, ERR_NOMEM, "cannot load the command");
      (void)snprintf(name, sizeof name, "cmd_%.*s", (int)n, word);
      f->cmd.fn = find_function(L, env, name, 1);
      break;
    }
    case FILE_CHARGEN:
      f->fn_chargen = find_function(L, env, "chargen", 1);
      f->fn_migrate = find_function(L, env, "migrate", 0);
      lua_pushliteral(L, "version");
      if (lua_rawget(L, env) != LUA_TNIL) {
        if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 0 || lua_tointeger(L, -1) > 1000000000) return luaL_error(L, "version must be a whole number");
        f->version = (int64_t)lua_tointeger(L, -1);
      }
      break;
    case FILE_PROMPT: f->fn_prompt = find_function(L, env, "prompt", 1); break;
    default: break;
  }
  if (lua_istable(L, results)) freeze(L, results);
  freeze(L, env);
  if (f->kind == FILE_LIB) make_handle(L, f, lua_istable(L, results) ? results : env);
  lua_pushvalue(L, env);
  f->env = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

static script_file *new_file(const char *path, int kind)
{
  script_file *f = mem_zalloc(MEM_GENERAL, sizeof *f);
  if (!f) return NULL;
  (void)snprintf(f->path, sizeof f->path, "%s", path);
  f->kind = kind;
  f->loaded_at = time_wall_sec();
  f->env = f->handle = f->cmd.fn = f->fn_chargen = f->fn_migrate = f->fn_prompt = LUA_NOREF;
  f->version = 1;
  return f;
}

/* On success the file belongs to s->staged. */
err load_file(script *s, const char *path, int kind, script_file **out)
{
  char full[PATH_TEXT_MAX * 2 + 140], *text = NULL;
  size_t n = 0;
  reading r;
  lua_State *L = s->cur;
  int top = lua_gettop(L);
  script_file *before = s->opening, *f;
  err e = set_reserve(&s->staged, s->staged.count + 16);
  *out = NULL;
  if (e != ERR_OK) return e;
  config_path(s->cfg, s->cfg->content_dir, path, full, sizeof full);
  e = file_read_all(full, SCRIPT_BYTES, &text, &n);
  if (e != ERR_OK) { add_problem(s, path, e == ERR_NOT_FOUND ? "there is no such file" : err_text(e)); return e; }
  f = new_file(path, kind);
  if (!f) { free(text); return ERR_NOMEM; }
  f->busy = 1;
  s->staged.v[s->staged.count++] = f;                     /* so that a circle is noticed */
  r.s = s;
  r.f = f;
  r.text = text;
  r.n = n;
  if (n >= 3 && memcmp(text, "\xef\xbb\xbf", 3) == 0) { r.text += 3; r.n -= 3; }  /* the mark that some editors begin a file with */
  s->opening = f;
  e = script_protected(s, L, run_file, &r);
  s->opening = before;
  free(text);
  f->busy = 0;
  if (e != ERR_OK) {
    const char *why = lua_gettop(L) > top ? lua_tostring(L, top + 1) : NULL;
    size_t i;
    add_problem(s, path, why ? why : err_text(e));
    lua_settop(L, top);
    for (i = 0; s->staged.v[i] != f; i++) {}
    memmove(s->staged.v + i, s->staged.v + i + 1, (s->staged.count - i - 1) * sizeof *s->staged.v);
    s->staged.count--;
    free_file(s, f);
    return e;
  }
  *out = f;
  return ERR_OK;
}

err load_with_limits(script *s, const char *path, int kind)
{
  script_file *f;
  err e;
  if (find_file(&s->staged, path)) return ERR_OK;         /* another file used it already */
  limits_begin(s);
  s->deadline_us += 9000u * (uint64_t)s->cfg->v[CFG_SCRIPT_COMMAND_MS];      /* ten times as long: loading happens rarely */
  e = load_file(s, path, kind, &f);
  limits_end(s);
  return e;
}

/* All files ---------------------------------------------------------------- */

typedef struct listing { script *s; const char *dir; int kind; err first; } listing;

int content_path_valid(const char *p, size_t n)
{
  size_t i, from = 0;
  if (n > CONTENT_PATH_MAX) return 0;
  for (i = 0; i <= n; i++) {
    if (i < n && p[i] != '/') continue;
    if (!object_name_valid(p + from, i - from)) return 0;
    from = i + 1;
  }
  return 1;
}

const char *path_name(const char *path)
{
  const char *slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

const char *content_path_problem(size_t n)
{
  return n > CONTENT_PATH_MAX ? "the path is too long" : "a file or folder name may only have small letters, digits and _, and starts with no digit";
}

static err take_name(void *ctx, const char *name)
{
  listing *l = ctx;
  char path[128];
  size_t n = strlen(name) - 4;
  err e;
  if (!content_path_valid(name, n)) {
    (void)snprintf(path, sizeof path, "%s/%.100s", l->dir, name);
    add_problem(l->s, path, content_path_problem(n));
    e = ERR_ARG;
  } else {
    (void)snprintf(path, sizeof path, "%s/%s", l->dir, name);
    e = load_with_limits(l->s, path, l->kind);
  }
  if (e == ERR_NOMEM) return e;
  if (e != ERR_OK && l->first == ERR_OK) l->first = e;    /* go on: report everything at once */
  return ERR_OK;
}

static const struct { const char *dir; int kind; } folders[] = {
  { "lib", FILE_LIB }, { "objects", FILE_OBJECT }, { "commands", FILE_COMMAND }
};

/* Files that nothing loads: most likely a folder with a mistyped name. */

#define STRAY_BYTES 4000u              /* so much about them is enough */

typedef struct straying { script *s; const char *folder; int found; } straying;

static err stray_file(void *ctx, const char *name)
{
  straying *g = ctx;
  char path[200];
  if (!g->folder && (strcmp(name, "chargen.lua") == 0 || strcmp(name, "prompt.lua") == 0)) return ERR_OK;
  (void)snprintf(path, sizeof path, "%.90s%s%.100s", g->folder ? g->folder : "", g->folder ? "/" : "", name);
  add_problem(g->s, path, "nothing loads this file: it belongs into objects, commands, lib or maps");
  g->found = 1;
  return g->s->problems && g->s->problems->len > STRAY_BYTES ? ERR_ARG : ERR_OK;
}

static err stray_folder(void *ctx, const char *name)
{
  straying *g = ctx;
  char full[PATH_TEXT_MAX * 2 + 40];
  size_t i;
  err e;
  for (i = 0; i < ARRAY_LEN(folders); i++) if (strcmp(name, folders[i].dir) == 0) return ERR_OK;
  if (strcmp(name, "maps") == 0) return ERR_OK;
  config_path(g->s->cfg, g->s->cfg->content_dir, name, full, sizeof full);
  g->folder = name;
  e = dir_tree(full, ".lua", stray_file, g);
  g->folder = NULL;
  if (e == ERR_OK || e == ERR_NOT_FOUND || e == ERR_NOMEM || e == ERR_ARG) return e == ERR_NOT_FOUND ? ERR_OK : e;
  add_problem(g->s, name, e == ERR_LIMIT ? FOLDERS_PROBLEM : err_text(e));
  g->found = 1;
  return ERR_OK;
}

static err find_strays(script *s)
{
  char full[PATH_TEXT_MAX * 2 + 40];
  straying g;
  err e;
  g.s = s;
  g.folder = NULL;
  g.found = 0;
  config_path(s->cfg, s->cfg->content_dir, NULL, full, sizeof full);
  e = dir_each(full, ".lua", stray_file, &g);
  if (e == ERR_OK) e = dir_folders(full, stray_folder, &g);
  if (e != ERR_OK && !g.found) add_problem(s, full, err_text(e));
  return e == ERR_OK && g.found ? ERR_ARG : e;
}

static err load_everything(script *s)
{
  listing l;
  size_t i;
  err e;
  char full[PATH_TEXT_MAX * 2 + 40];
  l.s = s;
  l.first = ERR_OK;
  for (i = 0; i < ARRAY_LEN(folders); i++) {
    l.dir = folders[i].dir;
    l.kind = folders[i].kind;
    config_path(s->cfg, s->cfg->content_dir, l.dir, full, sizeof full);
    e = dir_tree(full, ".lua", take_name, &l);
    if (e == ERR_NOT_FOUND) continue;
    if (e != ERR_OK) { add_problem(s, l.dir, e == ERR_LIMIT ? FOLDERS_PROBLEM : err_text(e)); return e; }
  }
  for (i = 0; i < 2; i++) {
    const char *name = i ? "prompt.lua" : "chargen.lua";
    config_path(s->cfg, s->cfg->content_dir, name, full, sizeof full);
    if (!file_exists(full)) continue;
    e = load_with_limits(s, name, i ? FILE_PROMPT : FILE_CHARGEN);
    if (e == ERR_NOMEM) return e;
    if (e != ERR_OK && l.first == ERR_OK) l.first = e;
  }
  /* More likely a mistyped directory than a game without anything in it, and a
   * new database would get an empty world for good. */
  if (l.first == ERR_OK && s->staged.count == 0) {
    config_path(s->cfg, s->cfg->content_dir, NULL, full, sizeof full);
    add_problem(s, full, "there is not one script here; is dir.content right?");
    return ERR_NOT_FOUND;
  }
  e = find_strays(s);
  return l.first == ERR_OK || e == ERR_NOMEM ? e : l.first;
}

/* Checks between files ----------------------------------------------------- */

static const object_def *def_named(const script *s, const str *name)
{
  size_t i;
  const object *o;
  for (i = 0; i < s->staged.count; i++) {
    const script_file *f = s->staged.v[i];
    if (f->kind == FILE_OBJECT && f->object_name && str_is(f->object_name, name->data, name->len)) return &f->def;
  }
  if (s->staging == 2) return NULL;                       /* everything is new */
  o = object_find(s->w, name->data, name->len);
  if (!o || !o->has_def) return NULL;
  return s->gone && o->def.script && strcmp(((const script_file *)o->def.script)->path, s->gone) == 0 ? NULL : &o->def;
}

/* How deep an object's supplies go; more than the limit means a circle too.
 * What is known already is not counted again, however many ways lead to it. */
static unsigned depth_of(const script *s, const object_def *d, unsigned deep, unsigned limit)
{
  script_file *f = d->script;
  uint32_t i;
  unsigned most = d->owns ? 1 : 0;
  if (f && f->checked == s->checks) return f->depth;
  if (deep > limit) return limit + 1;
  for (i = 0; i < d->supply_count; i++) {
    const object_def *in = def_named(s, d->supplies[i].object);
    unsigned h = in ? depth_of(s, in, deep + 1, limit) + 1 : 0;
    if (h > most) most = h;
    if (most > limit) return most;
  }
  if (f) { f->depth = most; f->checked = s->checks; }
  return most;
}

static int same_word(const str *a, const str *b) { return str_is(a, b->data, b->len); }

static int claims(const script_file *f, const str *word)
{
  unsigned i;
  if (same_word(f->cmd.name, word)) return 1;
  for (i = 0; i < f->cmd.alias_count; i++) if (same_word(f->cmd.aliases[i], word)) return 1;
  return 0;
}

/* Is this one of the files in use that will still be there afterwards? */
static int stays(const script *s, const script_file *f)
{
  return s->staging == 1 && !find_file(&s->staged, f->path) && !(s->gone && strcmp(f->path, s->gone) == 0);
}

static int check_words(script *s, const script_file *f, const file_set *others)
{
  size_t i;
  unsigned k;
  int bad = 0;
  char text[200];
  for (i = 0; i < others->count; i++) {
    const script_file *g = others->v[i];
    if (g->kind != FILE_COMMAND || strcmp(g->path, f->path) == 0) continue;
    if (others == &s->files && !stays(s, g)) continue;
    for (k = 0; k < g->cmd.alias_count; k++) {
      if (!same_word(f->cmd.name, g->cmd.aliases[k])) continue;
      (void)snprintf(text, sizeof text, "'%.40s' is already used by %s", f->cmd.name->data, g->path);
      add_problem(s, f->path, text);
      bad = 1;
    }
    for (k = 0; k < f->cmd.alias_count; k++) {
      if (!claims(g, f->cmd.aliases[k])) continue;
      (void)snprintf(text, sizeof text, "the alias '%.40s' is already used by %s", f->cmd.aliases[k]->data, g->path);
      add_problem(s, f->path, text);
      bad = 1;
    }
  }
  return bad;
}

/* An object's supplies: they exist, fit, and end somewhere. */
static int check_supplies(script *s, const script_file *f, const object_def *def)
{
  char text[200];
  uint64_t refs = 0, most = (uint64_t)s->cfg->v[CFG_OBJ_REFS_MAX];
  unsigned limit = (unsigned)s->cfg->v[CFG_OBJ_NEST_MAX];
  uint32_t k;
  int bad = 0;
  for (k = 0; k < def->supply_count; k++) {
    const object_def *d = def_named(s, def->supplies[k].object);
    if (!d) {
      (void)snprintf(text, sizeof text, "there is no object '%.60s'", def->supplies[k].object->data);
      add_problem(s, f->path, text);
      bad = 1;
    } else refs += def_alone(d) ? def->supplies[k].count : 1;
  }
  if (refs > most) { add_problem(s, f->path, "it carries more than a container can hold"); bad = 1; }
  if (depth_of(s, def, 0, limit) > limit) { add_problem(s, f->path, "it holds itself, or too many things inside things"); bad = 1; }
  return bad;
}

static int check_uses(script *s, const script_file *f)
{
  char text[200];
  unsigned i;
  for (i = 0; s->gone && i < f->use_count; i++) {
    if (!str_is(f->uses[i], s->gone, strlen(s->gone))) continue;
    (void)snprintf(text, sizeof text, "it needs %s", s->gone);
    add_problem(s, f->path, text);
    return 1;
  }
  return 0;
}

/* What a file is called in the game, NULL if nothing else may be called so. */
static const str *called(const script_file *f) { return f->kind == FILE_OBJECT ? f->object_name : f->kind == FILE_COMMAND ? f->cmd.name : NULL; }

static int by_called(const void *a, const void *b)
{
  const script_file *f = *(const script_file *const *)a, *g = *(const script_file *const *)b;
  int d = f->kind != g->kind ? f->kind - g->kind : strcmp(called(f)->data, called(g)->data);
  return d ? d : strcmp(f->path, g->path);
}

/* Folders are only for order, so a name may stand in one of them only. */
static err check_names(script *s, int *bad)
{
  const script_file **v = mem_alloc(MEM_GENERAL, (s->staged.count + s->files.count + 1) * sizeof *v);
  size_t i, n = 0;
  if (!v) return ERR_NOMEM;
  for (i = 0; i < s->staged.count; i++) if (called(s->staged.v[i])) v[n++] = s->staged.v[i];
  for (i = 0; i < s->files.count; i++) if (called(s->files.v[i]) && stays(s, s->files.v[i])) v[n++] = s->files.v[i];
  qsort(v, n, sizeof *v, by_called);
  for (i = 1; i < n; i++) {
    const script_file *f = v[i], *g = v[i - 1];
    char text[300];
    int old;
    if (f->kind != g->kind || !same_word(called(f), called(g))) continue;
    if (!find_file(&s->staged, f->path)) { f = g; g = v[i]; }
    old = !find_file(&s->staged, g->path);
    (void)snprintf(text, sizeof text, "%s is called '%.64s' too%s", g->path, called(f)->data, old ? "; if you have moved the file, load all" : "");
    add_problem(s, f->path, text);
    *bad = 1;
  }
  mem_free(v);
  return ERR_OK;
}

/* Tags that only the old files use make room for those of the new ones. */
static int place_tags(script *s)
{
  uint64_t taken = 0;
  size_t i;
  unsigned k, slot = 0;
  char todo[ARRAY_LEN(s->tags)];
  for (i = 0; i < s->files.count; i++) {
    const object *o = stays(s, s->files.v[i]) ? object_of_file(s, s->files.v[i]) : NULL;
    if (o && o->def.script == s->files.v[i]) taken |= def_tags(&o->def);
  }
  for (k = 0; k < ARRAY_LEN(s->tags); k++) s->tags_next[k] = taken >> k & 1u ? s->w->tags[k] : NULL;
  for (k = 0; k < s->tag_count; k++) {                    /* the same name keeps its place */
    uint64_t bit = tag_bit(s->w, s->tags[k]->data, s->tags[k]->len, 0, NULL);
    todo[k] = bit == 0;
    if (!bit) continue;
    for (slot = 0; bit >> slot != 1; slot++) { }
    s->tag_slot[k] = (unsigned char)slot;
    s->tags_next[slot] = s->tags[k];
  }
  for (slot = 0, k = 0; k < s->tag_count; k++) {
    if (!todo[k]) continue;
    while (slot < ARRAY_LEN(s->tags) && s->tags_next[slot]) slot++;
    if (slot == ARRAY_LEN(s->tags)) {
      for (i = 0; i + 1 < s->staged.count && !(def_tags(&s->staged.v[i]->def) >> k & 1u); i++) { }
      add_problem(s, s->staged.v[i]->path, "there can be at most 64 different tags");
      return 1;
    }
    s->tag_slot[k] = (unsigned char)slot;
    s->tags_next[slot] = s->tags[k];
  }
  return 0;
}

static uint64_t tags_placed(const script *s, uint64_t tags)
{
  uint64_t out = 0;
  unsigned k;
  for (k = 0; k < s->tag_count; k++) if (tags >> k & 1u) out |= (uint64_t)1 << s->tag_slot[k];
  return out;
}

/* New files must fit each other, and the ones that stay must fit the new. */
static err check_staged(script *s)
{
  size_t i;
  int bad = 0;
  err e = check_names(s, &bad);
  if (e != ERR_OK) return e;
  s->checks++;
  for (i = 0; i < s->staged.count; i++) {
    const script_file *f = s->staged.v[i];
    if (f->kind == FILE_COMMAND) { bad |= check_words(s, f, &s->staged); bad |= check_words(s, f, &s->files); }
    if (f->kind == FILE_OBJECT) bad |= check_supplies(s, f, &f->def);
  }
  for (i = 0; i < s->files.count; i++) {
    const script_file *f = s->files.v[i];
    const object *o = stays(s, f) ? object_of_file(s, f) : NULL;
    if (o && o->has_def && o->def.script == f) bad |= check_supplies(s, f, &o->def);
    if (stays(s, f)) bad |= check_uses(s, f);
  }
  bad |= place_tags(s);
  return bad ? ERR_SCRIPT : ERR_OK;
}

/* Switching ---------------------------------------------------------------- */

/* A library keeps the handle that other files already have. */
static int retarget(lua_State *L)
{
  script *s = lua_touserdata(L, 1);
  size_t i;
  for (i = 0; i < s->staged.count; i++) {
    script_file *f = s->staged.v[i];
    script_file *old = f->kind == FILE_LIB ? find_file(&s->files, f->path) : NULL;
    if (!old || old->handle == LUA_NOREF) continue;
    lua_rawgeti(L, LUA_REGISTRYINDEX, old->handle);
    (void)lua_getmetatable(L, -1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, f->handle);
    (void)lua_getmetatable(L, -1);
    lua_getfield(L, -1, "__index");
    lua_setfield(L, -4, "__index");
    lua_settop(L, 1);
  }
  return 0;
}

static err switch_over(script *s, const char *which)
{
  file_set next;
  size_t i;
  int top = lua_gettop(s->L);
  err e;
  memset(&next, 0, sizeof next);
  for (i = 0; i < s->staged.count; i++) {
    const script_file *f = s->staged.v[i];
    object *o;
    if (f->kind != FILE_OBJECT || object_of_file(s, f)) continue;
    e = object_add(s->w, s->w->next_object, f->object_name->data, f->object_name->len, &o);
    if (e != ERR_OK) return e;
    object_dirty(s->w, o);                                /* its number is for ever */
  }
  e = set_reserve(&next, s->staged.count + s->files.count + 1);
  if (e != ERR_OK) return e;
  if (which) {
    limits_begin(s);
    e = script_protected(s, s->L, retarget, s);
    lua_settop(s->L, top);
    limits_end(s);
    if (e != ERR_OK) { mem_free(next.v); return e; }
  }
  /* Nothing below can fail. */
  tags_replace(s->w, s->tags_next);
  for (i = 0; i < s->staged.count; i++) {
    object_def *d = &s->staged.v[i]->def;
    uint32_t k;
    d->tags = tags_placed(s, d->tags);
    for (k = 0; k < d->listener_count; k++) d->listeners[k].actor_tag = tags_placed(s, d->listeners[k].actor_tag);
  }
  for (i = 0; i < s->staged.count; i++) {
    script_file *f = s->staged.v[i], *old = find_file(&s->files, f->path);
    next.v[next.count++] = f;
    if (f->kind == FILE_CHARGEN) s->char_version = (uint32_t)f->version;
    if (f->kind == FILE_LIB && old && which) { int h = f->handle; f->handle = old->handle; old->handle = h; }
    if (f->kind == FILE_OBJECT) {
      object *o = object_of_file(s, f);
      script_file *was = o->has_def ? o->def.script : NULL;
      object_define(s->w, o, &f->def);
      if (was) { was->def = f->def; memset(&f->def, 0, sizeof f->def); }
      else object_def_free(&f->def);
    }
  }
  for (i = 0; i < s->files.count; i++) {
    script_file *old = s->files.v[i];
    if (which && !find_file(&s->staged, old->path) && strcmp(old->path, which) != 0) { next.v[next.count++] = old; continue; }
    if (old->object_name && !find_file(&s->staged, old->path)) {
      object *o = object_of_file(s, old);                 /* its file is gone */
      if (o && o->has_def && o->def.script == old) object_undefine(s->w, o, &old->def);
    }
    free_file(s, old);
  }
  mem_free(s->files.v);
  s->files = next;
  mem_free(s->staged.v);
  memset(&s->staged, 0, sizeof s->staged);
  return ERR_OK;
}

static int kind_of(const char *path)
{
  size_t i;
  if (strcmp(path, "chargen.lua") == 0) return FILE_CHARGEN;
  if (strcmp(path, "prompt.lua") == 0) return FILE_PROMPT;
  for (i = 0; i < ARRAY_LEN(folders); i++) {
    size_t n = strlen(folders[i].dir), len = strlen(path);
    if (len > n + 5 && strncmp(path, folders[i].dir, n) == 0 && path[n] == '/' && strcmp(path + len - 4, ".lua") == 0 &&
        content_path_valid(path + n + 1, len - n - 5)) return folders[i].kind;
  }
  return -1;
}

err script_load(script *s, const char *which, int commit, buffer *problems)
{
  err e;
  ASSERT(s->w->log.depth == 0 && !s->staging);
  s->problems = problems;
  s->staging = which ? 1 : 2;
  if (which) {
    char full[PATH_TEXT_MAX * 2 + 140];
    int kind = kind_of(which);
    config_path(s->cfg, s->cfg->content_dir, which, full, sizeof full);
    if (kind < 0) { add_problem(s, "?", "that is not the path of a script, such as objects/goblin.lua"); e = ERR_ARG; }
    else if (!file_exists(full) && find_file(&s->files, which)) { s->gone = which; e = ERR_OK; }
    else e = load_with_limits(s, which, kind);
  } else e = load_everything(s);
  if (e == ERR_OK) e = check_staged(s);
  if (e == ERR_OK && commit) {
    e = switch_over(s, which);
    if (e != ERR_OK) add_problem(s, "content", err_text(e));
  }
  free_files(s, &s->staged);
  while (s->tag_count) str_unref(s->tags[--s->tag_count]);
  s->staging = 0;
  s->gone = NULL;
  s->problems = NULL;
  if (e == ERR_OK && commit) (void)lua_gc(s->L, LUA_GCSTEP, 0);
  return e;
}
