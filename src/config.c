/* SPDX-License-Identifier: GPL-2.0-only */
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lauxlib.h"
#include "lmudstep.h"
#include "log.h"
#include "lua.h"
#include "platform_file.h"

enum { T_NUMBER, T_BOOL, T_TEXT };

typedef struct key_info {
  const char *name;
  int type;
  int64_t def, low, high;
  const char *text_def;
  int restart;
  const char *meaning;
} key_info;

static const key_info keys[CFG_COUNT] = {
#define KEY(id, name, def, low, high, restart, meaning) { name, T_NUMBER, def, low, high, NULL, restart, meaning },
#define BOOL(id, name, def, restart, meaning) { name, T_BOOL, def, 0, 1, NULL, restart, meaning },
#define TEXT(id, name, def, restart, meaning) { name, T_TEXT, 0, 0, 0, def, restart, meaning },
#include "config_keys.h"
#undef KEY
#undef BOOL
#undef TEXT
};

#define LUA_BYTES 8388608u
#define LUA_INSTR 1000000
#define FILE_BYTES 1048576u

static char *text_slot(config *c, config_id id)
{
  return id == CFG_CONTENT_DIR ? c->content_dir : c->var_dir;
}

void config_defaults(config *c)
{
  int i;
  memset(c, 0, sizeof *c);
  strcpy(c->base_dir, ".");
  for (i = 0; i < CFG_COUNT; i++) {
    if (keys[i].type == T_TEXT) strcpy(text_slot(c, (config_id)i), keys[i].text_def);
    else c->v[i] = keys[i].def;
  }
}

void config_path(const config *c, const char *dir, const char *rest, char *out, size_t cap)
{
  int absolute = dir[0] == '/';
  (void)snprintf(out, cap, "%s%s%s%s%s", absolute ? "" : c->base_dir, absolute ? "" : "/", dir, rest ? "/" : "", rest ? rest : "");
}

config_id config_find(const char *name, size_t n)
{
  int i;
  for (i = 0; i < CFG_COUNT; i++)
    if (strlen(keys[i].name) == n && memcmp(keys[i].name, name, n) == 0) return (config_id)i;
  return CFG_COUNT;
}

const char *config_name(config_id id) { return keys[id].name; }
const char *config_meaning(config_id id) { return keys[id].meaning; }
int config_needs_restart(config_id id) { return keys[id].restart; }

void config_show(const config *c, config_id id, buffer *out)
{
  if (keys[id].type == T_TEXT) buf_add_z(out, id == CFG_CONTENT_DIR ? c->content_dir : c->var_dir);
  else if (keys[id].type == T_BOOL) buf_add_z(out, c->v[id] ? "true" : "false");
  else buf_addf(out, "%ld", (long)c->v[id]);
}

void config_show_default(config_id id, buffer *out)
{
  if (keys[id].type == T_TEXT) buf_add_z(out, keys[id].text_def);
  else if (keys[id].type == T_BOOL) buf_add_z(out, keys[id].def ? "true" : "false");
  else buf_addf(out, "%ld", (long)keys[id].def);
}

void config_show_range(config_id id, buffer *out)
{
  if (keys[id].type == T_TEXT) buf_addf(out, "text of 1 to %d bytes", CONFIG_TEXT_MAX - 1);
  else if (keys[id].type == T_BOOL) buf_add_z(out, "true or false");
  else buf_addf(out, "%ld to %ld", (long)keys[id].low, (long)keys[id].high);
}

static void bad_value(config_id id, buffer *problems)
{
  buf_addf(problems, "%s must be ", keys[id].name);
  config_show_range(id, problems);
  buf_add_c(problems, '\n');
}

static err set_number(config *c, config_id id, int64_t v, buffer *problems)
{
  if (v < keys[id].low || v > keys[id].high) { bad_value(id, problems); return ERR_ARG; }
  c->v[id] = v;
  return ERR_OK;
}

static err set_text(config *c, config_id id, const char *s, size_t n, buffer *problems)
{
  size_t i;
  for (i = 0; i < n && (unsigned char)s[i] >= ' ' && s[i] != 127; i++) { }
  if (n == 0 || n >= CONFIG_TEXT_MAX || i < n) { bad_value(id, problems); return ERR_ARG; }
  memcpy(text_slot(c, id), s, n);
  text_slot(c, id)[n] = 0;
  return ERR_OK;
}

err config_set(config *c, config_id id, const char *text, size_t n, buffer *problems)
{
  char tmp[32], *end;
  if (keys[id].type == T_TEXT) return set_text(c, id, text, n, problems);
  if (keys[id].type == T_BOOL) {
    if (n == 4 && memcmp(text, "true", 4) == 0) { c->v[id] = 1; return ERR_OK; }
    if (n == 5 && memcmp(text, "false", 5) == 0) { c->v[id] = 0; return ERR_OK; }
    bad_value(id, problems);
    return ERR_ARG;
  }
  if (n > 0 && n < 19 && (text[0] == '-' || (text[0] >= '0' && text[0] <= '9'))) {
    long v;
    memcpy(tmp, text, n);
    tmp[n] = 0;
    v = strtol(tmp, &end, 10);
    if (*end == 0 && end != tmp) return set_number(c, id, v, problems);
  }
  bad_value(id, problems);
  return ERR_ARG;
}

/* The file ----------------------------------------------------------------- */

typedef struct reader {
  config *c;
  buffer *problems;
  unsigned bad;
} reader;

static void *lua_memory(void *ud, void *p, size_t old_n, size_t new_n)
{
  size_t *used = ud;
  void *q;
  if (!p) old_n = 0;
  if (new_n > old_n && *used + (new_n - old_n) > LUA_BYTES) return NULL;
  q = mem_raw_resize(MEM_GENERAL, p, old_n, new_n);
  if (new_n == 0 || q) *used = *used + new_n - old_n;
  return q;
}

static void too_long(lua_State *L, lua_Debug *ar)
{
  (void)ar;
  (void)luaL_error(L, "the file runs for too long");
}

static void read_table(reader *r, lua_State *L, const char *prefix, unsigned depth);

/* The value is on top of the stack. */
static void read_entry(reader *r, lua_State *L, const char *name, unsigned depth)
{
  config_id id = config_find(name, strlen(name));
  if (id == CFG_COUNT) {
    if (lua_istable(L, -1) && depth < 4) { read_table(r, L, name, depth + 1); return; }
    buf_add_z(r->problems, "unknown key ");
    log_escape(r->problems, name, strlen(name));
    buf_add_c(r->problems, '\n');
    r->bad++;
    return;
  }
  if (keys[id].type == T_NUMBER && lua_type(L, -1) == LUA_TNUMBER && lua_isinteger(L, -1)) {
    if (set_number(r->c, id, lua_tointeger(L, -1), r->problems) != ERR_OK) r->bad++;
  } else if (keys[id].type == T_BOOL && lua_isboolean(L, -1)) {
    r->c->v[id] = lua_toboolean(L, -1);
  } else if (keys[id].type == T_TEXT && lua_type(L, -1) == LUA_TSTRING) {
    size_t n;
    const char *s = lua_tolstring(L, -1, &n);
    if (set_text(r->c, id, s, n, r->problems) != ERR_OK) r->bad++;
  } else {
    bad_value(id, r->problems);
    r->bad++;
  }
}

static void read_table(reader *r, lua_State *L, const char *prefix, unsigned depth)
{
  if (!lua_checkstack(L, 4)) { r->bad++; return; }
  lua_pushnil(L);
  while (lua_next(L, -2)) {
    char name[128];
    size_t n = 0, plen = strlen(prefix);
    const char *k = lua_type(L, -2) == LUA_TSTRING ? lua_tolstring(L, -2, &n) : NULL;
    if (!k || n == 0 || plen + n + 2 > sizeof name || memchr(k, 0, n)) {
      buf_add_z(r->problems, "a key in ");
      buf_add_z(r->problems, *prefix ? prefix : "the file");
      buf_add_z(r->problems, " is not a name\n");
      r->bad++;
    } else {
      memcpy(name, prefix, plen);
      if (plen) name[plen++] = '.';
      memcpy(name + plen, k, n);
      name[plen + n] = 0;
      read_entry(r, L, name, depth);
    }
    lua_pop(L, 1);
  }
}

typedef struct load_args { const char *src; size_t n; reader *r; } load_args;

/* Protected: everything here may raise a Lua error, so it owns no memory. */
static int load_config(lua_State *L)
{
  load_args *a = lua_touserdata(L, 1);
  lua_settop(L, 0);
  if (luaL_loadbufferx(L, a->src, a->n, "=mud.conf.lua", "t") != LUA_OK) return lua_error(L);
  lua_newtable(L);
  (void)lua_setupvalue(L, -2, 1);
  lua_call(L, 0, 1);
  if (!lua_istable(L, -1)) return luaL_error(L, "the file must return a table");
  read_table(a->r, L, "", 0);
  return 0;
}

static void check_together(const config *c, reader *r)
{
  if (c->v[CFG_NET_PORT] != 0 && c->v[CFG_NET_PORT] == c->v[CFG_NET_PROXY_PORT]) {
    buf_add_z(r->problems, "net.port and net.proxy_port must differ\n");
    r->bad++;
  }
  if (c->v[CFG_SCRIPT_COMMAND_INSTR] < c->v[CFG_SCRIPT_HANDLER_INSTR]) {
    buf_add_z(r->problems, "script.command_instr must be at least script.handler_instr\n");
    r->bad++;
  }
}

err config_read_text(config *c, const char *src, size_t n, buffer *problems)
{
  config next = *c;
  size_t used = 0;
  lua_State *L;
  reader r;
  load_args a;
  err e = ERR_OK;
  int i;
  for (i = 0; i < CFG_COUNT; i++) {   /* a key left out has its default */
    if (keys[i].type == T_TEXT) strcpy(text_slot(&next, (config_id)i), keys[i].text_def);
    else next.v[i] = keys[i].def;
  }
  r.c = &next;
  r.problems = problems;
  r.bad = 0;
  a.src = src;
  a.n = n;
  if (n >= 3 && memcmp(src, "\xef\xbb\xbf", 3) == 0) { a.src += 3; a.n -= 3; }  /* the mark that some editors begin a file with */
  a.r = &r;
  L = lua_newstate(lua_memory, &used);
  if (!L) return ERR_NOMEM;
  lmud_getsteps(L) = NULL;
  lua_sethook(L, too_long, LUA_MASKCOUNT, LUA_INSTR);
  lua_pushcfunction(L, load_config);
  lua_pushlightuserdata(L, &a);
  i = lua_pcall(L, 1, 0, 0);
  if (i != LUA_OK) {
    size_t len = 0;
    const char *msg = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &len) : NULL;
    if (msg) buf_add(problems, msg, len); else buf_add_z(problems, "the file failed");
    buf_add_c(problems, '\n');
    e = i == LUA_ERRMEM ? ERR_NOMEM : ERR_ARG;
  } else {
    check_together(&next, &r);
    if (r.bad) e = ERR_ARG;
  }
  lua_close(L);
  if (e == ERR_OK && problems->failed != ERR_OK) e = problems->failed;
  if (e == ERR_OK) *c = next;
  return e;
}

err config_read_file(config *c, const char *path, buffer *problems)
{
  char *data;
  size_t n;
  const char *slash = strrchr(path, '/');
  err e;
  if (strlen(path) >= CONFIG_TEXT_MAX) { buf_add_z(problems, "the path is too long\n"); return ERR_ARG; }
  e = file_read_all(path, FILE_BYTES, &data, &n);
  if (e != ERR_OK) {
    buf_addf(problems, "cannot read %s: %s\n", path, err_text(e));
    return e;
  }
  e = config_read_text(c, data, n, problems);
  free(data);
  if (e != ERR_OK) return e;
  strcpy(c->path, path);
  if (slash) {
    size_t len = slash == path ? 1 : (size_t)(slash - path);
    memcpy(c->base_dir, path, len);
    c->base_dir[len] = 0;
  } else strcpy(c->base_dir, ".");
  return ERR_OK;
}
