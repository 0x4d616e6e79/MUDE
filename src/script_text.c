/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Text and layout for scripts: the library "text", and what the same functions
 * do as methods of a character. The elements of script_ui.c are used from here
 * too. DESIGN.md section 7.4.
 */
#include "script_int.h"

#include <string.h>

/* What the options hold ---------------------------------------------------- */

void push_buffer(lua_State *L, buffer *b)
{
  if (buf_err(b) != ERR_OK) { raise_err(L, buf_err(b), "the text is too long"); return; }
  lua_pushlstring(L, b->data ? b->data : "", b->len);
}

/* What layout may cost: some thirty nanoseconds for each byte. */

void check_text(lua_State *L, size_t n)
{
  if (n > TEXT_MAX) luaL_error(L, "the text is too long, at most %d bytes", (int)TEXT_MAX);
  (void)script_work(script_of(L), n * 32);
}

const char *need_text(lua_State *L, int idx, size_t *n)
{
  const char *p = luaL_checklstring(L, idx, n);
  check_text(L, *n);
  return p;
}

const char *may_text(lua_State *L, int idx, const char *def, size_t *n)
{
  const char *p = luaL_optlstring(L, idx, def, n);
  check_text(L, *n);
  return p;
}

/* A number from a script may be anything, and C does not say what becomes of
 * one that does not fit. */
lua_Integer fitted(lua_Number v, lua_Integer low, lua_Integer high)
{
  if (!(v > (lua_Number)low)) return low;
  return v < (lua_Number)high ? (lua_Integer)v : high;
}

buffer *scratch(lua_State *L) { buffer *b = &script_of(L)->tmp; buf_clear(b); return b; }

/* An option as text; it stays on the stack, which keeps it alive. */
cell opt_text(lua_State *L, int opts, const char *key)
{
  cell c;
  c.p = "";
  c.n = 0;
  luaL_checkstack(L, 4, NULL);
  if (!lua_istable(L, opts)) return c;
  if (lua_getfield(L, opts, key) == LUA_TNIL) return c;
  if (lua_type(L, -1) != LUA_TSTRING && lua_type(L, -1) != LUA_TNUMBER) need_option(L, 0, key, "text");
  c.p = lua_tolstring(L, -1, &c.n);
  check_text(L, c.n);
  return c;
}

cell opt_style(lua_State *L, int opts)
{
  cell c = opt_text(L, opts, "color");
  style_change st;
  if (c.n && !style_parse(c.p, c.n, &st)) luaL_error(L, "'%s' is not a color or style", shown(L, lua_gettop(L)));
  return c;
}

size_t opt_size(lua_State *L, int opts, const char *key, size_t def)
{
  lua_Integer v;
  if (!lua_istable(L, opts)) return def;
  if (lua_getfield(L, opts, key) == LUA_TNIL) { lua_pop(L, 1); return def; }
  if (!lua_isnumber(L, -1)) need_option(L, 0, key, "a number");
  v = fitted(lua_tonumber(L, -1), 1, (lua_Integer)TEXT_WIDTH_MAX);
  lua_pop(L, 1);
  return (size_t)v;
}

int opt_border(lua_State *L, int opts, const term_caps *caps, int def)
{
  int b = def;
  if (lua_istable(L, opts)) {
    if (lua_getfield(L, opts, "border") == LUA_TBOOLEAN) b = !lua_toboolean(L, -1) ? BORDER_NONE : def != BORDER_NONE ? def : BORDER_LINE;
    else {
      cell c = opt_text(L, opts, "border");
      if (c.n) b = border_parse(c.p, c.n);
      if (b < 0) luaL_error(L, "'%s' is not a border, only: none, line, double, round, heavy, ascii, true, false", shown(L, lua_gettop(L)));
    }
  }
  return caps->reader ? BORDER_NONE : b;
}

/* Any value as text, in place. */
static const char *as_text(lua_State *L, int idx, size_t *n)
{
  if (lua_type(L, idx) != LUA_TSTRING) { (void)luaL_tolstring(L, idx, NULL); lua_replace(L, idx); }
  return lua_tolstring(L, idx, n);
}

void check_opts(lua_State *L, int idx, const char *const *names, const char *what)
{
  if (lua_isnoneornil(L, idx)) return;
  luaL_checktype(L, idx, LUA_TTABLE);
  only_options(L, idx, names, what);
}

int as_align(lua_State *L, cell c)
{
  int a = align_parse(c.p, c.n);
  if (a < 0) luaL_error(L, "'%s' is not an alignment, only: left, right, center", c.n > 60 ? "this" : c.p);
  return a;
}

/* Frames, tables and lines ------------------------------------------------ */

static void build_box(lua_State *L, int arg, const viewer *v)
{
  const term_caps *caps = &v->caps;
  box_opts o;
  size_t n;
  const char *p = need_text(L, arg, &n);
  cell align;
  static const char *const names[] = { "title", "color", "width", "border", "align", NULL };
  check_opts(L, arg + 1, names, "box");
  memset(&o, 0, sizeof o);
  o.title = opt_text(L, arg + 1, "title");
  o.spec = opt_style(L, arg + 1);
  o.width = opt_size(L, arg + 1, "width", 0);
  o.max_width = caps->width ? caps->width : 80;
  o.border = opt_border(L, arg + 1, caps, BORDER_LINE);
  align = opt_text(L, arg + 1, "align");
  o.align = align.n ? as_align(L, align) : ALIGN_LEFT;
  text_box(scratch(L), p, n, &o);
  push_buffer(L, &script_of(L)->tmp);
}

/* Turns a list of anything into cells. The texts are kept in a table that
 * stays on the stack. */
cell *cells_of(lua_State *L, size_t count, int *anchor)
{
  cell *c;
  luaL_checkstack(L, 10, NULL);
  c = lua_newuserdatauv(L, (count ? count : 1) * sizeof *c, 0);
  memset(c, 0, (count ? count : 1) * sizeof *c);
  lua_newtable(L);
  *anchor = lua_gettop(L);
  return c;
}

void take_cell(lua_State *L, int anchor, cell *c, size_t *sum)     /* pops the value */
{
  int top = lua_gettop(L);
  (void)script_work(script_of(L), 300);
  if (lua_isnil(L, top)) { c->p = ""; c->n = 0; lua_pop(L, 1); return; }
  c->p = as_text(L, top, &c->n);
  *sum += c->n;
  if (c->n > TEXT_MAX) *sum = c->n;                        /* so that it cannot overflow */
  if (*sum > TEXT_MAX) check_text(L, *sum);
  (void)script_work(script_of(L), c->n * 32);
  lua_rawseti(L, anchor, (lua_Integer)lua_rawlen(L, anchor) + 1);
}

/* __len may say anything, and something else every time: ask once, and trust it
 * for nothing but how often to look. */
lua_Integer list_len(lua_State *L, int idx)
{
  lua_Integer n = luaL_len(L, idx);
  return n > 0 ? n : 0;
}

static void build_table(lua_State *L, int arg, const viewer *v)
{
  const term_caps *caps = &v->caps;
  table_opts o;
  int opts = arg + 1, anchor, headers = 0, aligns = 0;
  lua_Integer rows, r, cols = 0, c;
  size_t sum = 0;
  cell *cells, *heads = NULL;
  unsigned char number[TABLE_COLS_MAX];
  static const char *const names[] = { "title", "headers", "align", "color", "border", NULL };
  luaL_checktype(L, arg, LUA_TTABLE);
  check_opts(L, opts, names, "table");
  lua_settop(L, opts);
  memset(&o, 0, sizeof o);
  if (lua_istable(L, opts)) {
    if (lua_getfield(L, opts, "headers") != LUA_TNIL) { headers = lua_gettop(L); luaL_checktype(L, headers, LUA_TTABLE); cols = list_len(L, headers); }
    if (lua_getfield(L, opts, "align") != LUA_TNIL) {
      aligns = lua_gettop(L);
      if (!lua_istable(L, aligns)) luaL_error(L, "align must be a list, such as { \"left\", \"right\" }");
    }
  }
  rows = list_len(L, arg);
  if (rows > CELLS_MAX) luaL_error(L, "the table is too large");
  for (r = 1; r <= rows; r++) {
    lua_Integer n;
    if (lua_geti(L, arg, r) != LUA_TTABLE) luaL_error(L, "row %d of the table is not a list", (int)r);
    n = list_len(L, -1);
    if (n > cols) cols = n;
    lua_pop(L, 1);
  }
  if (cols > (lua_Integer)TABLE_COLS_MAX) luaL_error(L, "a table can have at most %d columns", (int)TABLE_COLS_MAX);
  if (cols == 0) { lua_pushliteral(L, ""); return; }
  if (rows * cols > CELLS_MAX) luaL_error(L, "the table is too large");
  cells = cells_of(L, (size_t)((rows + 1) * cols), &anchor);
  memset(number, rows > 0, sizeof number);
  for (r = 1; r <= rows; r++) {
    (void)lua_geti(L, arg, r);
    for (c = 1; c <= cols; c++) {
      if (lua_geti(L, -1, c) != LUA_TNUMBER && !lua_isnil(L, -1)) number[c - 1] = 0;
      take_cell(L, anchor, &cells[r * cols + c - 1], &sum);
    }
    lua_pop(L, 1);
  }
  if (headers) {
    heads = cells;
    for (c = 1; c <= cols; c++) { (void)lua_geti(L, headers, c); take_cell(L, anchor, &heads[c - 1], &sum); }
  }
  for (c = 1; c <= cols; c++) {
    int a = number[c - 1] ? ALIGN_RIGHT : ALIGN_LEFT;
    if (aligns) {
      if (lua_geti(L, aligns, c) != LUA_TNIL) {
        cell z;
        if (lua_type(L, -1) != LUA_TSTRING) luaL_error(L, "align must hold texts");
        z.p = lua_tolstring(L, -1, &z.n);
        a = as_align(L, z);
      }
      lua_pop(L, 1);
    }
    o.align[c - 1] = (unsigned char)a;
  }
  o.headers = heads;
  o.cols = (size_t)cols;
  o.max_width = caps->width ? caps->width : 80;
  o.border = opt_border(L, opts, caps, BORDER_LINE);
  o.spec = opt_style(L, opts);
  o.title = opt_text(L, opts, "title");
  text_table(scratch(L), cells + cols, (size_t)rows, &o);
  push_buffer(L, &script_of(L)->tmp);
}

static cell *list_cells(lua_State *L, int arg, size_t *count)
{
  cell *c;
  int anchor;
  lua_Integer i, n;
  size_t sum = 0;
  luaL_checktype(L, arg, LUA_TTABLE);
  n = list_len(L, arg);
  if (n > CELLS_MAX) luaL_error(L, "the list is too long");
  c = cells_of(L, (size_t)n, &anchor);
  for (i = 1; i <= n; i++) { (void)lua_geti(L, arg, i); take_cell(L, anchor, &c[i - 1], &sum); }
  *count = (size_t)n;
  return c;
}

static void build_columns(lua_State *L, int arg, const viewer *v)
{
  const term_caps *caps = &v->caps;
  size_t n, width;
  const cell *c;
  static const char *const names[] = { "width", NULL };
  check_opts(L, arg + 1, names, "columns");
  lua_settop(L, arg + 1);
  width = opt_size(L, arg + 1, "width", caps->width ? caps->width : 80);
  c = list_cells(L, arg, &n);
  text_columns(scratch(L), c, n, width);
  push_buffer(L, &script_of(L)->tmp);
}

static void build_rule(lua_State *L, int arg, const viewer *v)
{
  const term_caps *caps = &v->caps;
  cell title, spec;
  size_t width;
  static const char *const names[] = { "color", "width", NULL };
  title.p = may_text(L, arg, "", &title.n);
  check_opts(L, arg + 1, names, "rule");
  spec = opt_style(L, arg + 1);
  width = opt_size(L, arg + 1, "width", caps->width ? caps->width : 80);
  if (caps->reader) { lua_pushvalue(L, arg); if (lua_isnil(L, -1)) lua_pushliteral(L, ""); return; }
  text_rule(scratch(L), width, title, spec);
  push_buffer(L, &script_of(L)->tmp);
}

/* Everything that is drawn, as methods and in the library ------------------ */

static const struct { const char *name; builder build; } builders[] = {
  { "box", build_box }, { "table", build_table }, { "columns", build_columns }, { "rule", build_rule },
  { "bar", build_bar }, { "bars", build_bars }, { "spark", build_spark }, { "graph", build_graph },
  { "grid", build_grid }, { "panels", build_panels }, { "compass", build_compass }, { "tree", build_tree },
  { "checklist", build_checklist }, { "draw_map", build_draw_map }, { "minimap", build_minimap }
};
#define ARGS_MAX 3                     /* of any of them */

/* pc:box(...): writes it, and returns the character. */
static int term_built(lua_State *L)
{
  viewer v;
  size_t n;
  const char *p;
  err e;
  view_for(L, 1, &v);
  if (!v.whom) { lua_settop(L, 1); return 1; }
  if (lua_gettop(L) < 1 + ARGS_MAX) lua_settop(L, 1 + ARGS_MAX);
  builders[lua_tointeger(L, lua_upvalueindex(1))].build(L, 2, &v);
  p = lua_tolstring(L, -1, &n);
  e = tell_later(script_of(L), v.whom, SAY_LINE, p, n);
  if (e != ERR_OK) return raise_err(L, e, "cannot write this");
  lua_settop(L, 1);
  return 1;
}

/* text.box(...): returns it, for a screen that is not known. */
static int text_built(lua_State *L)
{
  viewer v;
  memset(&v, 0, sizeof v);
  caps_default(&v.caps);
  if (lua_gettop(L) < ARGS_MAX) lua_settop(L, ARGS_MAX);
  builders[lua_tointeger(L, lua_upvalueindex(1))].build(L, 1, &v);
  return 1;
}

/* pc.text.box(...): returns it, made for the screen of this character, which
 * is upvalue 2. */
static int text_built_for(lua_State *L)
{
  viewer v;
  view_for(L, lua_upvalueindex(2), &v);
  if (lua_gettop(L) < ARGS_MAX) lua_settop(L, ARGS_MAX);
  builders[lua_tointeger(L, lua_upvalueindex(1))].build(L, 1, &v);
  return 1;
}

/* text.* that only take and return text ------------------------------------ */

static size_t arg_width(lua_State *L, int idx, size_t def)
{
  lua_Integer v = luaL_optinteger(L, idx, (lua_Integer)def);
  return v < 0 ? 0 : v > (lua_Integer)TEXT_WIDTH_MAX ? TEXT_WIDTH_MAX : (size_t)v;
}

static int wrapped(lua_State *L, size_t width)
{
  size_t n;
  const char *p = need_text(L, 1, &n);
  text_wrap(scratch(L), p, n, arg_width(L, 2, width), arg_width(L, 3, 0));
  push_buffer(L, &script_of(L)->tmp);
  return 1;
}

static int tx_wrap(lua_State *L) { return wrapped(L, 80); }

static int tx_wrap_for(lua_State *L)
{
  viewer v;
  view_for(L, lua_upvalueindex(2), &v);
  return wrapped(L, v.caps.width);
}

static int tx_pad(lua_State *L)
{
  size_t n, an, width = arg_width(L, 2, 0);
  const char *p = need_text(L, 1, &n), *a = luaL_optlstring(L, 3, "left", &an);
  int align = align_parse(a, an);
  if (align < 0) return luaL_error(L, "'%s' is not an alignment, only: left, right, center", shown(L, 3));
  text_pad(scratch(L), p, n, width, align);
  push_buffer(L, &script_of(L)->tmp);
  return 1;
}

static int tx_cut(lua_State *L)
{
  size_t n;
  const char *p = need_text(L, 1, &n);
  text_cut(scratch(L), p, n, (size_t)(luaL_checkinteger(L, 2), arg_width(L, 2, 0)));
  push_buffer(L, &script_of(L)->tmp);
  return 1;
}

static int tx_width(lua_State *L)
{
  size_t n;
  const char *p = need_text(L, 1, &n);
  lua_pushinteger(L, (lua_Integer)text_width(p, n));
  return 1;
}

static int tx_simple(lua_State *L, void (*fn)(buffer *, const char *, size_t))
{
  size_t n;
  const char *p = need_text(L, 1, &n);
  fn(scratch(L), p, n);
  push_buffer(L, &script_of(L)->tmp);
  return 1;
}

static int tx_strip(lua_State *L) { return tx_simple(L, text_strip); }
static int tx_escape(lua_State *L) { return tx_simple(L, text_escape); }
static int tx_article(lua_State *L) { return tx_simple(L, text_article); }
static int tx_capital(lua_State *L) { return tx_simple(L, text_capital); }

static int tx_style(lua_State *L)
{
  size_t n;
  const char *p = need_text(L, 1, &n);
  cell spec;
  style_change st;
  spec.p = need_text(L, 2, &spec.n);
  if (!style_parse(spec.p, spec.n, &st)) return luaL_error(L, "'%s' is not a color or style", shown(L, 2));
  text_styled(scratch(L), p, n, spec);
  push_buffer(L, &script_of(L)->tmp);
  return 1;
}

static int32_t arg_color(lua_State *L, int idx)
{
  size_t n;
  const char *p = luaL_checklstring(L, idx, &n);
  int32_t c = 0;
  if (!color_parse(p, n, &c)) luaL_error(L, "'%s' is not a color", shown(L, idx));
  return c;
}

static int tx_gradient(lua_State *L)
{
  size_t n;
  const char *p = need_text(L, 1, &n);
  int32_t from = arg_color(L, 2), to = arg_color(L, 3);
  text_gradient(scratch(L), p, n, from, to);
  push_buffer(L, &script_of(L)->tmp);
  return 1;
}

static int tx_list(lua_State *L)
{
  size_t n;
  const cell *c;
  lua_settop(L, 1);
  c = list_cells(L, 1, &n);
  text_list(scratch(L), c, n);
  push_buffer(L, &script_of(L)->tmp);
  return 1;
}

/* plural(3, "goblin") is "3 goblins", plural("goblin") is "goblins". */
static int tx_plural(lua_State *L)
{
  size_t n;
  int counted = lua_type(L, 1) == LUA_TNUMBER;
  const char *p = need_text(L, counted ? 2 : 1, &n);
  if (!counted || lua_tonumber(L, 1) != 1) { text_plural(scratch(L), p, n); push_buffer(L, &script_of(L)->tmp); }
  else lua_pushvalue(L, 2);
  if (!counted) return 1;
  (void)luaL_tolstring(L, 1, NULL);
  lua_pushliteral(L, " ");
  lua_rotate(L, -3, 2);
  lua_concat(L, 3);
  return 1;
}

static const luaL_Reg plain[] = {
  { "wrap", tx_wrap }, { "pad", tx_pad }, { "cut", tx_cut }, { "width", tx_width }, { "strip", tx_strip },
  { "escape", tx_escape }, { "style", tx_style }, { "gradient", tx_gradient }, { "list", tx_list },
  { "plural", tx_plural }, { "article", tx_article }, { "capital", tx_capital }, { NULL, NULL }
};

void open_text(lua_State *L)
{
  size_t i;
  lua_newtable(L);
  luaL_setfuncs(L, plain, 0);
  for (i = 0; i < ARRAY_LEN(builders); i++) {
    lua_pushinteger(L, (lua_Integer)i);
    lua_pushcclosure(L, text_built, 1);
    lua_setfield(L, -2, builders[i].name);
  }
  lua_setfield(L, -2, "text");
}

void add_elements(lua_State *L, int methods)
{
  size_t i;
  lua_pushvalue(L, methods);
  for (i = 0; i < ARRAY_LEN(builders); i++) {
    lua_pushinteger(L, (lua_Integer)i);
    lua_pushcclosure(L, term_built, 1);
    lua_setfield(L, -2, builders[i].name);
  }
  lua_pushcfunction(L, term_progress);
  lua_setfield(L, -2, "progress");
  lua_pop(L, 1);
}

/* pc.text --------------------------------------------------------------- */

#define WRAP_FOR (-1)

/* A number stands for a function that needs to know who it is for. */
void add_text(lua_State *L, int members)
{
  size_t i;
  lua_pushvalue(L, members);
  luaL_setfuncs(L, plain, 0);
  lua_pushinteger(L, WRAP_FOR);
  lua_setfield(L, -2, "wrap");
  for (i = 0; i < ARRAY_LEN(builders); i++) {
    lua_pushinteger(L, (lua_Integer)i);
    lua_setfield(L, -2, builders[i].name);
  }
  lua_pop(L, 1);
}

int text_index(lua_State *L)
{
  const proxy *p = to_proxy(L, 1);
  int t;
  lua_settop(L, 2);
  if (!p || p->kind != P_TEXT) return luaL_error(L, "bad proxy");
  lua_pushvalue(L, 2);
  t = lua_rawget(L, lua_upvalueindex(1));
  if (t == LUA_TFUNCTION) return 1;
  if (t != LUA_TNUMBER) return luaL_error(L, "text has no '%s'", shown(L, 2));
  t = lua_tointeger(L, 3) == WRAP_FOR;
  if (p->id & TERM_SESSION) push_proxy(L, P_SESSION, p->id & ~TERM_SESSION); else push_proxy(L, P_CHARACTER, p->id);
  lua_pushcclosure(L, t ? tx_wrap_for : text_built_for, 2);
  return 1;
}

int term_text(lua_State *L)
{
  const proxy *p = to_proxy(L, 1);
  (void)check_term(L, 1);
  push_proxy(L, P_TEXT, p->kind == P_SESSION ? p->id | TERM_SESSION : p->id);
  return 1;
}
