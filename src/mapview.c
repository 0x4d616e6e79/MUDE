/* SPDX-License-Identifier: GPL-2.0-only */
#include "mapview.h"

#include <string.h>

#include "textfmt.h"
#include "utf8.h"

enum { LAYER_EMPTY, LAYER_TERRAIN, LAYER_ITEM, LAYER_CREATURE, LAYER_PLAYER };

/* The topmost thing in a cell. Text belongs to the world. */
typedef struct face {
  uint8_t layer, wide, wall;
  const char *glyph;
  uint8_t len;
  const str *color;
} face;

static const str *text_of(const value *v) { return v && v->kind == VAL_STR ? v->as.s : NULL; }

/* A text value that is one character which can stand in a cell. */
static int take_glyph(const value *v, unsigned widest, face *f)
{
  const str *s = text_of(v);
  uint32_t cp;
  int valid;
  size_t n;
  unsigned width;
  if (!s || s->len == 0) return 0;
  n = utf8_next(s->data, s->len, &cp, &valid);
  width = utf8_width(cp);
  if (n != s->len || !valid || cp < 32 || cp == 127 || width == 0 || width > widest) return 0;
  f->glyph = s->data;
  f->len = (uint8_t)n;
  f->wide = width == 2;
  return 1;
}

static int take(const value *glyph, const value *wide, const value *color, int utf8, uint8_t layer, face *f)
{
  face g;
  memset(&g, 0, sizeof g);
  if (!(utf8 && take_glyph(wide, 2, &g)) && !take_glyph(glyph, 1, &g)) return 0;
  g.layer = layer;
  g.color = text_of(color);
  *f = g;
  return 1;
}

#define GET(from, what, name) from((what), (name), sizeof(name) - 1)

static int is_creature(const ref *r) { return r->owns && r->owns->kind == CONT_CHARACTER; }

static const pc *next_pc(const chunk *c, const cellpos *at, const pc *after)
{
  const pc *p = after ? after->next : c->pcs;
  while (p && !cell_same(&p->at, at)) p = p->next;
  return p;
}

static err look_at(world *w, const cellpos *at, uint64_t self, int utf8, face *f)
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
    f->glyph = me;
    f->len = 1;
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
  e = world_view(w, cell_id(ID_TERRAIN, at), &v);
  if (e == ERR_NOT_FOUND) return ERR_OK;                  /* no terrain at all */
  if (e != ERR_OK) return e;
  if (!take(GET(view_get, &v, "glyph"), GET(view_get, &v, "glyph_wide"), GET(view_get, &v, "color"), utf8, LAYER_TERRAIN, f)) return ERR_OK;
  f->wall = (uint8_t)value_truth(GET(view_get, &v, "blocks_move") ? GET(view_get, &v, "blocks_move") : &none);
  return ERR_OK;
}

static void put_style(buffer *out, const face *f, const str **now, int *styled)
{
  static const char yours[] = "{bold bright_white}", others[] = "{bright_cyan}";
  const str *want = f->layer == LAYER_PLAYER ? NULL : f->color;
  style_change st;
  if (want && !style_parse(want->data, want->len, &st)) want = NULL;
  if (f->layer != LAYER_PLAYER && *styled && *now && want && str_is(*now, want->data, want->len)) return;
  if (*styled) buf_add_z(out, "{/}");
  *styled = 0;
  *now = NULL;
  if (f->layer == LAYER_PLAYER) { buf_add_z(out, f->wall ? yours : others); *styled = 1; return; }
  if (!want) return;
  buf_add_c(out, '{');
  buf_add(out, want->data, want->len);
  buf_add_c(out, '}');
  *now = want;
  *styled = 1;
}

/* Two columns for each cell, or rooms would look half as wide as they are. */
static void draw_row(buffer *out, const face *row, size_t cells)
{
  const str *now = NULL;
  int styled = 0;
  size_t i, spaces = 0;
  for (i = 0; i < cells; i++) {
    const face *f = &row[i];
    if (f->layer == LAYER_EMPTY) { spaces += 2; continue; }
    if (spaces) { if (styled) { buf_add_z(out, "{/}"); styled = 0; now = NULL; } buf_add_repeat(out, ' ', spaces); spaces = 0; }
    put_style(out, f, &now, &styled);
    text_escape(out, f->glyph, f->len);
    if (f->wide) continue;
    if (f->wall && f->layer == LAYER_TERRAIN && i + 1 < cells && row[i + 1].wall && row[i + 1].layer == LAYER_TERRAIN)
      text_escape(out, f->glyph, f->len);                 /* a wall without gaps */
    else spaces = 1;
  }
  if (styled) buf_add_z(out, "{/}");
}

unsigned map_fits(const term_caps *caps)
{
  unsigned across = caps->width / 2u, down = caps->height > 8 ? caps->height - 6u : 3u;
  unsigned least = across < down ? across : down;
  return least < 3 ? 1 : (least - 1) / 2;
}

err map_draw(world *w, const cellpos *at, uint64_t self, unsigned radius, const term_caps *caps, buffer *out)
{
  seen_list cells;
  face *grid;
  size_t side, i, top, bottom;
  err e;
  if (radius > map_fits(caps)) radius = map_fits(caps);
  side = 2u * (size_t)radius + 1;
  memset(&cells, 0, sizeof cells);
  grid = mem_zalloc(MEM_GENERAL, side * side * sizeof *grid);
  if (!grid) return ERR_NOMEM;
  e = sight_cells(w, at, radius, DIR_ALL, &cells);
  top = side;
  bottom = 0;
  for (i = 0; e == ERR_OK && i < cells.count; i++) {
    const cellpos *p = &cells.v[i].at;
    size_t x = (size_t)(p->x - at->x + (int32_t)radius), y = (size_t)(p->y - at->y + (int32_t)radius);
    if (p->z != at->z || x >= side || y >= side) continue;
    e = look_at(w, p, self, caps->utf8, &grid[y * side + x]);
    if (grid[y * side + x].layer == LAYER_EMPTY) continue;
    if (y < top) top = y;
    if (y > bottom) bottom = y;
  }
  /* Nothing changes while the faces are in use, so they may point into the world. */
  for (i = top; e == ERR_OK && i <= bottom && i < side; i++) {
    if (i > top) buf_add_c(out, '\n');
    draw_row(out, grid + i * side, side);
  }
  seen_free(&cells);
  mem_free(grid);
  return e == ERR_OK ? buf_err(out) : e;
}

/* In words ----------------------------------------------------------------- */

#define THINGS_MAX 24

typedef struct sentence { buffer text; size_t end[THINGS_MAX]; size_t count; const cellpos *from; } sentence;

/* "a goblin 4 east", "Bob here" */
static void add_thing(sentence *s, const char *p, size_t n, uint64_t many, int proper, const cellpos *at)
{
  unsigned far = cell_distance(s->from, at);
  if (s->count == THINGS_MAX) return;
  if (proper) buf_add(&s->text, p, n);
  else if (many > 1) { buf_add_ul(&s->text, many); buf_add_c(&s->text, ' '); text_plural(&s->text, p, n); }
  else text_article(&s->text, p, n);
  if (far == 0) buf_add_z(&s->text, " here");
  else { buf_add_c(&s->text, ' '); buf_add_ul(&s->text, far); buf_add_c(&s->text, ' '); buf_add_z(&s->text, dir_name(cell_direction(s->from, at))); }
  s->end[s->count++] = s->text.len;
}

static err describe_cell(world *w, const cellpos *at, uint64_t self, sentence *s)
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

err map_describe(world *w, const cellpos *at, uint64_t self, unsigned radius, buffer *out)
{
  seen_list cells;
  sentence s;
  cell items[THINGS_MAX];
  size_t i;
  unsigned d;
  int dir, any = 0;
  err e;
  memset(&cells, 0, sizeof cells);
  memset(&s, 0, sizeof s);
  buf_init(&s.text, MEM_GENERAL, 0);
  s.from = at;
  e = sight_cells(w, at, radius, DIR_ALL, &cells);
  for (d = 0; d <= radius && e == ERR_OK; d++)            /* the nearest first */
    for (i = 0; i < cells.count && e == ERR_OK; i++) if (cells.v[i].distance == d) e = describe_cell(w, &cells.v[i].at, self, &s);
  for (i = 0; i < s.count; i++) {
    size_t from = i ? s.end[i - 1] : 0;
    items[i].p = s.text.data + from;
    items[i].n = s.end[i] - from;
  }
  if (e == ERR_OK) {
    if (s.count) { buf_add_z(out, "Nearby: "); text_list(out, items, s.count); buf_add_c(out, '.'); }
    else buf_add_z(out, "There is nothing of note nearby.");
  }
  for (dir = 0; dir < DIR_COUNT && e == ERR_OK; dir++) {
    cellpos to;
    int ok;
    e = step_allowed(w, at, dir, &to, &ok);
    if (e != ERR_OK || !ok) continue;
    buf_add_z(out, any ? ", " : " Ways: ");
    buf_add_z(out, dir_name(dir));
    any = 1;
  }
  if (any) buf_add_c(out, '.');
  seen_free(&cells);
  buf_free(&s.text);
  return e == ERR_OK ? buf_err(out) : e;
}
