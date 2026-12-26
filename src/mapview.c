/* SPDX-License-Identifier: GPL-2.0-only */
#include "mapview.h"

#include <string.h>


enum { LAYER_EMPTY, LAYER_TERRAIN, LAYER_ITEM, LAYER_CREATURE, LAYER_PLAYER, LAYER_MARK };

/* The topmost thing in a location. Text belongs to the world, or to a mark. */
typedef struct face {
  uint8_t layer, wide, wall;
  cell glyph, color;
} face;

static const str *text_of(const value *v) { return v && v->kind == VAL_STR ? v->as.s : NULL; }

/* A text value that is one character which can stand in a location. */
static int take_glyph(const value *v, unsigned widest, face *f)
{
  const str *s = text_of(v);
  unsigned width = s ? text_glyph(s->data, s->len) : 0;
  if (width == 0 || width > widest) return 0;
  f->glyph.p = s->data;
  f->glyph.n = s->len;
  f->wide = width == 2;
  return 1;
}

static int take(const value *glyph, const value *wide, const value *color, int utf8, uint8_t layer, face *f)
{
  face g;
  memset(&g, 0, sizeof g);
  if (!(utf8 && take_glyph(wide, 2, &g)) && !take_glyph(glyph, 1, &g)) return 0;
  g.layer = layer;
  if (text_of(color)) { g.color.p = text_of(color)->data; g.color.n = text_of(color)->len; }
  *f = g;
  return 1;
}

#define GET(from, what, name) from((what), (name), sizeof(name) - 1)

static int is_creature(const ref *r) { return r->owns && r->owns->kind == CONT_CHARACTER; }

static const pc *next_pc(const chunk *c, const location *at, const pc *after)
{
  const pc *p = after ? after->next : c->pcs;
  while (p && !location_same(&p->at, at)) p = p->next;
  return p;
}

static err look_at(world *w, const location *at, uint64_t self, int utf8, face *f)
{
  static const value none = { VAL_NIL, { 0 } };
  static const char me[] = "@";
  chunk *c;
  const container *in;
  const ref *r;
  view v;
  const pc *p;
  err e = chunk_get(w, at, &c);
  memset(f, 0, sizeof *f);
  if (e != ERR_OK) return e;
  if ((p = next_pc(c, at, NULL)) != NULL) {
    for (; p && p->by_id.id != self; p = next_pc(c, at, p)) {}
    f->layer = LAYER_PLAYER;
    f->glyph.p = me;
    f->glyph.n = 1;
    f->wall = p != NULL;                                  /* borrowed: this is the viewer */
    return ERR_OK;
  }
  in = c->at[chunk_index(at)];
  for (r = in ? in->first : NULL; r; r = r->next) {
    uint8_t layer = is_creature(r) ? LAYER_CREATURE : LAYER_ITEM;
    if (layer <= f->layer) continue;
    (void)take(GET(ref_get, r, "glyph"), GET(ref_get, r, "glyph_wide"), GET(ref_get, r, "color"), utf8, layer, f);
  }
  if (f->layer != LAYER_EMPTY) return ERR_OK;
  e = world_view(w, location_id(ID_TERRAIN, at), &v);
  if (e == ERR_NOT_FOUND) return ERR_OK;                  /* no terrain at all */
  if (e != ERR_OK) return e;
  if (!take(GET(view_get, &v, "glyph"), GET(view_get, &v, "glyph_wide"), GET(view_get, &v, "color"), utf8, LAYER_TERRAIN, f)) return ERR_OK;
  f->wall = (uint8_t)value_truth(GET(view_get, &v, "blocks_move") ? GET(view_get, &v, "blocks_move") : &none);
  return ERR_OK;
}

static cell style_of(const face *f)
{
  static const char yours[] = "bold bright_white", others[] = "bright_cyan";
  style_change st;
  cell c = f->color;
  if (f->layer == LAYER_PLAYER) { c.p = f->wall ? yours : others; c.n = strlen(c.p); }
  else if (c.n && !style_parse(c.p, c.n, &st)) c.n = 0;
  return c;
}

/* Two columns for each location, or rooms would look half as wide as they are;
 * one on a small map. */
static void draw_row(buffer *out, const face *row, size_t locs, size_t columns)
{
  cell now = { "", 0 };
  size_t i, spaces = 0;
  for (i = 0; i < locs; i++) {
    const face *f = &row[i];
    cell want;
    if (f->layer == LAYER_EMPTY) { spaces += columns; continue; }
    want = style_of(f);
    if (spaces > 1 || want.n != now.n || (now.n && memcmp(want.p, now.p, now.n) != 0)) {
      text_close(out, now);
      buf_add_repeat(out, ' ', spaces);
      text_open(out, want);
      now = want;
    } else buf_add_repeat(out, ' ', spaces);
    spaces = 0;
    text_escape(out, f->glyph.p, f->glyph.n);
    if (f->wide || columns == 1) continue;
    if (f->wall && f->layer == LAYER_TERRAIN && i + 1 < locs && row[i + 1].wall && row[i + 1].layer == LAYER_TERRAIN)
      text_escape(out, f->glyph.p, f->glyph.n);           /* a wall without gaps */
    else spaces = 1;
  }
  text_close(out, now);
}

/* A color for a location that has none of its own, or only a background. */
static int32_t pixel(const face *f)
{
  static const int32_t plain[] = { COLOR_NONE, 0x1606060, 0x1c0c0c0, 0x1ffff60, 0x1ffffff, 0x1ff4040 };
  style_change st;
  cell c = style_of(f);
  if (f->layer == LAYER_EMPTY) return COLOR_NONE;
  if (c.n && style_parse(c.p, c.n, &st)) {
    if (st.has_fg) return st.fg;
    if (st.has_bg) return st.bg;
  }
  return plain[f->layer];
}

static void add_color(buffer *out, const char *before, int32_t c)
{
  buf_add_z(out, before);
  if (c & COLOR_RGB) buf_addf(out, "#%06x", (unsigned)c & 0xffffffu);
  else buf_addf(out, "%d", (int)c);
}

/* Two rows at once, as the upper and the lower half of a line. */
static void draw_halves(buffer *out, const face *top, const face *bottom, size_t locs)
{
  size_t i, spaces = 0;
  int32_t a = COLOR_NONE, b = COLOR_NONE;
  for (i = 0; i < locs; i++) {
    int32_t up = pixel(&top[i]), low = bottom ? pixel(&bottom[i]) : COLOR_NONE;
    if (up == COLOR_NONE && low == COLOR_NONE) { spaces++; continue; }
    if (spaces || up != a || low != b) {
      if (a != COLOR_NONE || b != COLOR_NONE) buf_add_z(out, "{/}");
      buf_add_repeat(out, ' ', spaces);
      spaces = 0;
      add_color(out, "{", up == COLOR_NONE ? low : up);
      if (up != COLOR_NONE && low != COLOR_NONE) add_color(out, " on_", low);
      buf_add_c(out, '}');
      a = up;
      b = low;
    }
    buf_add_z(out, up == COLOR_NONE ? "\xe2\x96\x84" : "\xe2\x96\x80");
  }
  if (a != COLOR_NONE || b != COLOR_NONE) buf_add_z(out, "{/}");
}

unsigned map_fits(const term_caps *caps, const map_opts *o, int framed)
{
  unsigned width = caps->width, height = caps->height > 8 ? caps->height - 6u : 3u, least;
  if (framed) { width = width > 4 ? width - 4 : 1; height = height > 4 ? height - 2 : 3; }
  if (!o->narrow) width /= 2u;
  if (o->pixels) height *= 2u;
  least = width < height ? width : height;
  return least < 3 ? 1 : (least - 1) / 2;
}

/* The locations to show, seen or not. */
static err shown_locations(world *w, const map_opts *o, seen_list *locs)
{
  int32_t r = (int32_t)o->radius, x, y;
  err e = ERR_OK;
  if (!o->all && !o->only) return sight_locations(w, &o->at, o->radius, DIR_ALL, locs);
  for (y = -r; y <= r; y++) for (x = -r; x <= r && e == ERR_OK; x++) {
    location at = o->at;
    if (o->only && !o->only[(size_t)(y + r) * (2u * (size_t)r + 1) + (size_t)(x + r)]) continue;
    at.x += x;
    at.y += y;
    if (location_valid(&at)) e = seen_add(locs, &at, location_distance(&o->at, &at));
    if (world_tired(w, 100)) e = ERR_TIMEOUT;
  }
  return e;
}

/* Where a mark goes, or 0 if it is not on this map. */
static int mark_at(const map_opts *o, const map_mark *m, size_t *x, size_t *y)
{
  int32_t r = (int32_t)o->radius, dx = m->at.x - o->at.x, dy = m->at.y - o->at.y, far = dx < 0 ? -dx : dx;
  if (m->at.z != o->at.z) return 0;
  if (dy > far || -dy > far) far = dy < 0 ? -dy : dy;
  if (far > r) {
    if (!m->edge) return 0;
    dx = (int32_t)((double)dx * r / far + (dx < 0 ? -0.5 : 0.5));
    dy = (int32_t)((double)dy * r / far + (dy < 0 ? -0.5 : 0.5));
  }
  *x = (size_t)(dx + r);
  *y = (size_t)(dy + r);
  return 1;
}

err map_draw(world *w, const map_opts *o, int utf8, buffer *out)
{
  seen_list locs;
  face *grid;
  size_t side = 2u * (size_t)o->radius + 1, i, x, y, top = side, bottom = 0;
  int32_t r = (int32_t)o->radius;
  err e;
  memset(&locs, 0, sizeof locs);
  grid = mem_zalloc(MEM_GENERAL, side * side * sizeof *grid);
  if (!grid) return ERR_NOMEM;
  e = shown_locations(w, o, &locs);
  for (i = 0; e == ERR_OK && i < locs.count; i++) {
    const location *p = &locs.v[i].at;
    x = (size_t)(p->x - o->at.x + r);
    y = (size_t)(p->y - o->at.y + r);
    if (p->z == o->at.z && x < side && y < side) e = look_at(w, p, o->self, utf8 && !o->narrow, &grid[y * side + x]);
  }
  for (i = 0; e == ERR_OK && i < o->mark_count; i++) {
    const map_mark *m = &o->marks[i];
    face *f;
    if (!mark_at(o, m, &x, &y)) continue;
    f = &grid[y * side + x];
    f->layer = LAYER_MARK;
    f->wall = 0;
    f->wide = 0;
    f->glyph = m->glyph;
    f->color = m->color;
  }
  for (i = 0; i < side * side; i++) {
    if (grid[i].layer == LAYER_EMPTY) continue;
    if (i / side < top) top = i / side;
    bottom = i / side;
  }
  /* Nothing changes while the faces are in use, so they may point into the world. */
  for (i = top; e == ERR_OK && i <= bottom && i < side; i++) {
    if (i > top) buf_add_c(out, '\n');
    if (!o->pixels) { draw_row(out, grid + i * side, side, o->narrow ? 1 : 2); continue; }
    draw_halves(out, grid + i * side, i < bottom ? grid + (i + 1) * side : NULL, side);
    i++;
  }
  seen_free(&locs);
  mem_free(grid);
  return e == ERR_OK ? buf_err(out) : e;
}

/* In words ----------------------------------------------------------------- */

#define THINGS_MAX 24

typedef struct sentence { buffer text; size_t end[THINGS_MAX]; size_t count; const location *from; } sentence;

/* A list of what was added to it. */
static void end_sentence(const sentence *s, const char *before, buffer *out)
{
  cell items[THINGS_MAX];
  size_t i;
  if (s->count == 0) return;
  for (i = 0; i < s->count; i++) {
    size_t from = i ? s->end[i - 1] : 0;
    items[i].p = s->text.data + from;
    items[i].n = s->end[i] - from;
  }
  buf_add_z(out, before);
  text_list(out, items, s->count);
  buf_add_c(out, '.');
}

/* "a goblin 4 east", "Bob here" */
static void add_thing(sentence *s, const char *p, size_t n, uint64_t many, int proper, const location *at)
{
  unsigned far = location_distance(s->from, at);
  if (s->count == THINGS_MAX) return;
  if (proper) buf_add(&s->text, p, n);
  else if (many > 1) { buf_add_ul(&s->text, many); buf_add_c(&s->text, ' '); text_plural(&s->text, p, n); }
  else text_article(&s->text, p, n);
  if (far == 0) buf_add_z(&s->text, " here");
  else { buf_add_c(&s->text, ' '); buf_add_ul(&s->text, far); buf_add_c(&s->text, ' '); buf_add_z(&s->text, dir_name(location_direction(s->from, at))); }
  s->end[s->count++] = s->text.len;
}

static err describe_location(world *w, const location *at, uint64_t self, sentence *s)
{
  chunk *c;
  const container *in;
  const ref *r;
  const pc *p;
  face f;
  err e = chunk_get(w, at, &c);
  if (e != ERR_OK) return e;
  for (p = next_pc(c, at, NULL); p; p = next_pc(c, at, p)) if (p->by_id.id != self) add_thing(s, p->name->data, p->name->len, 1, 1, at);
  in = c->at[chunk_index(at)];
  for (r = in ? in->first : NULL; r; r = r->next) {
    const str *name = text_of(GET(ref_get, r, "name"));
    /* What has no glyph is not meant to be seen. */
    if (r->owns && r->owns->by_id.id == self) continue;
    if (name && take(GET(ref_get, r, "glyph"), NULL, NULL, 0, LAYER_ITEM, &f)) add_thing(s, name->data, name->len, r->count, 0, at);
  }
  return buf_err(&s->text);
}

err map_describe(world *w, const map_opts *o, buffer *out)
{
  seen_list locs;
  sentence s, marked;
  size_t i;
  unsigned d;
  int dir, any = 0;
  err e;
  memset(&locs, 0, sizeof locs);
  memset(&s, 0, sizeof s);
  buf_init(&s.text, MEM_GENERAL, 0);
  s.from = &o->at;
  marked = s;
  e = shown_locations(w, o, &locs);
  for (d = 0; d <= 2 * o->radius && e == ERR_OK; d++)     /* the nearest first; a corner is farther than the radius */
    for (i = 0; i < locs.count && e == ERR_OK; i++) if (locs.v[i].distance == d) e = describe_location(w, &locs.v[i].at, o->self, &s);
  for (i = 0; i < o->mark_count && e == ERR_OK; i++) {
    const map_mark *m = &o->marks[i];
    size_t x, y;
    if (m->name.n && mark_at(o, m, &x, &y)) add_thing(&marked, m->name.p, m->name.n, 1, 1, &m->at);
  }
  if (e == ERR_OK && marked.text.failed != ERR_OK) e = marked.text.failed;
  if (e == ERR_OK) {
    if (s.count) end_sentence(&s, "Nearby: ", out);
    else buf_add_z(out, "There is nothing of note nearby.");
    end_sentence(&marked, " Marked: ", out);
  }
  for (dir = 0; dir < DIR_COUNT && e == ERR_OK; dir++) {
    location to;
    int ok;
    e = step_allowed(w, &o->at, dir, &to, &ok);
    if (e != ERR_OK || !ok) continue;
    buf_add_z(out, any ? ", " : " Ways: ");
    buf_add_z(out, dir_name(dir));
    any = 1;
  }
  if (any) buf_add_c(out, '.');
  seen_free(&locs);
  buf_free(&s.text);
  buf_free(&marked.text);
  return e == ERR_OK ? buf_err(out) : e;
}
