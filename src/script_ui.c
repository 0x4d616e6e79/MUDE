/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What scripts draw besides text: bars, charts, grids, panels, trees and maps.
 * Every script value is read before anything is drawn, because reading may run
 * the script's own metamethods. DESIGN.md section 7.4.
 */
#include "script_int.h"

#include <stdio.h>
#include <string.h>

#include "mapview.h"
#include "platform_time.h"
#include "utf8.h"

/* Reading ------------------------------------------------------------------ */

#define NOT_A_STYLE "'%s' is not a color or style"

/* The texts of one element: kept alive in a table, and counted together. */
typedef struct keeper { int anchor; size_t sum; } keeper;

static cell no_cell(void) { cell c; c.p = ""; c.n = 0; return c; }

/* These three take the value at the top of the stack. */
static cell keep_text(lua_State *L, keeper *k, const char *what)
{
  cell c;
  if (!lua_isstring(L, -1)) need_option(L, lua_isnil(L, -1), what, "text");
  take_cell(L, k->anchor, &c, &k->sum);
  return c;
}

static cell keep_style(lua_State *L, keeper *k)
{
  cell c;
  style_change st;
  if (!lua_isnil(L, -1)) need_option(L, lua_type(L, -1) == LUA_TSTRING, "color", "text");
  c.p = lua_tolstring(L, -1, &c.n);
  if (c.p && c.n && !style_parse(c.p, c.n, &st)) luaL_error(L, NOT_A_STYLE, shown(L, lua_gettop(L)));
  take_cell(L, k->anchor, &c, &k->sum);
  return c;
}

static cell keep_glyph(lua_State *L, keeper *k, unsigned widest)
{
  cell c;
  unsigned width = 0;
  if (lua_isstring(L, -1)) { c.p = lua_tolstring(L, -1, &c.n); width = text_glyph(c.p, c.n); }
  if (width == 0) need_option(L, 0, "glyph", "one character that can be seen");
  if (width > widest) luaL_error(L, "the glyph '%s' is too wide for a cell of one column", shown(L, lua_gettop(L)));
  take_cell(L, k->anchor, &c, &k->sum);
  return c;
}

static keeper new_keeper(lua_State *L)
{
  keeper k;
  luaL_checkstack(L, 20, NULL);
  lua_newtable(L);
  k.anchor = lua_gettop(L);
  k.sum = 0;
  return k;
}

static void *list_of(lua_State *L, size_t n, size_t size)
{
  void *p = lua_newuserdatauv(L, (n ? n : 1) * size, 0);
  memset(p, 0, (n ? n : 1) * size);
  return p;
}

static size_t need_list(lua_State *L, int idx, lua_Integer most, const char *what)
{
  lua_Integer n = list_len(L, idx);
  if (n > most) luaL_error(L, "%s can have at most %d entries", what, (int)most);
  return (size_t)n;
}

/* An option that is a finite number. Returns 0 if it is not there. */
static int opt_number(lua_State *L, int opts, const char *key, double *v)
{
  if (!lua_istable(L, opts)) return 0;
  if (lua_getfield(L, opts, key) == LUA_TNIL) { lua_pop(L, 1); return 0; }
  *v = lua_tonumber(L, -1);
  need_option(L, lua_isnumber(L, -1) && *v - *v == 0, key, "a number");
  lua_pop(L, 1);
  return 1;
}

static int opt_flag(lua_State *L, int opts, const char *key, int def)
{
  if (!lua_istable(L, opts)) return def;
  if (lua_getfield(L, opts, key) != LUA_TNIL) { need_option(L, lua_isboolean(L, -1), key, "true or false"); def = lua_toboolean(L, -1); }
  lua_pop(L, 1);
  return def;
}

/* A frame around something that is wider than any text --------------------- */

typedef struct around { cell title, color; int border; } around;

static around read_around(lua_State *L, int opts, const viewer *v, int with_color)
{
  around a;
  a.title = opt_text(L, opts, "title");
  a.color = with_color ? opt_style(L, opts) : no_cell();
  a.border = opt_border(L, opts, &v->caps, BORDER_NONE);
  return a;
}

/* The columns that are left inside. */
static size_t inside(const around *a, const viewer *v)
{
  size_t width = v->caps.width;
  if (a->border != BORDER_NONE) width = width > 4 ? width - 4 : 1;
  return width;
}

/* Pushes what was drawn in s->out. */
static void push_framed(lua_State *L, const around *a, const viewer *v)
{
  script *s = script_of(L);
  box_opts o;
  if (buf_err(&s->out) != ERR_OK || (a->border == BORDER_NONE && !a->title.n)) { push_buffer(L, &s->out); return; }
  memset(&o, 0, sizeof o);
  o.title = a->title;
  o.spec = a->color;
  o.border = a->border;
  o.max_width = v->caps.width;
  (void)script_work(s, s->out.len * 32);
  text_box(scratch(L), s->out.data ? s->out.data : "", s->out.len, &o);
  buf_clear(&s->out);
  push_buffer(L, &s->tmp);
}

static buffer *canvas(lua_State *L) { buffer *b = &script_of(L)->out; buf_clear(b); return b; }

/* Bars --------------------------------------------------------------------- */

#define COLORS_MAX 16

/* The options that bar and bars share. */
static void read_bar(lua_State *L, int opts, const viewer *v, bar_opts *o, cell *colors, keeper *k)
{
  static const char *const shows[] = { "value", "percent", "none" };
  cell show;
  size_t i, n;
  int list;
  memset(o, 0, sizeof *o);
  o->width = opt_size(L, opts, "width", 20);
  o->spec = opt_style(L, opts);
  o->words = v->caps.reader;
  if (!lua_istable(L, opts)) return;
  show = opt_text(L, opts, "show");
  if (show.n) {
    for (i = 0; i < 3 && strcmp(show.p, shows[i]) != 0; i++) {}
    if (i == 3) luaL_error(L, "show must be value, percent or none, not '%s'", shown(L, lua_gettop(L)));
    o->show = (int)i;
  }
  if (lua_getfield(L, opts, "colors") != LUA_TNIL) {
    need_option(L, lua_istable(L, -1), "colors", "a list of colors, from empty to full");
    list = lua_gettop(L);
    n = need_list(L, list, COLORS_MAX, "colors");
    for (i = 0; i < n; i++) { (void)lua_geti(L, list, (lua_Integer)i + 1); colors[i] = keep_style(L, k); }
    o->colors = colors;
    o->color_count = n;
  }
  if (lua_getfield(L, opts, "glyphs") != LUA_TNIL) {
    need_option(L, lua_istable(L, -1), "glyphs", "a list of two characters, full and empty");
    list = lua_gettop(L);
    (void)lua_geti(L, list, 1);
    o->full = keep_glyph(L, k, 2);
    (void)lua_geti(L, list, 2);
    o->rest = keep_glyph(L, k, 2);
    if (text_glyph(o->full.p, o->full.n) != text_glyph(o->rest.p, o->rest.n)) luaL_error(L, "the two glyphs must be equally wide");
  }
}

void build_bar(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "width", "color", "label", "colors", "show", "glyphs", NULL };
  double value = luaL_checknumber(L, arg), max = luaL_checknumber(L, arg + 1);
  bar_opts o;
  cell colors[COLORS_MAX], label;
  keeper k;
  check_opts(L, arg + 2, names, "bar");
  k = new_keeper(L);
  label = opt_text(L, arg + 2, "label");
  read_bar(L, arg + 2, v, &o, colors, &k);
  o.label = label;
  if (value != value || max != max) luaL_error(L, "a bar needs numbers, not 0/0");
  text_bar(scratch(L), value, max, &o);
  push_buffer(L, &script_of(L)->tmp);
}

void build_bars(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "width", "color", "colors", "show", "glyphs", "title", "border", NULL };
  static const char *const extra[] = { "color", NULL };
  bar_opts o;
  bar_item *items;
  cell colors[COLORS_MAX];
  size_t n, i;
  keeper k;
  around a;
  luaL_checktype(L, arg, LUA_TTABLE);
  check_opts(L, arg + 1, names, "bars");
  k = new_keeper(L);
  a = read_around(L, arg + 1, v, 0);
  read_bar(L, arg + 1, v, &o, colors, &k);
  n = need_list(L, arg, 1000, "bars");
  items = list_of(L, n, sizeof *items);
  luaL_checkstack(L, 20, NULL);
  for (i = 0; i < n; i++) {
    int top = lua_gettop(L), number;
    (void)script_work(script_of(L), 2000);
    if (lua_geti(L, arg, (lua_Integer)i + 1) != LUA_TTABLE) luaL_error(L, "bar %d must be a list: { label, value, max }", (int)i + 1);
    if (stray_key(L, top + 1, 3, extra)) luaL_error(L, "bar %d has no '%s', only: label, value, max, and color = ", (int)i + 1, shown(L, lua_gettop(L)));
    (void)lua_geti(L, top + 1, 1);
    items[i].label = keep_text(L, &k, "the label of a bar");
    (void)lua_geti(L, top + 1, 2);
    items[i].value = lua_tonumberx(L, -1, &number);
    if (!number || items[i].value != items[i].value) luaL_error(L, "bar %d needs a number after its label", (int)i + 1);
    if (lua_geti(L, top + 1, 3) != LUA_TNIL) {
      items[i].max = lua_tonumberx(L, -1, &items[i].has_max);
      if (!items[i].has_max || items[i].max != items[i].max) luaL_error(L, "the largest value of bar %d must be a number", (int)i + 1);
    }
    (void)lua_getfield(L, top + 1, "color");
    items[i].spec = keep_style(L, &k);
    lua_settop(L, top);
  }
  text_bars(canvas(L), items, n, &o, inside(&a, v));
  push_framed(L, &a, v);
}

/* Charts ------------------------------------------------------------------- */

/* A list of finite numbers, with the lowest and the highest. */
static double *read_values(lua_State *L, int arg, size_t *count, double *low, double *high)
{
  size_t i, n;
  double *v;
  luaL_checktype(L, arg, LUA_TTABLE);
  n = need_list(L, arg, CELLS_MAX, "the list");
  v = list_of(L, n, sizeof *v);
  *low = *high = 0;
  for (i = 0; i < n; i++) {
    int number;
    (void)lua_geti(L, arg, (lua_Integer)i + 1);
    v[i] = lua_tonumberx(L, -1, &number);
    if (!number || !(v[i] - v[i] == 0)) luaL_error(L, "value %d is not a number that can be drawn", (int)i + 1);
    lua_pop(L, 1);
    if (i == 0 || v[i] < *low) *low = v[i];
    if (i == 0 || v[i] > *high) *high = v[i];
    if (i % 1000 == 0) (void)script_work(script_of(L), 100000);
  }
  *count = n;
  return v;
}

static void read_range(lua_State *L, int opts, chart_opts *o)
{
  int a = opt_number(L, opts, "min", &o->min), b = opt_number(L, opts, "max", &o->max);
  if (a && b && !(o->min < o->max)) luaL_error(L, "min must be less than max");
}

static void chart_words(buffer *out, const double *v, size_t n, double low, double high)
{
  buf_add_z(out, "lowest ");
  text_number(out, low);
  buf_add_z(out, ", highest ");
  text_number(out, high);
  buf_add_z(out, ", last ");
  text_number(out, v[n - 1]);
}

void build_spark(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "color", "min", "max", "width", NULL };
  chart_opts o;
  double low, high;
  const double *values;
  size_t n;
  memset(&o, 0, sizeof o);
  check_opts(L, arg + 1, names, "spark");
  values = read_values(L, arg, &n, &low, &high);
  o.min = low;
  o.max = high;
  read_range(L, arg + 1, &o);
  o.width = opt_size(L, arg + 1, "width", n < v->caps.width ? n : v->caps.width);
  if (o.width > v->caps.width) o.width = v->caps.width;
  o.spec = opt_style(L, arg + 1);
  if (n == 0) { lua_pushliteral(L, ""); return; }
  if (v->caps.reader) chart_words(scratch(L), values, n, low, high);
  else text_spark(scratch(L), values, n, &o);
  push_buffer(L, &script_of(L)->tmp);
}

#define GRAPH_HEIGHT_MAX 100

void build_graph(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "height", "width", "min", "max", "color", "title", "border", NULL };
  chart_opts o;
  around a;
  double low, high;
  const double *values;
  size_t n, room, margin;
  memset(&o, 0, sizeof o);
  check_opts(L, arg + 1, names, "graph");
  values = read_values(L, arg, &n, &low, &high);
  o.min = low > 0 ? 0 : low;                               /* so that twice as high is twice as much */
  o.max = high > o.min ? high : o.min + 1;
  read_range(L, arg + 1, &o);
  if (!(o.min < o.max)) o.min = o.max - 1;
  o.height = opt_size(L, arg + 1, "height", 8);
  if (o.height > GRAPH_HEIGHT_MAX) o.height = GRAPH_HEIGHT_MAX;
  a = read_around(L, arg + 1, v, 0);
  o.spec = opt_style(L, arg + 1);
  room = inside(&a, v);
  margin = graph_margin(o.min, o.max);
  room = room > margin ? room - margin : 1;
  o.width = opt_size(L, arg + 1, "width", n < room ? n : room);
  if (o.width > room) o.width = room;
  if (n == 0) { lua_pushliteral(L, ""); return; }
  if (v->caps.reader) chart_words(canvas(L), values, n, low, high);
  else {
    (void)script_work(script_of(L), o.height * (n + o.width) * 4);
    text_graph(canvas(L), values, n, &o);
  }
  push_framed(L, &a, v);
}

/* Grids -------------------------------------------------------------------- */

#define SYMBOLS_MAX 256
#define SIDE_MAX 1000                  /* rows, and cells in a row */
#define SPOTS_MAX 24                   /* what is named to a screen reader */
#define READ_MAX 200                   /* cells that are read out one by one */
#define OFTEN 6                        /* what is there more often is only counted */

typedef struct symbol { uint32_t cp; tile look; cell name; unsigned long count; } symbol;
typedef struct mark { lua_Integer x, y; tile look; cell name; } mark;

typedef struct picture {
  symbol *symbols;
  size_t symbol_count;
  mark *marks;
  size_t mark_count;
  tile *tiles;                         /* of the part that is shown */
  uint16_t *which;                     /* the symbol in each of them, plus one */
  grid_opts o;
  size_t left, top;                    /* where that part begins */
} picture;

/* A row given as a list of characters becomes a text; nil and false are empty. */
static void join_row(lua_State *L, int row, int number)
{
  luaL_Buffer b;
  lua_Integer i, n = list_len(L, row);
  if (n > SIDE_MAX) luaL_error(L, "a row can have at most %d cells", SIDE_MAX);
  luaL_buffinit(L, &b);
  for (i = 1; i <= n; i++) {
    size_t len;
    const char *z;
    (void)lua_geti(L, row, i);
    if (!lua_toboolean(L, -1)) { lua_pop(L, 1); luaL_addchar(&b, ' '); continue; }
    z = lua_isstring(L, -1) ? lua_tolstring(L, -1, &len) : NULL;
    if (!z || !text_glyph(z, len)) luaL_error(L, "cell %d of row %d must be one character", (int)i, number);
    luaL_addvalue(&b);
  }
  luaL_pushresult(&b);
}

/* What the legend says about a character. */
static symbol *symbol_for(lua_State *L, picture *p, int legend, const char *z, size_t n, uint32_t cp, keeper *k)
{
  static const char *const names[] = { "glyph", "color", "name", NULL };
  symbol *y;
  size_t i;
  int top = lua_gettop(L), kind = LUA_TNIL;
  for (i = 0; i < p->symbol_count; i++) if (p->symbols[i].cp == cp) return &p->symbols[i];
  if (i == SYMBOLS_MAX) luaL_error(L, "a grid can have at most %d different characters", SYMBOLS_MAX);
  y = &p->symbols[p->symbol_count++];
  y->cp = cp;
  lua_pushlstring(L, z, n);
  if (legend) { lua_pushvalue(L, -1); kind = lua_gettable(L, legend); } else lua_pushnil(L);
  if (kind == LUA_TTABLE) {
    only_options(L, top + 2, names, "an entry of the legend");
    (void)lua_getfield(L, top + 2, "color");
    y->look.color = keep_style(L, k);
    (void)lua_getfield(L, top + 2, "name");
    y->name = keep_text(L, k, "name");
    if (lua_getfield(L, top + 2, "glyph") != LUA_TNIL) y->look.glyph = keep_glyph(L, k, p->o.columns);
    else lua_pop(L, 1);
  } else {
    if (kind != LUA_TNIL && kind != LUA_TSTRING) luaL_error(L, "legend '%s' must be a color or { glyph, color, name }", shown(L, top + 1));
    y->look.color = keep_style(L, k);
    lua_pushnil(L);
  }
  if (y->look.glyph.n == 0 && cp != ' ') { lua_pushvalue(L, top + 1); y->look.glyph = keep_glyph(L, k, p->o.columns); }
  lua_settop(L, top);
  return y;
}

static void read_marks(lua_State *L, int opts, picture *p, keeper *k)
{
  static const char *const names[] = { "x", "y", "glyph", "color", "name", NULL };
  int list, top;
  size_t i;
  if (!lua_istable(L, opts) || lua_getfield(L, opts, "marks") == LUA_TNIL) return;
  need_option(L, lua_istable(L, -1), "marks", "a list such as { { x = 1, y = 2, glyph = \"@\" } }");
  list = lua_gettop(L);
  p->mark_count = need_list(L, list, 1000, "marks");
  p->marks = list_of(L, p->mark_count, sizeof *p->marks);
  luaL_checkstack(L, 10, NULL);
  top = lua_gettop(L);
  for (i = 0; i < p->mark_count; i++) {
    mark *m = &p->marks[i];
    int x, y;
    (void)script_work(script_of(L), 2000);
    if (lua_geti(L, list, (lua_Integer)i + 1) != LUA_TTABLE) luaL_error(L, "mark %d must be a table: { x =, y =, glyph =, color =, name = }", (int)i + 1);
    only_options(L, top + 1, names, "a mark");
    (void)lua_getfield(L, top + 1, "x");
    m->x = lua_tointegerx(L, -1, &x);
    (void)lua_getfield(L, top + 1, "y");
    m->y = lua_tointegerx(L, -1, &y);
    if (!x || !y) luaL_error(L, "mark %d needs whole numbers as x and y", (int)i + 1);
    if (m->x < 1 || m->x > SIDE_MAX) m->x = 0;             /* outside is outside, however far */
    if (m->y < 1 || m->y > SIDE_MAX) m->y = 0;
    if (lua_getfield(L, top + 1, "glyph") == LUA_TNIL) { lua_pop(L, 1); lua_pushliteral(L, "*"); }
    m->look.glyph = keep_glyph(L, k, p->o.columns);
    (void)lua_getfield(L, top + 1, "color");
    m->look.color = keep_style(L, k);
    (void)lua_getfield(L, top + 1, "name");
    m->name = keep_text(L, k, "name");
    lua_settop(L, top);
  }
}

/* Which part to show when not everything fits: the middle can be chosen. */
static size_t part_shown(lua_State *L, int opts, const char *size, const char *middle, size_t all, size_t room, size_t *start)
{
  size_t n = opt_size(L, opts, size, all);
  double at;
  if (n > all) n = all;
  if (n > room) n = room;
  *start = 0;
  if (opt_number(L, opts, middle, &at)) {
    lua_Integer v = fitted(at, 1, SIDE_MAX) - 1 - (lua_Integer)(n / 2);
    if (v > (lua_Integer)(all - n)) v = (lua_Integer)(all - n);
    *start = v > 0 ? (size_t)v : 0;
  }
  return n;
}

/* labels = true, or { columns = list, rows = list }. */
static const cell *read_labels(lua_State *L, int labels, const char *key, size_t start, size_t count, keeper *k)
{
  static const char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  cell *c = list_of(L, count, sizeof *c);
  int across = *key == 'c', list = 0;
  size_t i;
  if (lua_istable(L, labels)) {
    if (lua_getfield(L, labels, key) == LUA_TNIL) return NULL;
    need_option(L, lua_istable(L, -1), key, "a list of texts");
    list = lua_gettop(L);
  }
  for (i = 0; i < count; i++) {
    c[i] = no_cell();
    if (list) { (void)lua_geti(L, list, (lua_Integer)(start + i) + 1); c[i] = keep_text(L, k, "a label"); }
    else if (!across) { lua_pushfstring(L, "%d", (int)(start + i) + 1); c[i] = keep_text(L, k, "a label"); }
    else if (start + i < sizeof letters - 1) { c[i].p = letters + start + i; c[i].n = 1; }
  }
  return c;
}

static void add_spot(buffer *b, const picture *p, cell name, size_t x, size_t y)
{
  buf_add(b, name.p, name.n);
  if (p->o.across && p->o.down) {
    buf_add_z(b, " at ");
    buf_add(b, p->o.across[x].p, p->o.across[x].n);
    buf_add(b, p->o.down[y].p, p->o.down[y].n);
  } else buf_addf(b, " at %lu, %lu", (unsigned long)(p->left + x) + 1, (unsigned long)(p->top + y) + 1);
}

/* Where everything is that has a name. */
static void grid_words(buffer *out, const picture *p)
{
  size_t i, at, spots = 0, cells = p->o.cols * p->o.rows;
  for (i = 0; i < p->mark_count && spots < SPOTS_MAX; i++) {
    const mark *m = &p->marks[i];
    lua_Integer x = m->x - 1 - (lua_Integer)p->left, y = m->y - 1 - (lua_Integer)p->top;
    if (m->name.n == 0 || x < 0 || y < 0 || x >= (lua_Integer)p->o.cols || y >= (lua_Integer)p->o.rows) continue;
    if (spots++) buf_add_z(out, ", ");
    add_spot(out, p, m->name, (size_t)x, (size_t)y);
  }
  for (at = 0; at < cells && spots < SPOTS_MAX; at++) {
    const symbol *y = p->which[at] ? &p->symbols[p->which[at] - 1] : NULL;
    if (!y || y->name.n == 0 || y->count > OFTEN) continue;
    if (spots++) buf_add_z(out, ", ");
    add_spot(out, p, y->name, at % p->o.cols, at / p->o.cols);
  }
  for (i = 0; i < p->symbol_count && spots < SPOTS_MAX; i++) {
    const symbol *y = &p->symbols[i];
    if (y->name.n == 0 || y->count <= OFTEN) continue;
    if (spots++) buf_add_z(out, ", ");
    buf_add(out, y->name.p, y->name.n);
    buf_addf(out, " %lu times", y->count);
  }
  if (spots) return;
  if (cells > READ_MAX) { buf_addf(out, "A picture of %lu by %lu.", (unsigned long)p->o.cols, (unsigned long)p->o.rows); return; }
  /* A small one without names, such as a game of chess, is read row by row. */
  for (i = 0; i < p->o.rows; i++) {
    size_t c, blank = 0;
    if (i) buf_add_c(out, '\n');
    if (p->o.down) buf_add(out, p->o.down[i].p, p->o.down[i].n);
    else buf_addf(out, "%lu", (unsigned long)(p->top + i) + 1);
    buf_add_c(out, ':');
    for (c = 0; c < p->o.cols; c++) {
      cell g = p->tiles[i * p->o.cols + c].glyph;
      if (g.n == 0) { blank++; continue; }
      for (; blank; blank--) buf_add_z(out, " empty");
      buf_add_c(out, ' ');
      text_escape(out, g.p, g.n);
    }
    if (blank == p->o.cols) buf_add_z(out, " empty");
  }
}

/* What the symbols mean, for those who see them. */
static void add_key(lua_State *L, buffer *out, const picture *p, size_t width)
{
  size_t i, n = 0, sum = 0;
  int anchor;
  cell *c = cells_of(L, p->symbol_count + p->mark_count, &anchor);
  for (i = 0; i < p->symbol_count + p->mark_count; i++) {
    int is_mark = i >= p->symbol_count;
    const tile *look = is_mark ? &p->marks[i - p->symbol_count].look : &p->symbols[i].look;
    cell name = is_mark ? p->marks[i - p->symbol_count].name : p->symbols[i].name;
    buffer *b;
    if (name.n == 0 || look->glyph.n == 0 || (!is_mark && p->symbols[i].count == 0)) continue;
    b = scratch(L);
    text_open(b, look->color);
    text_escape(b, look->glyph.p, look->glyph.n);
    text_close(b, look->color);
    buf_add_c(b, ' ');
    buf_add(b, name.p, name.n);
    push_buffer(L, b);
    take_cell(L, anchor, &c[n++], &sum);
  }
  if (n == 0) return;
  buf_add_c(out, '\n');
  text_columns(out, c, n, width);
}

/* Fills the part that is shown from the rows, which are texts by now. */
static void fill_tiles(lua_State *L, picture *p, const cell *rows, int legend, keeper *k)
{
  size_t r, c, i;
  for (r = 0; r < p->o.rows; r++) {
    const cell *row = &rows[p->top + r];
    size_t at = 0;
    const symbol *before = NULL;
    for (c = 0; at < row->n && c < p->left + p->o.cols; c++) {
      uint32_t cp;
      size_t n = utf8_next(row->p + at, row->n - at, &cp, NULL);
      if (c >= p->left) {
        symbol *y = before && before->cp == cp ? &p->symbols[before - p->symbols] : symbol_for(L, p, legend, row->p + at, n, cp, k);
        tile *t = &p->tiles[r * p->o.cols + c - p->left];
        *t = y->look;
        p->which[r * p->o.cols + c - p->left] = (uint16_t)(y - p->symbols + 1);
        y->count++;
        before = y;
      }
      at += n;
    }
    (void)script_work(script_of(L), row->n * 100);
  }
  for (i = 0; i < p->mark_count; i++) {
    const mark *m = &p->marks[i];
    lua_Integer x = m->x - 1, y = m->y - 1;
    if (x < (lua_Integer)p->left || y < (lua_Integer)p->top || x >= (lua_Integer)(p->left + p->o.cols) || y >= (lua_Integer)(p->top + p->o.rows)) continue;
    p->tiles[((size_t)y - p->top) * p->o.cols + (size_t)x - p->left] = m->look;
  }
}

void build_grid(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "legend", "marks", "wide", "key", "labels", "width", "height", "x", "y", "alt", "title", "border", "color", NULL };
  static const char *const sides[] = { "columns", "rows", NULL };
  int opts = arg + 1, legend = 0, labels = 0, key;
  size_t rows, cols = 0, i, room;
  cell *texts, alt;
  picture p;
  keeper k;
  around a;
  luaL_checktype(L, arg, LUA_TTABLE);
  check_opts(L, opts, names, "grid");
  memset(&p, 0, sizeof p);
  k = new_keeper(L);
  a = read_around(L, opts, v, 1);
  p.o.columns = opt_flag(L, opts, "wide", 0) ? 2 : 1;
  key = opt_flag(L, opts, "key", 0);
  alt = opt_text(L, opts, "alt");
  if (lua_istable(L, opts)) {
    if (lua_getfield(L, opts, "legend") != LUA_TNIL) { need_option(L, lua_istable(L, -1), "legend", "a table"); legend = lua_gettop(L); }
    if (lua_getfield(L, opts, "labels") != LUA_TNIL && lua_toboolean(L, -1)) {
      labels = lua_gettop(L);
      need_option(L, lua_istable(L, -1) || lua_isboolean(L, -1), "labels", "true or { columns = { }, rows = { } }");
      only_options(L, labels, sides, "labels");
    }
  }
  rows = need_list(L, arg, SIDE_MAX, "a grid");
  texts = list_of(L, rows, sizeof *texts);
  luaL_checkstack(L, 20, NULL);
  for (i = 0; i < rows; i++) {
    int top = lua_gettop(L);
    size_t n = 0, at = 0;
    if (lua_geti(L, arg, (lua_Integer)i + 1) == LUA_TTABLE) { join_row(L, top + 1, (int)i + 1); lua_replace(L, top + 1); }
    if (lua_type(L, top + 1) != LUA_TSTRING) luaL_error(L, "row %d of the grid must be text or a list of characters", (int)i + 1);
    texts[i] = keep_text(L, &k, "a row");
    while (at < texts[i].n) {
      uint32_t cp;
      int valid;
      size_t len = utf8_next(texts[i].p + at, texts[i].n - at, &cp, &valid);
      if (!valid || !text_glyph(texts[i].p + at, len)) luaL_error(L, "row %d of the grid has something in it that is not a character to see", (int)i + 1);
      at += len;
      n++;
    }
    if (n > SIDE_MAX) luaL_error(L, "a row can have at most %d cells", SIDE_MAX);
    if (n > cols) cols = n;
  }
  /* Rows first, because their labels take columns away. */
  p.o.rows = part_shown(L, opts, "height", "y", rows, rows, &p.top);
  if (labels) p.o.down = read_labels(L, labels, "rows", p.top, p.o.rows, &k);
  room = inside(&a, v);
  if (p.o.down) {
    size_t widest = 0;
    for (i = 0; i < p.o.rows; i++) { size_t w = text_width(p.o.down[i].p, p.o.down[i].n); if (w > widest) widest = w; }
    room = room > widest + 1 ? room - widest - 1 : 1;
  }
  p.o.cols = part_shown(L, opts, "width", "x", cols, room < p.o.columns ? 1 : room / p.o.columns, &p.left);
  if (labels) p.o.across = read_labels(L, labels, "columns", p.left, p.o.cols, &k);
  if (p.o.cols * p.o.rows > CELLS_MAX) luaL_error(L, "the grid is too large");
  p.symbols = list_of(L, SYMBOLS_MAX, sizeof *p.symbols);
  p.tiles = list_of(L, p.o.cols * p.o.rows, sizeof *p.tiles);
  p.which = list_of(L, p.o.cols * p.o.rows, sizeof *p.which);
  luaL_checkstack(L, 20, NULL);
  read_marks(L, opts, &p, &k);
  fill_tiles(L, &p, texts, legend, &k);
  if (p.o.cols == 0) { lua_pushliteral(L, ""); return; }
  if (v->caps.reader) {
    buffer *b = canvas(L);
    if (alt.n) buf_add(b, alt.p, alt.n); else grid_words(b, &p);
  } else {
    (void)script_work(script_of(L), p.o.cols * p.o.rows * 200);
    text_grid(canvas(L), p.tiles, &p.o);
    if (key) add_key(L, &script_of(L)->out, &p, inside(&a, v));
  }
  push_framed(L, &a, v);
}

/* Panels ------------------------------------------------------------------- */

void build_panels(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "gap", "border", "color", "align", "width", NULL };
  static const char *const each[] = { "title", "width", "border", "color", "align", NULL };
  panel *p;
  box_opts all;
  cell align;
  double gap = 1;
  size_t n, i;
  keeper k;
  luaL_checktype(L, arg, LUA_TTABLE);
  check_opts(L, arg + 1, names, "panels");
  k = new_keeper(L);
  memset(&all, 0, sizeof all);
  (void)opt_number(L, arg + 1, "gap", &gap);
  all.border = opt_border(L, arg + 1, &v->caps, BORDER_LINE);
  all.spec = opt_style(L, arg + 1);
  all.width = opt_size(L, arg + 1, "width", 0);
  all.max_width = v->caps.width;
  align = opt_text(L, arg + 1, "align");
  all.align = align.n ? as_align(L, align) : ALIGN_LEFT;
  n = need_list(L, arg, (lua_Integer)PANELS_MAX, "panels");
  p = list_of(L, n, sizeof *p);
  for (i = 0; i < n; i++) {
    int at;
    luaL_checkstack(L, 20, NULL);
    p[i].box = all;
    at = lua_geti(L, arg, (lua_Integer)i + 1);
    if (at != LUA_TTABLE) { p[i].text = keep_text(L, &k, "a panel"); continue; }
    at = lua_gettop(L);
    if (stray_key(L, at, 1, each)) luaL_error(L, "panel %d has no '%s', only: text, title, width, border, color, align", (int)i + 1, shown(L, lua_gettop(L)));
    (void)lua_geti(L, at, 1);
    if (lua_isnil(L, -1)) luaL_error(L, "the text of a panel must be text, not nil");
    p[i].text = keep_text(L, &k, "the text of a panel");
    p[i].box.title = opt_text(L, at, "title");
    p[i].box.width = opt_size(L, at, "width", all.width);
    p[i].box.border = opt_border(L, at, &v->caps, all.border);
    align = opt_style(L, at);
    if (align.n) p[i].box.spec = align;
    align = opt_text(L, at, "align");
    if (align.n) p[i].box.align = as_align(L, align);
    k.sum += p[i].box.title.n + p[i].box.spec.n;
    check_text(L, k.sum);
  }
  /* In words, one after the other. */
  text_panels(scratch(L), p, n, v->caps.reader ? 0 : v->caps.width, (size_t)fitted(gap, 0, 100));
  push_buffer(L, &script_of(L)->tmp);
}

/* A compass ---------------------------------------------------------------- */

static void draw_rose(buffer *out, unsigned open, cell color)
{
  static const struct { unsigned char row, col; signed char dir; const char *name; } points[] = {
    { 0, 0, DIR_NW, "NW" }, { 0, 3, DIR_N, "N" }, { 0, 5, DIR_NE, "NE" }, { 0, 9, DIR_UP, "Up" },
    { 1, 1, DIR_W, "W" }, { 1, 3, -1, "@" }, { 1, 5, DIR_E, "E" },
    { 2, 0, DIR_SW, "SW" }, { 2, 3, DIR_S, "S" }, { 2, 5, DIR_SE, "SE" }, { 2, 9, DIR_DOWN, "Down" }
  };
  size_t i, col = 0;
  unsigned row = 0;
  for (i = 0; i < ARRAY_LEN(points); i++) {
    if (points[i].row != row) { buf_add_c(out, '\n'); row = points[i].row; col = 0; }
    if (points[i].dir >= 0 && !(open & 1u << points[i].dir)) continue;
    buf_add_repeat(out, ' ', points[i].col - col);
    if (points[i].dir < 0) buf_add_z(out, "{bold bright_white}@{/}");
    else { text_open(out, color); buf_add_z(out, points[i].name); text_close(out, color); }
    col = points[i].col + strlen(points[i].name);
  }
}

/* compass(exits, { color }); without a list, the ways from where one stands. */
void build_compass(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "color", NULL };
  unsigned open = 0;
  int d;
  cell color;
  buffer *b;
  check_opts(L, arg + 1, names, "compass");
  color = opt_style(L, arg + 1);
  if (color.n == 0) { color.p = "bold"; color.n = 4; }
  if (lua_isnoneornil(L, arg)) {
    world *w = need_world(L);
    const container *c = v->self ? world_container(w, v->self) : NULL;
    location at, to;
    int ok;
    if (!c) luaL_error(L, "compass needs a list of directions here, such as { \"north\", \"up\" }");
    if (!container_where(c, &at)) luaL_error(L, "this character is not on the map");
    for (d = 0; d < DIR_COUNT; d++) {
      err e = step_allowed(w, &at, d, &to, &ok);
      if (e != ERR_OK) raise_err(L, e, "cannot look around");
      if (ok) open |= 1u << d;
    }
  } else {
    size_t i, n;
    luaL_checktype(L, arg, LUA_TTABLE);
    n = need_list(L, arg, 100, "a compass");
    for (i = 0; i < n; i++) {
      size_t len = 0;
      const char *z;
      (void)lua_geti(L, arg, (lua_Integer)i + 1);
      z = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &len) : NULL;
      d = z ? dir_parse(z, len) : DIR_NONE;
      if (d < 0 || d >= DIR_COUNT) luaL_error(L, "'%s' is not a direction", shown(L, lua_gettop(L)));
      open |= 1u << d;
      lua_pop(L, 1);
    }
  }
  b = scratch(L);
  if (!v->caps.reader) draw_rose(b, open, color);
  else if (!open) buf_add_z(b, "There is no way out.");
  else {
    const char *before = "Ways: ";
    for (d = 0; d < DIR_COUNT; d++) if (open & 1u << d) { buf_add_z(b, before); buf_add_z(b, dir_name(d)); before = ", "; }
    buf_add_c(b, '.');
  }
  push_buffer(L, b);
}

/* Trees and lists ---------------------------------------------------------- */

#define TREE_MAX 2000

typedef struct forest { tree_line *v; size_t count; keeper k; } forest;

/* A branch is a text, or a list of its text and what grows from it. */
static void add_branches(lua_State *L, int list, lua_Integer from, unsigned depth, forest *f)
{
  lua_Integer i, n = list_len(L, list);
  if (depth == TREE_DEPTH_MAX) luaL_error(L, "a tree can have at most %d levels", (int)TREE_DEPTH_MAX);
  luaL_checkstack(L, 20, NULL);
  for (i = from; i <= n; i++) {
    tree_line *t;
    int top = lua_gettop(L), branch = lua_geti(L, list, i) == LUA_TTABLE;
    if (f->count == TREE_MAX) luaL_error(L, "a tree can have at most %d branches", TREE_MAX);
    t = &f->v[f->count++];
    t->depth = (unsigned char)depth;
    t->last = i == n;
    if (branch) (void)lua_geti(L, top + 1, 1);
    if (!lua_isstring(L, -1)) luaL_error(L, "every branch of a tree must be text, or a list that begins with its text");
    t->text = keep_text(L, &f->k, "a branch");
    if (branch) add_branches(L, top + 1, 2, depth + 1, f);
    lua_settop(L, top);
  }
}

void build_tree(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "width", NULL };
  forest f;
  size_t width;
  luaL_checktype(L, arg, LUA_TTABLE);
  check_opts(L, arg + 1, names, "tree");
  width = opt_size(L, arg + 1, "width", v->caps.width);
  f.k = new_keeper(L);
  f.v = list_of(L, TREE_MAX, sizeof *f.v);
  f.count = 0;
  add_branches(L, arg, 1, 0, &f);
  text_tree(scratch(L), f.v, f.count, width, v->caps.reader);
  push_buffer(L, &script_of(L)->tmp);
}

void build_checklist(lua_State *L, int arg, const viewer *v)
{
  static const char *const names[] = { "width", NULL };
  check_line *c;
  size_t width, n, i;
  keeper k;
  luaL_checktype(L, arg, LUA_TTABLE);
  check_opts(L, arg + 1, names, "checklist");
  width = opt_size(L, arg + 1, "width", v->caps.width);
  n = need_list(L, arg, 10000, "a checklist");
  k = new_keeper(L);
  c = list_of(L, n, sizeof *c);
  for (i = 0; i < n; i++) {
    int top = lua_gettop(L);
    if (lua_geti(L, arg, (lua_Integer)i + 1) == LUA_TTABLE) {
      if (stray_key(L, top + 1, 2, NULL)) luaL_error(L, "entry %d of the checklist has no '%s', only its text and whether it is done", (int)i + 1, shown(L, lua_gettop(L)));
      (void)lua_geti(L, top + 1, 2);
      c[i].done = lua_toboolean(L, -1);
      (void)lua_geti(L, top + 1, 1);
    }
    if (!lua_isstring(L, -1)) luaL_error(L, "entry %d of the checklist must be text or { text, done }", (int)i + 1);
    c[i].text = keep_text(L, &k, "an entry");
    lua_settop(L, top);
  }
  text_checklist(scratch(L), c, n, width, v->caps.reader);
  push_buffer(L, &script_of(L)->tmp);
}

/* Maps --------------------------------------------------------------------- */

#define MAP_MARKS_MAX 1000

/* The value at the top as a location of the map; it stays there. */
static void need_location_of(lua_State *L, const char *key, location *at)
{
  const proxy *p = to_proxy(L, -1);
  need_option(L, p && (p->kind == P_LOCATION || p->kind == P_CHARACTER || p->kind == P_REF), key, "a location, a character or a reference");
  if (!place_of(L, lua_gettop(L), at)) luaL_error(L, "%s is not anywhere on the map", key);
}

static void read_map_marks(lua_State *L, int opts, map_opts *o, keeper *k)
{
  static const char *const names[] = { "at", "glyph", "color", "name", "edge", NULL };
  int list, top;
  size_t i, n;
  map_mark *v;
  if (lua_getfield(L, opts, "marks") == LUA_TNIL) return;
  need_option(L, lua_istable(L, -1), "marks", "a list such as { { at = location, glyph = \"X\" } }");
  list = lua_gettop(L);
  n = need_list(L, list, MAP_MARKS_MAX, "marks");
  v = list_of(L, n, sizeof *v);
  luaL_checkstack(L, 20, NULL);
  top = lua_gettop(L);
  for (i = 0; i < n; i++) {
    int is_table = lua_geti(L, list, (lua_Integer)i + 1) == LUA_TTABLE;
    (void)script_work(script_of(L), 2000);
    v[i].glyph.p = "*";
    v[i].glyph.n = 1;
    v[i].color.p = "bright_yellow";
    v[i].color.n = 13;
    if (!is_table) { need_location_of(L, "a mark", &v[i].at); lua_settop(L, top); continue; }
    only_options(L, top + 1, names, "a mark");
    (void)lua_getfield(L, top + 1, "at");
    need_location_of(L, "at", &v[i].at);
    if (lua_getfield(L, top + 1, "glyph") != LUA_TNIL) v[i].glyph = keep_glyph(L, k, 1); else lua_pop(L, 1);
    if (lua_getfield(L, top + 1, "color") != LUA_TNIL) v[i].color = keep_style(L, k); else lua_pop(L, 1);
    (void)lua_getfield(L, top + 1, "name");
    v[i].name = keep_text(L, k, "name");
    v[i].edge = opt_flag(L, top + 1, "edge", 0);
    lua_settop(L, top);
  }
  o->marks = v;
  o->mark_count = n;
}

/* locations = a list of locations: only these, whether they can be seen or not. */
static void read_map_locations(lua_State *L, int opts, map_opts *o)
{
  int list;
  size_t i, n, side = 2u * (size_t)o->radius + 1;
  unsigned char *only;
  if (lua_getfield(L, opts, "locations") == LUA_TNIL) return;
  need_option(L, lua_istable(L, -1), "locations", "a list of locations");
  list = lua_gettop(L);
  n = need_list(L, list, CELLS_MAX, "locations");
  only = list_of(L, side * side, 1);
  luaL_checkstack(L, 10, NULL);
  for (i = 0; i < n; i++) {
    location at;
    lua_Integer x, y;
    (void)lua_geti(L, list, (lua_Integer)i + 1);
    need_location_of(L, "everything in locations", &at);
    lua_pop(L, 1);
    (void)script_work(script_of(L), 300);
    x = (lua_Integer)at.x - o->at.x + o->radius;
    y = (lua_Integer)at.y - o->at.y + o->radius;
    if (at.z == o->at.z && x >= 0 && y >= 0 && x < (lua_Integer)side && y < (lua_Integer)side) only[(size_t)y * side + (size_t)x] = 1;
  }
  o->only = only;
}

static void build_map(lua_State *L, int opts, const viewer *v, int small)
{
  static const char *const names[] = { "distance", "at", "marks", "sight", "locations", "title", "border", "color", "pixels", NULL };
  static const char *const fewer[] = { "distance", "at", "marks", "sight", "locations", "title", "border", "color", NULL };
  script *s = script_of(L);
  world *w = need_world(L);
  int words = v->caps.reader || v->caps.no_map;
  map_opts o;
  around a;
  keeper k;
  viewer as = *v;
  lua_Integer radius = small ? 5 : 8;
  err e;
  check_opts(L, opts, small ? names : fewer, small ? "minimap" : "draw_map");
  memset(&o, 0, sizeof o);
  o.self = v->self;
  o.narrow = small;
  k = new_keeper(L);
  as.caps.reader = (uint8_t)words;
  a = read_around(L, opts, &as, 1);
  if (!lua_istable(L, opts) || lua_getfield(L, opts, "at") == LUA_TNIL) {
    const container *c = v->self ? world_container(w, v->self) : NULL;     /* only now: the options may have deleted it */
    if (!c) luaL_error(L, "%s needs at = a location here", small ? "minimap" : "draw_map");
    if (!container_where(c, &o.at)) luaL_error(L, "this character is not on the map");
  } else need_location_of(L, "at", &o.at);
  if (lua_istable(L, opts)) {
    if (lua_getfield(L, opts, "distance") != LUA_TNIL) {
      int whole;
      radius = lua_tointegerx(L, -1, &whole);
      need_option(L, whole, "distance", "a whole number");
    }
    if (radius < 1) luaL_error(L, "distance must be above 0");
    o.all = !opt_flag(L, opts, "sight", 1);
    o.pixels = opt_flag(L, opts, "pixels", 0) && v->caps.utf8 && v->caps.colors >= 256;
  }
  if (radius > s->cfg->v[CFG_ACT_DISTANCE_MAX]) radius = (lua_Integer)s->cfg->v[CFG_ACT_DISTANCE_MAX];
  o.radius = (unsigned)radius;
  if (!words && o.radius > map_fits(&v->caps, &o, a.border != BORDER_NONE)) o.radius = map_fits(&v->caps, &o, a.border != BORDER_NONE);
  if (lua_istable(L, opts)) { read_map_marks(L, opts, &o, &k); read_map_locations(L, opts, &o); }
  e = words ? map_describe(w, &o, canvas(L)) : map_draw(w, &o, v->caps.utf8, canvas(L));
  if (e != ERR_OK) raise_err(L, e, "cannot draw the map");
  push_framed(L, &a, &as);
}

void build_draw_map(lua_State *L, int arg, const viewer *v) { build_map(L, arg, v, 0); }
void build_minimap(lua_State *L, int arg, const viewer *v) { build_map(L, arg, v, 1); }

/* A bar that fills while time passes ---------------------------------------- */

/*
 * progress(label, seconds, { width, color, stop }) waits, as wait() does, and
 * draws a bar meanwhile. It only ever adds to the line, because nothing here
 * moves the cursor; session_grow starts again below what others wrote.
 */
enum { AT_WHO = 1, AT_LABEL, AT_COLOR, AT_STOP, AT_START, AT_TIME, AT_LINE, AT_WIDTH, AT_DRAWN };

typedef struct growing { script *s; uint64_t whom, which, until_ms; str *text; size_t all, more; } growing;      /* all of the line is before all, what is new from more on */

static void grow_now(void *ctx, void *payload)
{
  growing *g = payload;
  session *se = term_session(g->s, g->whom);
  (void)ctx;
  if (se) session_grow(se, g->which, g->text->data, g->all, g->text->data + g->more, g->text->len - g->more, time_mono_ms(), g->until_ms);
  str_unref(g->text);
}

static void grow_not(void *ctx, void *payload) { (void)ctx; str_unref(((growing *)payload)->text); }

/* The line as it is now, and behind it only what is new. */
static void add_bar(buffer *b, cell color, size_t from, size_t to, size_t width, int last)
{
  if (to > from) {
    text_open(b, color);
    text_repeat(b, "\xe2\x96\x88", to - from);
    text_close(b, color);
  }
  if (!last) return;
  buf_add_z(b, "{dim}");
  text_repeat(b, "\xe2\x96\x91", width - to);
  buf_add_z(b, "{/}]");
}

/* With nothing new, it only tells the session that the line is still alive. */
static void show_progress(lua_State *L, const viewer *v, size_t now, int last, uint64_t wait_ms, int stopped)
{
  static const undo_ops ops = { grow_not, grow_now };
  script *s = script_of(L);
  size_t n, width = (size_t)lua_tointeger(L, AT_WIDTH), all;
  lua_Integer drawn = lua_tointeger(L, AT_DRAWN);
  cell label, color;
  buffer *b = scratch(L);
  growing *g;
  str *text;
  err e = ERR_OK;
  label.p = lua_tolstring(L, AT_LABEL, &label.n);
  color.p = lua_tolstring(L, AT_COLOR, &color.n);
  if (!v->whom || (v->caps.reader && drawn >= 0 && !last)) return;
  buf_add(b, label.p, label.n);
  if (v->caps.reader) {                                    /* the beginning and the end, and nothing between */
    unsigned long sec = (unsigned long)((lua_tointeger(L, AT_TIME) + 999) / 1000);
    if (last) buf_add_z(b, label.n ? stopped ? ": stopped." : ": done." : stopped ? "Stopped." : "Done.");
    else buf_addf(b, "%s%lu second%s.", label.n ? ": " : "", sec, sec == 1 ? "" : "s");
    if (buf_err(b) == ERR_OK) e = tell_later(s, v->whom, SAY_LINE, b->data, b->len);
    if (e != ERR_OK || buf_err(b) != ERR_OK) raise_err(L, e != ERR_OK ? e : buf_err(b), "cannot show the progress");
    return;
  }
  buf_add_z(b, label.n ? " [" : "[");
  add_bar(b, color, 0, now, width, last);
  all = b->len;
  if (drawn >= 0) add_bar(b, color, (size_t)drawn, now, width, last);
  n = b->len;
  s->said += n + 64;
  if (buf_err(b) == ERR_OK && s->said > SAID_MAX) e = ERR_LIMIT;
  if (e != ERR_OK || buf_err(b) != ERR_OK) raise_err(L, e != ERR_OK ? e : buf_err(b), "cannot show the progress");
  text = str_in(MEM_GENERAL, b->data, n);
  g = text ? world_undo(s->w, &ops, sizeof *g) : NULL;
  if (!g) { str_unref(text); raise_err(L, ERR_NOMEM, "cannot show the progress"); return; }
  g->s = s;
  g->whom = v->whom;
  g->which = (uint64_t)lua_tointeger(L, AT_LINE);
  g->until_ms = last ? 0 : time_mono_ms() + wait_ms + 2000;
  g->text = text;
  g->all = all;
  g->more = drawn >= 0 ? all : 0;                          /* at first, everything is new */
}

#define STEP_MS 250u                   /* no more than four pieces a second */
#define ASK_MS 500u                    /* how often stop() is asked */

static int progressed(lua_State *L, int status, lua_KContext ctx)
{
  script *s = script_of(L);
  viewer v;
  const proxy *p;
  uint64_t start = (uint64_t)lua_tointeger(L, AT_START), total = (uint64_t)lua_tointeger(L, AT_TIME), gone, wait;
  size_t width, now;
  int stopped = 0, last;
  (void)status;
  (void)ctx;
  lua_settop(L, AT_DRAWN);
  p = to_proxy(L, AT_WHO);
  if (p->kind == P_CHARACTER && !world_container(s->w, p->id)) { lua_pushboolean(L, 0); return 1; }     /* gone meanwhile */
  if (!lua_isnil(L, AT_STOP)) {
    lua_pushvalue(L, AT_STOP);
    lua_call(L, 0, 1);
    stopped = lua_toboolean(L, -1);
    lua_settop(L, AT_DRAWN);
    if (p->kind == P_CHARACTER && !world_container(s->w, p->id)) { lua_pushboolean(L, 0); return 1; }
  }
  view_for(L, AT_WHO, &v);
  gone = s->w->now_ms - start;
  last = stopped || gone >= total;
  width = (size_t)lua_tointeger(L, AT_WIDTH);
  now = gone >= total ? width : (size_t)(gone * width / total);
  wait = gone >= total ? 0 : (total * (now + 1) + width - 1) / width - gone;     /* until there is something new */
  if (wait < STEP_MS) wait = STEP_MS;
  if (wait > ASK_MS && !lua_isnil(L, AT_STOP)) wait = ASK_MS;
  if (gone < total && wait > total - gone) wait = total - gone;
  show_progress(L, &v, now, last, wait, stopped);
  lua_pushinteger(L, (lua_Integer)now);
  lua_replace(L, AT_DRAWN);
  if (last) { lua_pushboolean(L, !stopped); return 1; }
  need_wait(L);
  s->yielded = WAIT_TIME;
  s->wait_ms = wait;
  return lua_yieldk(L, 0, 0, progressed);
}

int term_progress(lua_State *L)
{
  static const char *const names[] = { "width", "color", "stop", NULL };
  script *s = script_of(L);
  viewer v;
  size_t n, width, room;
  const char *p;
  lua_Number sec;
  cell color;
  int stop;
  view_for(L, 1, &v);
  p = need_text(L, 2, &n);
  sec = luaL_checknumber(L, 3);
  if (!(sec >= 0 && sec <= 3600)) return luaL_argerror(L, 3, "must be 0 to 3600 seconds");
  check_opts(L, 4, names, "progress");
  need_wait(L);
  lua_settop(L, 4);
  luaL_checkstack(L, 30, NULL);
  width = opt_size(L, 4, "width", 20);
  color = opt_style(L, 4);
  lua_pushlstring(L, color.p, color.n);
  color.p = lua_tostring(L, -1);
  if (lua_istable(L, 4)) (void)lua_getfield(L, 4, "stop"); else lua_pushnil(L);
  stop = lua_gettop(L);
  if (!lua_isnil(L, stop)) need_option(L, lua_isfunction(L, stop), "stop", "a function that returns true to stop");
  /* The whole line must fit on the screen, or it could not grow. */
  room = v.caps.width > 6 ? v.caps.width - 4u : 2u;
  if (width > (n ? (room + 1) / 2 : room)) width = n ? (room + 1) / 2 : room;
  {
    line_reader l;
    lines_begin(&l, p, n);
    (void)lines_next(&l, scratch(L), v.caps.reader ? TEXT_WIDTH_MAX : room - width);
    push_buffer(L, &s->tmp);
  }
  lua_replace(L, AT_LABEL);
  lua_pushvalue(L, stop - 1);
  lua_replace(L, AT_COLOR);
  lua_pushvalue(L, stop);
  lua_replace(L, AT_STOP);
  lua_settop(L, AT_STOP);
  lua_pushinteger(L, (lua_Integer)s->w->now_ms);
  lua_pushinteger(L, (lua_Integer)(sec * 1000.0));
  lua_pushinteger(L, (lua_Integer)++s->lines);
  lua_pushinteger(L, (lua_Integer)width);
  lua_pushinteger(L, -1);
  return progressed(L, LUA_OK, 0);
}
