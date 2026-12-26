/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The terminal, as scripts see it: writing, layout and questions. Nothing here
 * tells a script what the client can do unless it asks. DESIGN.md section 7.4.
 */
#include "script_int.h"

#include <stdio.h>
#include <string.h>

#include "platform_time.h"
#include "textfmt.h"

#define SAID_MAX 1048576u              /* bytes of output in one command */

/* Who is there ------------------------------------------------------------- */

uint64_t term_of(const container *c) { return c->player ? c->by_id.id : 0; }

session *term_session(script *s, uint64_t whom)
{
  const container *c;
  if (whom & TERM_SESSION) return s->hooks.session ? s->hooks.session(s->hooks.ctx, whom & ~TERM_SESSION) : NULL;
  c = whom ? world_container(s->w, whom) : NULL;
  return c && c->player ? c->player->user : NULL;
}

static uint64_t check_term(lua_State *L)
{
  const proxy *p = to_proxy(L, 1);
  if (p && p->kind == P_SESSION) { (void)need_world(L); return p->id | TERM_SESSION; }
  return term_of(check_character(L, 1));
}

static void caps_of(lua_State *L, uint64_t whom, term_caps *caps)
{
  const session *se = term_session(script_of(L), whom);
  if (se) *caps = se->caps; else caps_default(caps);
}

/* Output waits until the command is final ---------------------------------- */

typedef struct saying { script *s; uint64_t whom; int kind; str *text; } saying;

static void say_now(void *ctx, void *payload)
{
  saying *y = payload;
  session *se = term_session(y->s, y->whom);
  const char *p = y->text ? y->text->data : "";
  size_t n = y->text ? y->text->len : 0;
  (void)ctx;
  if (se) switch (y->kind) {
    case SAY_LINE: session_tell(se, p, n); break;
    case SAY_TEXT: session_write(se, p, n); break;
    case SAY_PAGE: console_page(se, p, n); break;
    case SAY_CLEAR: session_clear(se); break;
    default: session_bell(se); break;
  }
  str_unref(y->text);
}

static void unsay(void *ctx, void *payload) { (void)ctx; str_unref(((saying *)payload)->text); }

err tell_later(script *s, uint64_t whom, int kind, const char *p, size_t n)
{
  static const undo_ops ops = { unsay, say_now };
  saying *y;
  str *text = NULL;
  if (!whom) return ERR_OK;
  s->said += n + 64;
  if (s->said > SAID_MAX) return ERR_LIMIT;
  if (n) { text = str_in(MEM_GENERAL, p, n); if (!text) return ERR_NOMEM; }
  y = world_undo(s->w, &ops, sizeof *y);
  if (!y) { str_unref(text); return ERR_NOMEM; }
  y->s = s;
  y->whom = whom;
  y->kind = kind;
  y->text = text;
  return ERR_OK;
}

static int say(lua_State *L, int kind, int arg)
{
  uint64_t whom = check_term(L);
  size_t n = 0;
  const char *p = arg ? luaL_checklstring(L, arg, &n) : "";
  err e = tell_later(script_of(L), whom, kind, p, n);
  if (e != ERR_OK) return raise_err(L, e, "cannot write this");
  lua_settop(L, 1);
  return 1;                                                /* so that calls can be chained */
}

static int term_tell(lua_State *L) { return say(L, SAY_LINE, 2); }
static int term_write(lua_State *L) { return say(L, SAY_TEXT, 2); }
static int term_page(lua_State *L) { return say(L, SAY_PAGE, 2); }
static int term_clear(lua_State *L) { return say(L, SAY_CLEAR, 0); }
static int term_bell(lua_State *L) { return say(L, SAY_BELL, 0); }

/* Layout ------------------------------------------------------------------- */

void push_buffer(lua_State *L, buffer *b)
{
  if (buf_err(b) != ERR_OK) { raise_err(L, buf_err(b), "the text is too long"); return; }
  lua_pushlstring(L, b->data ? b->data : "", b->len);
}

/* What layout may cost: some thirty nanoseconds for each byte. */
#define TEXT_MAX 65536u               /* the longest text it takes, all cells together */

static void check_text(lua_State *L, size_t n)
{
  if (n > TEXT_MAX) luaL_error(L, "the text is too long, at most %d bytes", (int)TEXT_MAX);
  (void)script_work(script_of(L), n * 32);
}

static const char *need_text(lua_State *L, int idx, size_t *n)
{
  const char *p = luaL_checklstring(L, idx, n);
  check_text(L, *n);
  return p;
}

static const char *may_text(lua_State *L, int idx, const char *def, size_t *n)
{
  const char *p = luaL_optlstring(L, idx, def, n);
  check_text(L, *n);
  return p;
}

/* A number from a script may be anything, and C does not say what becomes of
 * one that does not fit. */
static lua_Integer fitted(lua_Number v, lua_Integer low, lua_Integer high)
{
  if (!(v > (lua_Number)low)) return low;
  return v < (lua_Number)high ? (lua_Integer)v : high;
}

static buffer *scratch(lua_State *L) { buffer *b = &script_of(L)->tmp; buf_clear(b); return b; }

/* An option as text; it stays on the stack, which keeps it alive. */
static cell opt_text(lua_State *L, int opts, const char *key)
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

static cell opt_style(lua_State *L, int opts)
{
  cell c = opt_text(L, opts, "color");
  style_change st;
  if (c.n && !style_parse(c.p, c.n, &st)) luaL_error(L, "'%s' is not a color or style", shown(L, lua_gettop(L)));
  return c;
}

static size_t opt_size(lua_State *L, int opts, const char *key, size_t def)
{
  lua_Integer v;
  if (!lua_istable(L, opts)) return def;
  if (lua_getfield(L, opts, key) == LUA_TNIL) { lua_pop(L, 1); return def; }
  if (!lua_isnumber(L, -1)) need_option(L, 0, key, "a number");
  v = fitted(lua_tonumber(L, -1), 1, (lua_Integer)TEXT_WIDTH_MAX);
  lua_pop(L, 1);
  return (size_t)v;
}

static int opt_border(lua_State *L, int opts, const term_caps *caps, int def)
{
  int b = def;
  if (lua_istable(L, opts)) {
    if (lua_getfield(L, opts, "border") == LUA_TBOOLEAN) b = lua_toboolean(L, -1) ? def : BORDER_NONE;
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

static void check_opts(lua_State *L, int idx, const char *const *names, const char *what)
{
  if (lua_isnoneornil(L, idx)) return;
  luaL_checktype(L, idx, LUA_TTABLE);
  only_options(L, idx, names, what);
}

static int opt_align(lua_State *L, cell c)
{
  int a = align_parse(c.p, c.n);
  if (a < 0) luaL_error(L, "'%s' is not an alignment, only: left, right, center", c.n > 60 ? "this" : c.p);
  return a;
}

typedef void (*builder)(lua_State *L, int arg, const term_caps *caps);

static void build_box(lua_State *L, int arg, const term_caps *caps)
{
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
  o.align = align.n ? opt_align(L, align) : ALIGN_LEFT;
  text_box(scratch(L), p, n, &o);
  push_buffer(L, &script_of(L)->tmp);
}

/* Turns a list of anything into cells. The texts are kept in a table that
 * stays on the stack. */
static cell *cells_of(lua_State *L, size_t count, int *anchor)
{
  cell *c;
  luaL_checkstack(L, 10, NULL);
  c = lua_newuserdatauv(L, (count ? count : 1) * sizeof *c, 0);
  memset(c, 0, (count ? count : 1) * sizeof *c);
  lua_newtable(L);
  *anchor = lua_gettop(L);
  return c;
}

static void take_cell(lua_State *L, int anchor, cell *c, size_t *sum)     /* pops the value */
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

#define CELLS_MAX 100000

/* __len may say anything, and something else every time: ask once, and trust it
 * for nothing but how often to look. */
static lua_Integer list_len(lua_State *L, int idx)
{
  lua_Integer n = luaL_len(L, idx);
  return n > 0 ? n : 0;
}

static void build_table(lua_State *L, int arg, const term_caps *caps)
{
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
        a = opt_align(L, z);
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

static void build_columns(lua_State *L, int arg, const term_caps *caps)
{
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

static void build_bar(lua_State *L, int arg, const term_caps *caps)
{
  double v = luaL_checknumber(L, arg), max = luaL_checknumber(L, arg + 1);
  size_t width;
  cell label, spec;
  static const char *const names[] = { "width", "color", "label", NULL };
  (void)caps;
  check_opts(L, arg + 2, names, "bar");
  width = opt_size(L, arg + 2, "width", 20);
  label = opt_text(L, arg + 2, "label");
  spec = opt_style(L, arg + 2);
  if (v != v || max != max) luaL_error(L, "a bar needs numbers, not 0/0");
  text_bar(scratch(L), v, max, width, label, spec);
  push_buffer(L, &script_of(L)->tmp);
}

static void build_rule(lua_State *L, int arg, const term_caps *caps)
{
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

static const struct { const char *name; builder build; } builders[] = {
  { "box", build_box }, { "table", build_table }, { "columns", build_columns },
  { "bar", build_bar }, { "rule", build_rule }
};

static int term_built(lua_State *L)
{
  uint64_t whom = check_term(L);
  term_caps caps;
  size_t n;
  const char *p;
  err e;
  if (!whom) { lua_settop(L, 1); return 1; }
  if (lua_gettop(L) < 4) lua_settop(L, 4);
  caps_of(L, whom, &caps);
  builders[lua_tointeger(L, lua_upvalueindex(1))].build(L, 2, &caps);
  p = lua_tolstring(L, -1, &n);
  e = tell_later(script_of(L), whom, SAY_LINE, p, n);
  if (e != ERR_OK) return raise_err(L, e, "cannot write this");
  lua_settop(L, 1);
  return 1;
}

static int text_built(lua_State *L)
{
  term_caps caps;
  caps_default(&caps);
  caps.width = 80;
  if (lua_gettop(L) < 3) lua_settop(L, 3);
  builders[lua_tointeger(L, lua_upvalueindex(1))].build(L, 1, &caps);
  return 1;
}

/* text.* that only take and return text ------------------------------------ */

static size_t arg_width(lua_State *L, int idx, size_t def)
{
  lua_Integer v = luaL_optinteger(L, idx, (lua_Integer)def);
  return v < 0 ? 0 : v > (lua_Integer)TEXT_WIDTH_MAX ? TEXT_WIDTH_MAX : (size_t)v;
}

static int tx_wrap(lua_State *L)
{
  size_t n;
  const char *p = need_text(L, 1, &n);
  text_wrap(scratch(L), p, n, arg_width(L, 2, 80), arg_width(L, 3, 0));
  push_buffer(L, &script_of(L)->tmp);
  return 1;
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

void open_text(lua_State *L)
{
  static const luaL_Reg fns[] = {
    { "wrap", tx_wrap }, { "pad", tx_pad }, { "cut", tx_cut }, { "width", tx_width }, { "strip", tx_strip },
    { "escape", tx_escape }, { "style", tx_style }, { "gradient", tx_gradient }, { "list", tx_list },
    { "plural", tx_plural }, { "article", tx_article }, { "capital", tx_capital }, { NULL, NULL }
  };
  size_t i;
  lua_newtable(L);
  luaL_setfuncs(L, fns, 0);
  for (i = 0; i < ARRAY_LEN(builders); i++) {
    lua_pushinteger(L, (lua_Integer)i);
    lua_pushcclosure(L, text_built, 1);
    lua_setfield(L, -2, builders[i].name);
  }
  lua_setfield(L, -2, "text");
}

/* The screen itself -------------------------------------------------------- */

int term_screen(lua_State *L)
{
  term_caps caps;
  caps_of(L, check_term(L), &caps);
  lua_createtable(L, 0, 6);
  lua_pushinteger(L, caps.width);
  lua_setfield(L, -2, "width");
  lua_pushinteger(L, caps.height);
  lua_setfield(L, -2, "height");
  lua_pushinteger(L, caps.colors);
  lua_setfield(L, -2, "colors");
  lua_pushboolean(L, caps.utf8);
  lua_setfield(L, -2, "utf8");
  lua_pushboolean(L, caps.reader);
  lua_setfield(L, -2, "reader");
  lua_pushboolean(L, !caps.no_map && !caps.reader);
  lua_setfield(L, -2, "map");
  return 1;
}

typedef struct screen_change { script *s; uint64_t whom; int v[5]; } screen_change;
#define SAME (-2)

static void change_screen(void *ctx, void *payload)
{
  const screen_change *c = payload;
  session *se = term_session(c->s, c->whom);
  (void)ctx;
  if (!se) return;
  if (c->v[0] != SAME) se->set_colors = c->v[0];
  if (c->v[1] != SAME) se->set_utf8 = c->v[1];
  if (c->v[2] != SAME) se->set_reader = c->v[2];
  if (c->v[3] != SAME) se->set_map = c->v[3];
  if (c->v[4] != SAME) se->set_width = c->v[4];
  session_refresh_caps(se);
}

/* set_screen{ colors = 256, utf8 = true, width = 100, map = "auto" } */
static int term_set_screen(lua_State *L)
{
  static const char *const names[] = { "colors", "utf8", "reader", "map", "width", NULL };
  static const undo_ops ops = { NULL, change_screen };
  uint64_t whom = check_term(L);
  screen_change c, *kept;
  int i;
  luaL_checktype(L, 2, LUA_TTABLE);
  only_options(L, 2, names, "set_screen");
  lua_settop(L, 2);
  for (i = 0; i < 5; i++) {
    int t = lua_getfield(L, 2, names[i]);
    c.v[i] = SAME;
    if (t == LUA_TSTRING && strcmp(lua_tostring(L, -1), "auto") == 0) c.v[i] = -1;
    else if (i == 0 && t == LUA_TBOOLEAN) c.v[i] = lua_toboolean(L, -1) ? 16777216 : 0;
    else if (i == 0 && t == LUA_TNUMBER) {
      lua_Number v = lua_tonumber(L, -1);
      c.v[i] = v >= 16777216 ? 16777216 : v >= 256 ? 256 : v >= 16 ? 16 : 0;
    } else if (i == 4 && t == LUA_TNUMBER) {
      lua_Number v = lua_tonumber(L, -1);
      c.v[i] = v >= 1000 ? 1000 : v >= 10 ? (int)v : 10;
    } else if (i > 0 && i < 4 && t == LUA_TBOOLEAN) c.v[i] = lua_toboolean(L, -1);
    else if (t != LUA_TNIL) need_option(L, 0, names[i], i == 0 ? "a number, true, false or \"auto\"" : i == 4 ? "a number or \"auto\"" : "true, false or \"auto\"");
  }
  lua_settop(L, 1);
  if (!whom) return 1;
  kept = world_undo(script_of(L)->w, &ops, sizeof *kept);
  if (!kept) return raise_err(L, ERR_NOMEM, "cannot change the screen");
  *kept = c;
  kept->s = script_of(L);
  kept->whom = whom;
  return 1;
}

/* Questions ---------------------------------------------------------------- */

/* Asks and stops the script here. opts is 0 or the index of a table or nil. It goes on in k with the answer, or nil when
 * the time ran out, at the top of the stack. */
static int asked(lua_State *L, int status, lua_KContext ctx);

static int ask(lua_State *L, const char *prompt, size_t n, str *before, int opts, lua_KFunction k)
{
  script *s = script_of(L);
  question *q;
  if (n > TEXT_MAX) { str_unref(before); luaL_error(L, "the question is too long"); }
  q = question_new(prompt, n);
  if (!q) { str_unref(before); return raise_err(L, ERR_NOMEM, "cannot ask"); }
  q->before = before;
  question_free(s->ask);
  s->ask = q;                                              /* kept there if Lua fails below */
  if (opts && lua_istable(L, opts)) {
    if (lua_getfield(L, opts, "timeout") != LUA_TNIL) {
      lua_Number sec = luaL_checknumber(L, -1);
      if (!(sec > 0)) return luaL_error(L, "timeout must be more than 0 seconds");
      q->deadline_ms = time_mono_ms() + (uint64_t)((sec < 86400 ? sec : 86400) * 1000.0) + 1;
    }
    /* For a number, max is about the number and not the length of the line. */
    if (lua_getfield(L, opts, "max") == LUA_TNUMBER && k == asked && lua_tonumber(L, -1) >= 1) q->max_chars = (size_t)fitted(lua_tonumber(L, -1), 1, 1000000);
    (void)lua_getfield(L, opts, "secret");
    q->secret = lua_toboolean(L, -1);
    lua_pop(L, 3);
  }
  s->yielded = WAIT_ANSWER;
  return lua_yieldk(L, 0, 0, k);
}

static int nothing(lua_State *L) { lua_pushnil(L); return 1; }

/* For an NPC there is no answer. Checks everything before asking. */
static int nobody(lua_State *L)
{
  uint64_t whom = check_term(L);
  if (!whom) return 1;
  need_wait(L);
  script_of(L)->ask_whom = whom;
  return 0;
}

/* The options of a question are looked at before it is asked, not when the
 * answer comes. number: they are about a number, not a line. */
static void check_question(lua_State *L, int opts, int number)
{
  static const char *const all[] = { "timeout", "max", "min", "default", "secret" };
  int i, top = lua_gettop(L);
  if (!lua_istable(L, opts)) return;
  luaL_checkstack(L, 10, NULL);
  for (i = 0; i < 5; i++) {
    int t = lua_getfield(L, opts, all[i]);
    if (t == LUA_TNIL) continue;
    if (i == 4) need_option(L, t == LUA_TBOOLEAN, all[i], "true or false");
    else if (i == 3 && !number) need_option(L, lua_isstring(L, -1), all[i], "text");
    else need_option(L, lua_isnumber(L, -1) && lua_tonumber(L, -1) == lua_tonumber(L, -1), all[i], "a number");
  }
  if (!lua_isnil(L, top + 1) && !(lua_tonumber(L, top + 1) > 0)) luaL_error(L, "timeout must be more than 0 seconds");
  if (!number && !lua_isnil(L, top + 2) && lua_tonumber(L, top + 2) < 1) luaL_error(L, "max must be at least 1");
  if (number && !lua_isnil(L, top + 2) && !lua_isnil(L, top + 3) && lua_tonumber(L, top + 3) > lua_tonumber(L, top + 2))
    luaL_error(L, "min must not be larger than max");
  lua_settop(L, top);
}

/* "How much? " with a default of 10 becomes "How much? [10] ". */
static const char *with_default(lua_State *L, const char *p, size_t *n, const char *def)
{
  size_t len = *n;
  while (len > 0 && p[len - 1] == ' ') len--;
  lua_pushlstring(L, p, len);
  lua_pushfstring(L, " [%s] ", def);
  lua_concat(L, 2);
  return lua_tolstring(L, -1, n);
}

static int asked(lua_State *L, int status, lua_KContext ctx)
{
  (void)status;
  (void)ctx;
  if (lua_type(L, -1) == LUA_TSTRING && lua_rawlen(L, -1) == 0 && lua_istable(L, 3)) {
    if (lua_getfield(L, 3, "default") == LUA_TNIL) lua_pop(L, 1);
  }
  return 1;
}

static int term_ask(lua_State *L)
{
  size_t n;
  const char *p = luaL_checklstring(L, 2, &n);
  static const char *const names[] = { "default", "max", "timeout", "secret", NULL };
  check_opts(L, 3, names, "ask");
  check_question(L, 3, 0);
  lua_settop(L, 3);
  if (nobody(L)) return nothing(L);
  if (lua_istable(L, 3) && lua_getfield(L, 3, "default") != LUA_TNIL) p = with_default(L, p, &n, luaL_tolstring(L, -1, NULL));
  return ask(L, p, n, NULL, 3, asked);
}

static int ask_number_again(lua_State *L, const char *why);

static int asked_number(lua_State *L, int status, lua_KContext ctx)
{
  const char *z;
  lua_Number v;
  (void)status;
  (void)ctx;
  if (lua_isnil(L, -1)) return 1;
  z = lua_tostring(L, -1);
  if (!*z && lua_istable(L, 3)) {
    if (lua_getfield(L, 3, "default") != LUA_TNIL) return 1;
    lua_pop(L, 1);
  }
  if (lua_stringtonumber(L, z) == 0) return ask_number_again(L, "Please type a number.");
  if (lua_istable(L, 3)) {
    v = lua_tonumber(L, -1);
    if (lua_getfield(L, 3, "min") != LUA_TNIL && v < luaL_checknumber(L, -1))
      return ask_number_again(L, lua_pushfstring(L, "It must be at least %s.", luaL_tolstring(L, -1, NULL)));
    if (lua_getfield(L, 3, "max") != LUA_TNIL && v > luaL_checknumber(L, -1))
      return ask_number_again(L, lua_pushfstring(L, "It must be at most %s.", luaL_tolstring(L, -1, NULL)));
    lua_pop(L, 2);
  }
  if (lua_tonumber(L, -1) != lua_tonumber(L, -1)) return ask_number_again(L, "Please type a number.");
  return 1;
}

static int ask_number_again(lua_State *L, const char *why)
{
  size_t n;
  const char *p = lua_tolstring(L, 2, &n);
  if (why) {
    err e = tell_later(script_of(L), check_term(L), SAY_LINE, why, strlen(why));
    if (e != ERR_OK) return raise_err(L, e, "cannot ask");
  }
  if (nobody(L)) return nothing(L);
  lua_settop(L, 3);
  if (lua_istable(L, 3) && lua_getfield(L, 3, "default") != LUA_TNIL) p = with_default(L, p, &n, luaL_tolstring(L, -1, NULL));
  return ask(L, p, n, NULL, 3, asked_number);
}

static int term_ask_number(lua_State *L)
{
  static const char *const names[] = { "default", "min", "max", "timeout", "secret", NULL };
  (void)luaL_checkstring(L, 2);
  check_opts(L, 3, names, "ask_number");
  check_question(L, 3, 1);
  lua_settop(L, 3);
  return ask_number_again(L, NULL);
}

static int asked_confirm(lua_State *L, int status, lua_KContext ctx);

static int ask_confirm(lua_State *L)
{
  size_t n;
  const char *p = lua_tolstring(L, 2, &n);
  if (nobody(L)) return nothing(L);
  while (n > 0 && p[n - 1] == ' ') n--;
  lua_pushlstring(L, p, n);
  lua_pushstring(L, lua_isnil(L, 3) ? " [y/n] " : lua_toboolean(L, 3) ? " [Y/n] " : " [y/N] ");
  lua_concat(L, 2);
  p = lua_tolstring(L, -1, &n);
  return ask(L, p, n, NULL, 0, asked_confirm);
}

/* "y", "ye" or "yes", in any case; or the same for "no". */
static int begins(const char *word, const char *z, size_t n)
{
  size_t i;
  while (n > 0 && *z == ' ') { z++; n--; }
  while (n > 0 && z[n - 1] == ' ') n--;
  for (i = 0; i < n; i++) if (!word[i] || (z[i] | 32) != word[i]) return 0;
  return n > 0;
}

static int asked_confirm(lua_State *L, int status, lua_KContext ctx)
{
  size_t n = 0;
  const char *z = lua_tolstring(L, -1, &n);
  (void)status;
  (void)ctx;
  if (!z || !*z) {
    if (!z || !lua_isnil(L, 3)) { lua_pushboolean(L, lua_toboolean(L, 3)); return 1; }
  } else if (begins("yes", z, n)) { lua_pushboolean(L, 1); return 1; }
  else if (begins("no", z, n)) { lua_pushboolean(L, 0); return 1; }
  {
    err e = tell_later(script_of(L), check_term(L), SAY_LINE, "Please answer yes or no.", 24);
    if (e != ERR_OK) return raise_err(L, e, "cannot ask");
  }
  lua_settop(L, 3);
  return ask_confirm(L);
}

static int term_confirm(lua_State *L)
{
  (void)luaL_checkstring(L, 2);
  lua_settop(L, 3);
  return ask_confirm(L);
}

/* menu(title, choices, { cancel = "Nothing", timeout = 30 })
 *
 * The choices are read once, before the first question: the script may change
 * its list while it waits, and a metamethod says something else every time.
 * On the stack: the options at 3, the labels at 4 and the values at 5. The line
 * that cancels has a label but no value. */
#define MENU_MAX 500

static int asked_menu(lua_State *L, int status, lua_KContext ctx);

static int ask_menu(lua_State *L, int whole)
{
  lua_Integer i, n = (lua_Integer)lua_rawlen(L, 4);
  char prompt[64];
  buffer *b = scratch(L);
  str *before = NULL;
  if (nobody(L)) return nothing(L);
  if (whole) {
    size_t len;
    const char *p = lua_tolstring(L, 2, &len);
    if (len) { buf_add(b, p, len); buf_add_c(b, '\n'); }
    for (i = 1; i <= n; i++) {
      (void)lua_rawgeti(L, 4, i);
      p = lua_tolstring(L, -1, &len);
      buf_addf(b, "%s%2d{/}) ", "{bold}", (int)i);
      buf_add(b, p, len);
      if (i < n) buf_add_c(b, '\n');
      lua_pop(L, 1);
    }
    if (buf_err(b) == ERR_OK && b->len > TEXT_MAX) return raise_err(L, ERR_LIMIT, "the menu is too long");
    if (buf_err(b) != ERR_OK) return raise_err(L, buf_err(b), "the menu is too long");
    before = str_in(MEM_SESSION, b->data, b->len);
    if (!before) return raise_err(L, ERR_NOMEM, "cannot ask");
  }
  (void)snprintf(prompt, sizeof prompt, "Choose 1-%d: ", (int)n);
  return ask(L, prompt, strlen(prompt), before, 3, asked_menu);
}

static int same_start(const char *p, size_t n, const char *label, size_t len)
{
  size_t i;
  if (n > len) return 0;
  for (i = 0; i < n; i++) {
    int a = (unsigned char)p[i], b = (unsigned char)label[i];
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
    if (a != b) return 0;
  }
  return 1;
}

static int asked_menu(lua_State *L, int status, lua_KContext ctx)
{
  lua_Integer i, n, chosen = 0;
  size_t len;
  const char *p;
  int answer = lua_gettop(L), several = 0, cancel;
  (void)status;
  (void)ctx;
  if (lua_isnil(L, answer)) return 1;
  p = lua_tolstring(L, answer, &len);
  n = (lua_Integer)lua_rawlen(L, 4);
  cancel = n > (lua_Integer)lua_rawlen(L, 5);
  if (len == 0 && cancel) return nothing(L);
  if (lua_stringtonumber(L, p)) {
    lua_Number v = lua_tonumber(L, -1);
    for (i = 1; i <= n; i++) if (v == (lua_Number)i) chosen = i;
    lua_pop(L, 1);
  } else if (len) {
    for (i = 1; i <= n; i++) {
      size_t ln;
      const char *label;
      buffer *b;
      (void)lua_rawgeti(L, 4, i);
      label = lua_tolstring(L, -1, &ln);
      b = scratch(L);
      text_strip(b, label, ln);
      if (buf_err(b) == ERR_OK && same_start(p, len, b->data ? b->data : "", b->len)) {
        if (b->len == len) { chosen = i; several = 0; lua_pop(L, 1); break; }
        several += chosen != 0;
        if (!chosen) chosen = i;
      }
      lua_pop(L, 1);
    }
  }
  if (!chosen || several) {
    err e = tell_later(script_of(L), check_term(L), SAY_LINE, "Please choose one of the numbers.", 33);
    if (e != ERR_OK) return raise_err(L, e, "cannot ask");
    lua_settop(L, 5);
    return ask_menu(L, 0);
  }
  if (cancel && chosen == n) return nothing(L);
  (void)lua_rawgeti(L, 5, chosen);
  lua_pushinteger(L, chosen);
  return 2;
}

static int term_menu(lua_State *L)
{
  lua_Integer i, n;
  size_t sum = 0, len;
  static const char *const names[] = { "cancel", "timeout", NULL };
  lua_pushstring(L, luaL_optstring(L, 2, ""));
  if (lua_isnoneornil(L, 2)) lua_replace(L, 2); else lua_pop(L, 1);
  luaL_checktype(L, 3, LUA_TTABLE);
  check_opts(L, 4, names, "menu");
  check_question(L, 4, 0);
  lua_settop(L, 4);
  n = luaL_len(L, 3);
  if (n > MENU_MAX) return luaL_error(L, "a menu can have at most %d choices", MENU_MAX);
  if (n < 1 || nobody(L)) return nothing(L);
  luaL_checkstack(L, 10, NULL);
  lua_newtable(L);
  lua_newtable(L);
  for (i = 1; i <= n; i++) {
    int list = lua_geti(L, 3, i) == LUA_TTABLE;
    if (list) (void)lua_geti(L, 7, 1); else lua_pushvalue(L, 7);
    if (lua_isnil(L, 8)) return luaL_error(L, "choice %d has no text", (int)i);
    if (!list || lua_geti(L, 7, 2) == LUA_TNIL) lua_pushvalue(L, 8);
    lua_rawseti(L, 6, i);
    (void)luaL_tolstring(L, 8, &len);
    if (len > TEXT_MAX || (sum += len) > TEXT_MAX) return raise_err(L, ERR_LIMIT, "the menu is too long");
    lua_rawseti(L, 5, i);
    lua_settop(L, 6);
    (void)script_work(script_of(L), 1000);
  }
  if (lua_istable(L, 4) && lua_getfield(L, 4, "cancel") != LUA_TNIL && lua_toboolean(L, -1)) {
    if (lua_isboolean(L, -1)) lua_pushliteral(L, "Nothing"); else need_option(L, lua_isstring(L, -1), "cancel", "text or true");
    (void)lua_tostring(L, -1);
    lua_rawseti(L, 5, n + 1);
  }
  lua_settop(L, 6);
  lua_remove(L, 3);
  return ask_menu(L, 1);
}

static int asked_line(lua_State *L, int status, lua_KContext ctx)
{
  lua_Integer n = (lua_Integer)lua_rawlen(L, 4), max = 100;
  const char *z = lua_tostring(L, -1);
  (void)status;
  (void)ctx;
  if (lua_istable(L, 3)) {
    if (lua_getfield(L, 3, "max") == LUA_TNUMBER) max = fitted(lua_tonumber(L, -1), 0, 1000);
    lua_pop(L, 1);
  }
  if (z && strcmp(z, ".") != 0) {
    lua_rawseti(L, 4, ++n);
    if (n < max && n < 1000) {
      lua_settop(L, 4);
      if (nobody(L)) return nothing(L);
      return ask(L, "> ", 2, NULL, 0, asked_line);
    }
  }
  {
    luaL_Buffer b;
    lua_Integer i;
    lua_settop(L, 4);
    luaL_buffinit(L, &b);
    for (i = 1; i <= n; i++) {
      if (i > 1) luaL_addchar(&b, '\n');
      lua_rawgeti(L, 4, i);
      luaL_addvalue(&b);
    }
    luaL_pushresult(&b);
  }
  return 1;
}

static int term_ask_lines(lua_State *L)
{
  size_t n;
  const char *p = luaL_optlstring(L, 2, "Type your text. End with a line that has only a dot.", &n);
  str *before;
  static const char *const names[] = { "max", NULL };
  check_opts(L, 3, names, "ask_lines");
  check_question(L, 3, 0);
  lua_settop(L, 3);
  lua_newtable(L);
  if (nobody(L)) return nothing(L);
  if (n > TEXT_MAX) return luaL_error(L, "the question is too long");
  before = str_in(MEM_SESSION, p, n);
  if (!before) return raise_err(L, ERR_NOMEM, "cannot ask");
  return ask(L, "> ", 2, before, 0, asked_line);
}

static int asked_pause(lua_State *L, int status, lua_KContext ctx) { (void)L; (void)status; (void)ctx; return 0; }

static int term_pause(lua_State *L)
{
  size_t n;
  const char *p = luaL_optlstring(L, 2, "{dim}Press Enter to go on.{/} ", &n);
  if (nobody(L)) return nothing(L);
  return ask(L, p, n, NULL, 0, asked_pause);
}

/* Only in character generation: a name that a character may have. */
static int asked_name(lua_State *L, int status, lua_KContext ctx)
{
  script *s = script_of(L);
  size_t n;
  const char *p = lua_tolstring(L, -1, &n);
  char name[PLAYER_NAME_MAX];
  const char *why = "A name has 3 to 16 letters and nothing else.";
  err e;
  (void)status;
  (void)ctx;
  if (player_name_fix(p, n, name)) {
    if (!s->hooks.name_free || s->hooks.name_free(s->hooks.ctx, name, n)) { lua_pushlstring(L, name, n); return 1; }
    why = "That name is taken.";
  }
  e = tell_later(s, check_term(L), SAY_LINE, why, strlen(why));
  if (e != ERR_OK) return raise_err(L, e, "cannot ask");
  lua_settop(L, 2);
  if (nobody(L)) return nothing(L);
  p = lua_tolstring(L, 2, &n);
  return ask(L, p, n, NULL, 0, asked_name);
}

static int term_ask_name(lua_State *L)
{
  size_t n;
  const char *p = luaL_optlstring(L, 2, "What is your name? ", &n);
  if (lua_gettop(L) < 2) lua_pushstring(L, p);
  lua_settop(L, 2);
  if (nobody(L)) return nothing(L);
  return ask(L, p, n, NULL, 0, asked_name);
}

void add_terminal(lua_State *L, int methods)
{
  static const luaL_Reg fns[] = {
    { "tell", term_tell }, { "write", term_write }, { "page", term_page }, { "clear", term_clear },
    { "bell", term_bell }, { "set_screen", term_set_screen }, { "ask", term_ask },
    { "ask_number", term_ask_number }, { "confirm", term_confirm }, { "menu", term_menu },
    { "ask_lines", term_ask_lines }, { "pause", term_pause }, { "ask_name", term_ask_name },
    { "draw_map", term_draw_map }, { NULL, NULL }
  };
  size_t i;
  lua_pushvalue(L, methods);
  luaL_setfuncs(L, fns, 0);
  for (i = 0; i < ARRAY_LEN(builders); i++) {
    lua_pushinteger(L, (lua_Integer)i);
    lua_pushcclosure(L, term_built, 1);
    lua_setfield(L, -2, builders[i].name);
  }
  lua_pop(L, 1);
}
