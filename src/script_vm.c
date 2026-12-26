/* SPDX-License-Identifier: GPL-2.0-only */
/* The Lua state, its limits and its sandbox. DESIGN.md section 7.3. */
#include "script_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "platform_time.h"

#define HOOK_EVERY 1000
#define BLOCK_MAX 4194304u             /* the largest single block */
#define OUT_MAX 1048576u               /* the longest text that layout makes */
#define ERROR_TEXT_MAX 4096u

static void on_hook(lua_State *L, lua_Debug *ar);
static void look_at_clock(script *s);

script *script_of(lua_State *L)
{
  void *ud;
  (void)lua_getallocf(L, &ud);
  return ud;
}

static void *allocate(void *ud, void *p, size_t old_n, size_t new_n)
{
  script *s = ud;
  if (!p) old_n = 0;                   /* then it is only a type */
  if (new_n > BLOCK_MAX && new_n > old_n) return NULL;
  if (new_n > old_n) {
    s->steps.work += new_n - old_n;
    if (s->steps.work > LMUD_LOOK) look_at_clock(s);
  }
  return mem_raw_resize(MEM_LUA, p, old_n, new_n);
}

/* Limits ------------------------------------------------------------------- */

int must_stop(const script *s) { return s->tripped != 0 || s->w->doom != ERR_OK; }

void trip(script *s, int level, const char *why)
{
  if (level <= s->tripped) return;
  s->tripped = level;
  s->steps.over = 1;
  s->trip_text = why;
  if (level == 2 && s->w->log.depth > 0 && s->w->doom == ERR_OK) s->w->doom = ERR_TIMEOUT;
}

void hook_on(script *s, lua_State *L)
{
  s->hook_count = HOOK_EVERY;
  lua_sethook(L, on_hook, LUA_MASKCOUNT, HOOK_EVERY);
}

void untrip(script *s) { s->tripped = s->steps.over = 0; }

static void on_hook(lua_State *L, lua_Debug *ar)
{
  script *s = script_of(L);
  (void)ar;
  s->steps.work = 0;
  s->left_command -= s->hook_count;
  s->left_handler -= s->hook_count;
  if (s->left_command < 0) trip(s, 2, "it ran too many instructions");
  else if (time_mono_us() > s->deadline_us) trip(s, 2, "it took too long");
  else if (s->left_handler < 0) trip(s, 1, "the handler ran too many instructions");
  if (!s->tripped) {
    if (s->hook_count != HOOK_EVERY) hook_on(s, L);
    return;
  }
  /* From now on stop at every instruction: nothing can carry on. */
  if (s->hook_count != 1) { s->hook_count = 1; lua_sethook(L, on_hook, LUA_MASKCOUNT, 1); }
  (void)luaL_error(L, "stopped: %s", s->trip_text);
}

static void on_steps(lua_State *L)
{
  script *s = script_of(L);
  trip(s, 2, "it did too much work inside a library function");
  (void)luaL_error(L, "stopped: %s", s->trip_text);
}

/* Much was done inside C code since the last look at the clock. This may run
 * anywhere, so it raises nothing: the hook does, at the next instruction. */
static void look_at_clock(script *s)
{
  s->steps.work = 0;
  if (!s->running) return;
  if (!must_stop(s) && time_mono_us() > s->deadline_us) trip(s, 2, "it took too long");
  if (s->hook_count != 1) { s->hook_count = 1; lua_sethook(s->cur, on_hook, LUA_MASKCOUNT, 1); }
}

static void on_look(lua_State *L) { look_at_clock(script_of(L)); }

int script_work(script *s, size_t units)
{
  if (units > LMUD_LOOK) units = LMUD_LOOK + 1;
  s->steps.work += units;
  if (s->steps.work > LMUD_LOOK) look_at_clock(s);
  return must_stop(s);
}

/* The world says how much it did, and asks whether to stop. */
static int on_tired(void *ctx, size_t units)
{
  script *s = ctx;
  return s->running && script_work(s, units);
}

void limits_begin(script *s)
{
  s->running = 1;
  untrip(s);
  s->trip_text = "";
  s->left_command = s->left_handler = (long)s->cfg->v[CFG_SCRIPT_COMMAND_INSTR];
  s->steps.left = (long)s->cfg->v[CFG_SCRIPT_PATTERN_STEPS];
  s->deadline_us = time_mono_us() + (uint64_t)s->cfg->v[CFG_SCRIPT_COMMAND_MS] * 1000u;
  s->steps.work = 0;
  s->said = 0;
  s->cur = s->L;
  hook_on(s, s->L);
}

void limits_end(script *s)
{
  s->running = 0;
  untrip(s);
  s->cur = s->L;
  lua_sethook(s->L, NULL, 0, 0);
}

/* A command that does not come from a script still wakes handlers. */
static void on_guard(void *ctx, int on)
{
  script *s = ctx;
  if (on && !s->running) { limits_begin(s); s->guarding = 1; }
  if (!on && s->guarding) { s->guarding = 0; limits_end(s); }
}

/* Errors ------------------------------------------------------------------- */

/* On one line, so that nothing in it can look like another entry. */
static void log_error_text(const char *where, int line, const char *text, size_t n)
{
  buffer one;
  size_t i, from = 0;
  buf_init(&one, MEM_GENERAL, 0);
  for (i = 0; i < n; i++) {
    if (text[i] != '\n') continue;
    buf_add(&one, text + from, i - from);
    buf_add_z(&one, " | ");
    while (i + 1 < n && text[i + 1] == '\t') i++;
    from = i + 1;
  }
  if (from < n) buf_add(&one, text + from, n - from);
  if (buf_err(&one) == ERR_OK && one.len) log_script(LOG_ERROR, where, line, one.data, one.len);
  else log_script(LOG_ERROR, where, line, text, n);
  buf_free(&one);
}

void note_error(script *s, const char *path, const char *what, const char *text, size_t n)
{
  script_error *e = &s->errors[s->error_next];
  int line = 0;
  const char *colon = memchr(text, ':', n);
  s->error_next = (s->error_next + 1) % ERRORS_KEPT;
  s->error_count++;
  if (n > ERROR_TEXT_MAX) n = ERROR_TEXT_MAX;             /* a script chooses it */
  str_unref(e->text);
  e->text = str_in(MEM_GENERAL, text, n);
  e->at = time_wall_sec();
  (void)snprintf(e->path, sizeof e->path, "%.120s", path ? path : "");
  (void)snprintf(e->what, sizeof e->what, "%.99s", what);
  if (colon && (size_t)(colon - text) < 128) {
    char where[129];
    size_t len = (size_t)(colon - text);
    memcpy(where, text, len);
    where[len] = 0;
    line = atoi(colon + 1);
    if (line > 0) { log_error_text(where, line, text, n); return; }
  }
  log_error_text(path ? path : "?", 0, text, n);
}

#define TRACE_LEVELS 20

/* Lua's own traceback walks the whole stack for each line that it shows, which
 * takes long when a function called itself for ever. */
void traceback(lua_State *L, lua_State *co, const char *msg, int level)
{
  lua_Debug ar;
  int n;
  lua_pushstring(L, msg);
  lua_pushliteral(L, "\nstack traceback:");
  for (n = 0; lua_getstack(co, level + n, &ar); n++) {
    if (n == TRACE_LEVELS) { lua_pushliteral(L, "\n\t..."); lua_concat(L, 2); break; }
    (void)lua_getinfo(co, "Sln", &ar);
    if (ar.currentline > 0) lua_pushfstring(L, "\n\t%s:%d: in ", ar.short_src, ar.currentline);
    else lua_pushfstring(L, "\n\t%s: in ", ar.short_src);
    if (*ar.what == 'm') lua_pushliteral(L, "the file");
    else if (ar.name) lua_pushfstring(L, "%s '%s'", *ar.namewhat ? ar.namewhat : "function", ar.name);
    else if (*ar.what == 'C') lua_pushliteral(L, "?");
    else lua_pushfstring(L, "the function at line %d", ar.linedefined);
    lua_concat(L, 3);
  }
  lua_concat(L, 2);                                        /* once, because msg can be long */
}

/* Adds where it happened. It must not run any script code itself. */
int message_handler(lua_State *L)
{
  const char *msg = lua_type(L, 1) == LUA_TSTRING ? lua_tostring(L, 1) : NULL;
  if (!msg) msg = lua_pushfstring(L, "(the error is %s, not text)", shown(L, 1));
  if (script_of(L)->tripped == 0) traceback(L, L, msg, 1);
  else lua_pushstring(L, msg);
  return 1;
}

int raise_err(lua_State *L, err e, const char *what) { return luaL_error(L, "%s: %s", what, err_text(e)); }

#define SHOWN_MAX 60u

/* It must not run any script code, so nothing calls __tostring. */
const char *shown(lua_State *L, int idx)
{
  const proxy *p = to_proxy(L, idx);
  size_t n, cut = SHOWN_MAX - 3;
  const char *z;
  if (p) return lua_pushstring(L, a_kind(p));
  switch (lua_type(L, idx)) {
    case LUA_TNIL: case LUA_TNONE: return lua_pushliteral(L, "nil");
    case LUA_TBOOLEAN: return lua_pushstring(L, lua_toboolean(L, idx) ? "true" : "false");
    case LUA_TNUMBER: return luaL_tolstring(L, idx, NULL);
    case LUA_TSTRING: break;
    default: return lua_pushfstring(L, "a %s", luaL_typename(L, idx));
  }
  z = lua_tolstring(L, idx, &n);
  if (n <= SHOWN_MAX) { lua_pushvalue(L, idx); return z; }
  while (cut > SHOWN_MAX - 7 && ((unsigned char)z[cut] & 0xC0) == 0x80) cut--;      /* not inside a character */
  lua_pushlstring(L, z, cut);
  lua_pushliteral(L, "...");
  lua_concat(L, 2);
  return lua_tostring(L, -1);
}

void need_option(lua_State *L, int ok, const char *key, const char *what)
{
  int top = lua_gettop(L);
  const char *quote = lua_type(L, top) == LUA_TSTRING ? "'" : "";
  if (!ok) luaL_error(L, "%s must be %s, not %s%s%s", key, what, quote, shown(L, top), quote);
}

typedef struct call { lua_CFunction fn; void *arg; } call;

static int call_it(lua_State *L)
{
  call *c = lua_touserdata(L, 1);
  lua_settop(L, 0);
  lua_pushlightuserdata(L, c->arg);
  return c->fn(L);
}

err script_protected(script *s, lua_State *L, lua_CFunction fn, void *arg)
{
  call c;
  int top = lua_gettop(L), status;
  err e = ERR_OK;
  c.fn = fn;
  c.arg = arg;
  if (!lua_checkstack(L, 8)) return ERR_NOMEM;
  lua_pushcfunction(L, message_handler);
  lua_pushcfunction(L, call_it);
  lua_pushlightuserdata(L, &c);
  status = lua_pcall(L, 1, 0, top + 1);
  if (status != LUA_OK) {
    if (status == LUA_ERRMEM) trip(s, 2, "there is no memory left for scripts");
    e = status == LUA_ERRMEM ? ERR_NOMEM : ERR_SCRIPT;
    /* The message, if there is one, is left for the caller above top. */
    lua_replace(L, top + 1);
    lua_settop(L, top + 1);
    return e;
  }
  lua_settop(L, top);
  return ERR_OK;
}

/* Safe versions of basic functions ----------------------------------------- */

static int after_pcall(lua_State *L, int status, lua_KContext extra)
{
  script *s = script_of(L);
  if (status != LUA_OK && status != LUA_YIELD) {
    if (status == LUA_ERRMEM) trip(s, 2, "there is no memory left for scripts");
    if (must_stop(s)) {                                   /* no script may catch this */
      const char *msg = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
      s->steps.over = 1;                                  /* and Lua need not ask at the next one */
      /* It hit something else in the same moment: the log is to say why it really ended. */
      if (s->tripped && status != LUA_ERRMEM && !strstr(msg, "stopped: ")) lua_pushfstring(L, "stopped: %s", s->trip_text);
      return lua_error(L);
    }
    lua_pushboolean(L, 0);
    lua_pushvalue(L, -2);
    return 2;
  }
  return lua_gettop(L) - (int)extra;
}

static int safe_pcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 1);
  lua_pushboolean(L, 1);
  lua_insert(L, 1);
  status = lua_pcallk(L, lua_gettop(L) - 2, LUA_MULTRET, 0, 0, after_pcall);
  return after_pcall(L, status, 0);
}

/* A limit raises its error from inside the hook, and Lua would run the handler
 * right there, where no further hook can fire. So then it is not called. */
static int guarded_handler(lua_State *L)
{
  if (must_stop(script_of(L))) return 1;
  lua_settop(L, 1);
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, 1);
  lua_call(L, 1, 1);
  return 1;
}

static int safe_xpcall(lua_State *L)
{
  int status, n = lua_gettop(L);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  lua_pushvalue(L, 2);
  lua_pushcclosure(L, guarded_handler, 1);
  lua_replace(L, 2);
  lua_pushboolean(L, 1);
  lua_pushvalue(L, 1);
  lua_rotate(L, 3, 2);
  status = lua_pcallk(L, n - 2, LUA_MULTRET, 2, 2, after_pcall);
  return after_pcall(L, status, 2);
}

/* A frozen table is empty; its metatable leads to the real contents. */
static const char frozen_key = 'f';

static int is_frozen(lua_State *L, int idx)              /* pushes the contents if so */
{
  if (!lua_istable(L, idx) || !lua_getmetatable(L, idx)) return 0;
  if (lua_rawgetp(L, -1, &frozen_key) == LUA_TNIL) { lua_pop(L, 2); return 0; }
  lua_remove(L, -2);
  return 1;
}

static void unwrap(lua_State *L, int idx) { if (is_frozen(L, idx)) lua_replace(L, idx); }

void table_inside(lua_State *L, int idx) { if (!is_frozen(L, idx)) lua_pushvalue(L, idx); }

/* Is there a key besides 1 to n and the names? It is then at the top. */
int stray_key(lua_State *L, int idx, lua_Integer n, const char *const *names)
{
  int i, inside;
  table_inside(L, idx);
  inside = lua_gettop(L);
  lua_pushnil(L);
  while (lua_next(L, inside)) {
    lua_pop(L, 1);
    if (lua_isinteger(L, -1) && lua_tointeger(L, -1) >= 1 && lua_tointeger(L, -1) <= n) continue;
    for (i = 0; names && names[i] && (lua_type(L, -1) != LUA_TSTRING || strcmp(lua_tostring(L, -1), names[i]) != 0); i++) { }
    if (names && names[i]) continue;
    lua_remove(L, inside);
    return 1;
  }
  lua_pop(L, 1);
  return 0;
}

/* { item = true } where { "item" } is meant would otherwise count as empty. */
void only_list(lua_State *L, int idx, lua_Integer n, const char *what)
{
  if (!lua_istable(L, idx)) return;
  luaL_checkstack(L, 6, NULL);
  if (stray_key(L, lua_absindex(L, idx), n, NULL)) luaL_error(L, "%s is a list and has no place for '%s'", what, shown(L, lua_gettop(L)));
}

void only_options(lua_State *L, int idx, const char *const *names, const char *what)
{
  int i;
  if (!lua_istable(L, idx)) return;
  luaL_checkstack(L, 6, NULL);
  table_inside(L, idx);
  lua_pushnil(L);
  while (lua_next(L, -2)) {
    lua_pop(L, 1);
    for (i = 0; names[i] && (lua_type(L, -1) != LUA_TSTRING || strcmp(lua_tostring(L, -1), names[i]) != 0); i++) { }
    if (names[i]) continue;
    lua_pushliteral(L, "");
    for (i = 0; names[i]; i++) { lua_pushfstring(L, "%s%s%s", lua_tostring(L, -1), i ? ", " : "", names[i]); lua_remove(L, -2); }
    i = lua_type(L, -2) == LUA_TSTRING || lua_type(L, -2) == LUA_TNUMBER;
    luaL_error(L, i ? "%s has no '%s', only: %s" : "%s has no place for %s, only: %s", what, shown(L, lua_gettop(L) - 1), lua_tostring(L, -2));
  }
  lua_pop(L, 1);
}

static int safe_rawset(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_checkany(L, 2);
  luaL_checkany(L, 3);
  if (is_frozen(L, 1)) return luaL_error(L, "this table is read-only after loading");
  lua_settop(L, 3);
  lua_rawset(L, 1);
  return 1;
}

static int safe_rawget(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_checkany(L, 2);
  unwrap(L, 1);
  lua_settop(L, 2);
  lua_rawget(L, 1);
  return 1;
}

static int safe_rawlen(lua_State *L)
{
  luaL_argcheck(L, lua_istable(L, 1) || lua_type(L, 1) == LUA_TSTRING, 1, "table or string expected");
  unwrap(L, 1);
  lua_pushinteger(L, (lua_Integer)lua_rawlen(L, 1));
  return 1;
}

int safe_next(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 2);
  unwrap(L, 1);
  if (lua_next(L, 1)) return 2;
  lua_pushnil(L);
  return 1;
}

static int safe_setmetatable(lua_State *L)
{
  int t = lua_type(L, 2);
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_argexpected(L, t == LUA_TNIL || t == LUA_TTABLE, 2, "nil or table");
  if (luaL_getmetafield(L, 1, "__metatable") != LUA_TNIL) return luaL_error(L, "cannot change a protected metatable");
  if (t == LUA_TTABLE) {
    lua_getfield(L, 2, "__gc");
    if (!lua_isnil(L, -1)) return luaL_error(L, "__gc is not available to scripts");
  }
  lua_settop(L, 2);
  lua_setmetatable(L, 1);
  return 1;
}

/* Freezing ----------------------------------------------------------------- */

static int frozen_write(lua_State *L)
{
  if (lua_type(L, 2) == LUA_TSTRING)
    return luaL_error(L, "'%s' is read-only after loading; keep what must be remembered in a reference", shown(L, 2));
  return luaL_error(L, "this table is read-only after loading; keep what must be remembered in a reference");
}

static int frozen_len(lua_State *L)
{
  lua_pushinteger(L, luaL_len(L, lua_upvalueindex(1)));
  return 1;
}

static int frozen_pairs(lua_State *L)
{
  lua_pushcfunction(L, safe_next);
  lua_pushvalue(L, 1);
  lua_pushnil(L);
  return 3;
}

static int starts_with_two(lua_State *L, int idx)
{
  size_t n;
  const char *p;
  if (lua_type(L, idx) != LUA_TSTRING) return 0;
  p = lua_tolstring(L, idx, &n);
  return n > 2 && p[0] == '_' && p[1] == '_';
}

/* The table at idx (absolute) gives its contents to a new one, and becomes a
 * read-only window onto it. Leaves the contents on the stack. */
static void freeze_one(lua_State *L, int idx)
{
  int inside, meta, old = 0;
  lua_newtable(L);
  inside = lua_gettop(L);
  lua_pushnil(L);
  while (lua_next(L, idx)) {
    lua_pushvalue(L, -2);
    lua_pushvalue(L, -2);
    lua_rawset(L, inside);
    lua_pop(L, 1);
    /* Metamethods are looked up without asking, so those stay in place too. */
    if (!starts_with_two(L, -1)) {
      lua_pushvalue(L, -1);
      lua_pushnil(L);
      lua_rawset(L, idx);
    }
  }
  if (lua_getmetatable(L, idx)) {
    old = lua_gettop(L);
    lua_pushvalue(L, old);
    lua_setmetatable(L, inside);
  }
  lua_newtable(L);
  meta = lua_gettop(L);
  if (old) {
    lua_pushnil(L);
    while (lua_next(L, old)) {
      lua_pushvalue(L, -2);
      lua_insert(L, -2);
      lua_rawset(L, meta);
    }
  }
  lua_pushvalue(L, inside);
  lua_setfield(L, meta, "__index");
  lua_pushcfunction(L, frozen_write);
  lua_setfield(L, meta, "__newindex");
  lua_pushvalue(L, inside);
  lua_pushcclosure(L, frozen_len, 1);
  lua_setfield(L, meta, "__len");
  lua_pushcfunction(L, frozen_pairs);
  lua_setfield(L, meta, "__pairs");
  lua_pushboolean(L, 0);
  lua_setfield(L, meta, "__metatable");
  lua_pushvalue(L, inside);
  lua_rawsetp(L, meta, &frozen_key);
  lua_setmetatable(L, idx);
  lua_settop(L, inside);
}

/* Puts a value on the list of what to look at, once. */
static void remember(lua_State *L, int list, int seen, int idx)
{
  int t = lua_type(L, idx);
  if (t != LUA_TTABLE && t != LUA_TFUNCTION) return;
  if (t == LUA_TFUNCTION && lua_iscfunction(L, idx)) return;
  idx = lua_absindex(L, idx);
  lua_pushvalue(L, idx);
  if (lua_rawget(L, seen) != LUA_TNIL) { lua_pop(L, 1); return; }
  lua_pop(L, 1);
  lua_pushvalue(L, idx);
  lua_pushboolean(L, 1);
  lua_rawset(L, seen);
  lua_pushvalue(L, idx);
  lua_rawseti(L, list, (lua_Integer)lua_rawlen(L, list) + 1);
}

/* Everything reachable: values, keys, metatables and what functions hold. The
 * list replaces recursion, which a script could make as deep as it likes. */
void freeze(lua_State *L, int idx)
{
  int top = lua_gettop(L), list, seen;
  lua_Integer i;
  idx = lua_absindex(L, idx);
  luaL_checkstack(L, 20, NULL);
  lua_newtable(L);
  list = lua_gettop(L);
  lua_newtable(L);
  seen = lua_gettop(L);
  remember(L, list, seen, idx);
  for (i = 1; lua_rawgeti(L, list, i) != LUA_TNIL; i++) {
    int it = lua_gettop(L), n;
    if (lua_isfunction(L, it)) {
      for (n = 1; lua_getupvalue(L, it, n); n++) { remember(L, list, seen, -1); lua_pop(L, 1); }
    } else if (is_frozen(L, it)) {
      /* done before, or another file's globals */
    } else {
      if (lua_getmetatable(L, it)) { remember(L, list, seen, -1); lua_pop(L, 1); }
      freeze_one(L, it);
      lua_pushnil(L);
      while (lua_next(L, it + 1)) {
        remember(L, list, seen, -1);
        remember(L, list, seen, -2);
        lua_pop(L, 1);
      }
    }
    lua_settop(L, seen);
  }
  lua_settop(L, top);
}

/* The sandbox -------------------------------------------------------------- */

static void take(lua_State *L, int to, const char *const *names)
{
  for (; *names; names++) {
    lua_getfield(L, -1, *names);
    lua_setfield(L, to, *names);
  }
}

/* Leaves the table of shared globals on the stack, ready for the API. */
void open_sandbox(lua_State *L)
{
  static const char *const basic[] = {
    "assert", "error", "ipairs", "pairs", "select", "tonumber", "tostring", "type",
    "getmetatable", "rawequal", NULL
  };
  static const luaL_Reg safe[] = {
    { "pcall", safe_pcall }, { "xpcall", safe_xpcall }, { "rawset", safe_rawset }, { "rawget", safe_rawget },
    { "rawlen", safe_rawlen }, { "next", safe_next }, { "setmetatable", safe_setmetatable }, { NULL, NULL }
  };
  int g;
  lua_newtable(L);
  g = lua_gettop(L);
  luaL_requiref(L, "_G", luaopen_base, 0);
  take(L, g, basic);
  lua_pop(L, 1);
  luaL_setfuncs(L, safe, 0);
  luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 0);
  lua_setfield(L, g, "table");
  luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 0);
  lua_setfield(L, g, "utf8");
  luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 0);
  lua_pushnil(L);
  lua_setfield(L, -2, "random");
  lua_pushnil(L);
  lua_setfield(L, -2, "randomseed");
  lua_setfield(L, g, "math");
  luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 0);
  lua_pushnil(L);
  lua_setfield(L, -2, "dump");
  /* ("x"):upper() finds its functions in here, and nobody can reach it. */
  lua_newtable(L);
  lua_pushnil(L);
  while (lua_next(L, -3)) {
    lua_pushvalue(L, -2);
    lua_insert(L, -2);
    lua_rawset(L, -4);
  }
  lua_pushliteral(L, "");
  (void)lua_getmetatable(L, -1);
  lua_pushvalue(L, -3);
  lua_setfield(L, -2, "__index");
  lua_pushboolean(L, 0);
  lua_setfield(L, -2, "__metatable");
  lua_pop(L, 3);
  lua_setfield(L, g, "string");
  /* The libraries stay in the registry otherwise. */
  lua_pushnil(L);
  lua_setfield(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
}

static int open_all(lua_State *L)
{
  script *s = lua_touserdata(L, 1);
  int g;
  open_sandbox(L);
  g = lua_gettop(L);
  open_api(L);
  open_text(L);
  open_tasks(L);
  open_loader(L);
  lua_settop(L, g);
  lua_pushnil(L);
  while (lua_next(L, g)) {
    if (lua_istable(L, -1)) freeze(L, -1);
    lua_pop(L, 1);
  }
  lua_pushvalue(L, g);
  s->globals = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

static int on_panic(lua_State *L)
{
  /* Every call into Lua is protected, so this is a mistake in the core. */
  fprintf(stderr, "Lua error outside protection: %s\n", lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "?");
  return 0;                                             /* Lua aborts */
}

err script_open(script **out, world *w, const config *cfg, const script_hooks *hooks)
{
  script *s = mem_zalloc(MEM_GENERAL, sizeof *s);
  err e;
  *out = NULL;
  if (!s) return ERR_NOMEM;
  s->w = w;
  s->cfg = cfg;
  if (hooks) s->hooks = *hooks;
  s->globals = LUA_NOREF;
  s->char_version = 1;
  s->next_task = 1;
  s->steps.tripped = on_steps;
  s->steps.look = on_look;
  link_init(&s->tasks);
  link_init(&s->ready);
  buf_init(&s->out, MEM_GENERAL, OUT_MAX);
  buf_init(&s->tmp, MEM_GENERAL, OUT_MAX);
  mem_set_limit(MEM_LUA, (uint64_t)cfg->v[CFG_SCRIPT_MEMORY_MB] * 1048576u);
  s->L = lua_newstate(allocate, s);
  if (!s->L) { mem_free(s); return ERR_NOMEM; }
  s->cur = s->L;
  lmud_getsteps(s->L) = &s->steps;
  (void)lua_atpanic(s->L, on_panic);
  limits_begin(s);
  s->left_command = s->left_handler = s->steps.left = 100000000;
  s->deadline_us += 60000000u;
  e = script_protected(s, s->L, open_all, s);
  if (e != ERR_OK) log_error("cannot prepare Lua: %s", lua_type(s->L, -1) == LUA_TSTRING ? lua_tostring(s->L, -1) : "?");
  lua_settop(s->L, 0);
  limits_end(s);
  buf_clear(&s->tmp);
  if (e == ERR_OK && !buf_space(&s->tmp, 2 * NAME_SEEN_MAX + PLURAL_ROOM)) e = ERR_NOMEM;   /* so that a search never lacks it */
  if (e == ERR_OK) e = world_make_data(w);
  if (e != ERR_OK) { script_close(s); return e; }
  w->script = s;
  w->run_handler = run_handler;
  w->unheard = trace_unheard;
  w->tired = on_tired;
  w->guard = on_guard;
  *out = s;
  return ERR_OK;
}

void script_close(script *s)
{
  size_t i;
  if (!s) return;
  while (!link_empty(&s->tasks)) drop_task(s, LINK_OWNER(task, all, s->tasks.next));
  free_files(s, &s->files);
  lua_close(s->L);
  for (i = 0; i < ERRORS_KEPT; i++) str_unref(s->errors[i].text);
  question_free(s->ask);
  vtable_unref(s->held);
  seen_free(&s->seen);
  buf_free(&s->out);
  buf_free(&s->tmp);
  if (s->w->script == s) { s->w->script = NULL; s->w->run_handler = NULL; s->w->unheard = NULL; s->w->tired = NULL; s->w->guard = NULL; }
  mem_free(s);
}

script_file *find_file(const file_set *f, const char *path)
{
  size_t i;
  for (i = 0; i < f->count; i++) if (strcmp(f->v[i]->path, path) == 0) return f->v[i];
  return NULL;
}

/* For administration ------------------------------------------------------- */

size_t script_count(const script *s) { return s->files.count; }

void script_info_at(const script *s, size_t i, script_info *out)
{
  const script_file *f = s->files.v[i];
  out->path = f->path;
  out->loaded_at = f->loaded_at;
  out->runs = f->runs;
  out->errors = f->errors;
  out->used_us = f->used_us;
  out->disabled = f->disabled;
}

err script_disable(script *s, const char *path, int off)
{
  script_file *f = find_file(&s->files, path);
  if (!f) return ERR_NOT_FOUND;
  f->disabled = off;
  return ERR_OK;
}

void script_errors(const script *s, const char *path, buffer *out)
{
  size_t i, from, end;
  for (i = 0; i < ERRORS_KEPT; i++) {
    const script_error *e = &s->errors[(s->error_next + i) % ERRORS_KEPT];
    char when[TIME_TEXT_MAX];
    if (!e->text || (path && strcmp(path, e->path) != 0)) continue;
    time_format(e->at, when);
    buf_addf(out, "%s  %s  during ", when, e->path);
    log_escape(out, e->what, strlen(e->what));
    buf_add_c(out, '\n');
    for (from = 0; from < e->text->len; from = end + 1) {
      const char *stop = memchr(e->text->data + from, '\n', e->text->len - from);
      end = stop ? (size_t)(stop - e->text->data) : e->text->len;
      while (from < end && e->text->data[from] == '\t') { buf_add_z(out, "    "); from++; }
      log_escape(out, e->text->data + from, end - from);
      buf_add_c(out, '\n');
    }
  }
}

uint64_t script_error_count(const script *s) { return s->error_count; }

void script_trace(script *s, uint64_t id, uint64_t until_ms, void (*fn)(void *ctx, const char *p, size_t n), void *ctx)
{
  s->trace_id = id;
  s->trace_until = until_ms;
  s->trace_fn = fn;
  s->trace_ctx = ctx;
}
