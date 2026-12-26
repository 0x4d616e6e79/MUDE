/* SPDX-License-Identifier: GPL-2.0-only */
#include "widgets.h"

#include <string.h>

static const char *const blocks[] = {
  " ", "\xe2\x96\x81", "\xe2\x96\x82", "\xe2\x96\x83", "\xe2\x96\x84", "\xe2\x96\x85", "\xe2\x96\x86", "\xe2\x96\x87", "\xe2\x96\x88"
};
#define FULL blocks[8]
#define SHADE "\xe2\x96\x91"

static cell of_z(const char *z) { cell c; c.p = z; c.n = strlen(z); return c; }

static size_t at_least(size_t v, size_t least) { return v < least ? least : v; }

void text_number(buffer *out, double v)
{
  if (v >= -1e15 && v <= 1e15 && !(v < (double)(long)v) && !(v > (double)(long)v)) buf_addf(out, "%ld", (long)v);
  else buf_addf(out, "%.*f", v > -1e15 && v < 1e15 ? 1 : 0, v);
}

static size_t number_width(double v)
{
  buffer b;
  size_t n;
  buf_init(&b, MEM_GENERAL, 0);
  text_number(&b, v);
  n = b.len;
  buf_free(&b);
  return n;
}

/* Bars --------------------------------------------------------------------- */

/* Between 0 and 1, whatever the numbers are. */
static double part_of(double value, double max)
{
  double part = max > 0 && value > 0 ? value / max : 0;
  if (!(part >= 0)) return 0;
  return part > 1 ? 1 : part;
}

/* Nearly dead is not dead, and nearly done is not done. */
static size_t share(double part, size_t of)
{
  size_t n = (size_t)(part * (double)of + 0.5);
  if (n == 0 && part > 0) return 1;
  return n == of && part < 1 && of > 0 ? of - 1 : n;
}

static cell color_at(const bar_opts *o, double part)
{
  size_t i = (size_t)(part * (double)o->color_count);
  if (o->color_count == 0) return o->spec;
  return o->colors[i < o->color_count ? i : o->color_count - 1];
}

static void add_filled(buffer *out, double part, const bar_opts *o, size_t width, cell spec)
{
  size_t full = share(part, width), i;
  int own = o->full.n > 0;
  if (!own) buf_add_c(out, '[');
  text_open(out, spec);
  for (i = 0; i < full; i++) if (own) text_escape(out, o->full.p, o->full.n); else buf_add_z(out, FULL);
  text_close(out, spec);
  buf_add_z(out, "{dim}");
  for (; i < width; i++) if (own) text_escape(out, o->rest.p, o->rest.n); else buf_add_z(out, SHADE);
  buf_add_z(out, own ? "{/}" : "{/}]");
}

/* What is said about it, after something else or alone. */
static void add_shown(buffer *out, double value, double max, int show, int after)
{
  if (show == SHOW_NONE) return;
  if (after) buf_add_c(out, ' ');
  if (show == SHOW_PERCENT) { buf_add_ul(out, (unsigned long)share(part_of(value, max), 100)); buf_add_c(out, '%'); return; }
  text_number(out, value);
  buf_add_c(out, '/');
  text_number(out, max);
}

void text_bar(buffer *out, double value, double max, const bar_opts *o)
{
  double part = part_of(value, max);
  buf_add(out, o->label.p, o->label.n);
  if (o->words) { add_shown(out, value, max, o->show == SHOW_NONE ? SHOW_PERCENT : o->show, o->label.n > 0); return; }
  if (o->label.n) buf_add_c(out, ' ');
  add_filled(out, part, o, o->width < 1 ? 1 : o->width > TEXT_WIDTH_MAX ? TEXT_WIDTH_MAX : o->width, color_at(o, part));
  add_shown(out, value, max, o->show, 1);
}

void text_bars(buffer *out, const bar_item *v, size_t count, const bar_opts *o, size_t screen)
{
  size_t names = 0, numbers = 0, i, glyph = o->full.n ? text_width(o->full.p, o->full.n) : 1, width, over;
  double most = 0;
  buffer one;
  buf_init(&one, out->area, 0);
  for (i = 0; i < count; i++) {
    size_t w = text_width(v[i].label.p, v[i].label.n);
    if (w > names) names = w;
    if (!v[i].has_max && v[i].value > most) most = v[i].value;
    buf_clear(&one);
    if (v[i].has_max) add_shown(&one, v[i].value, v[i].max, o->show, 1);
    else if (o->show != SHOW_NONE) { buf_add_c(&one, ' '); text_number(&one, v[i].value); }
    if (one.len > numbers) numbers = one.len;
  }
  /* The bars become shorter before the names do. */
  if (glyph < 1) glyph = 1;
  screen = at_least(screen, 10);
  over = names + (names > 0) + 2 + numbers;
  width = at_least(o->width, 1);
  if (over + width * glyph > screen) width = over + 5 * glyph < screen ? (screen - over) / glyph : width < 5 ? width : 5;
  over = numbers + 3 + width * glyph;
  if (names + over > screen) names = over + 3 < screen ? screen - over : names < 3 ? names : 3;
  for (i = 0; i < count && out->failed == ERR_OK; i++) {
    double max = v[i].has_max ? v[i].max : most, part = part_of(v[i].value, max);
    cell spec = v[i].spec.n ? v[i].spec : color_at(o, part);
    if (i) buf_add_c(out, '\n');
    if (o->words) {
      bar_opts w = *o;
      w.label = v[i].label;
      if (v[i].has_max) { text_bar(out, v[i].value, max, &w); continue; }
      if (w.label.n) { buf_add(out, w.label.p, w.label.n); buf_add_c(out, ' '); }
      text_number(out, v[i].value);
      continue;
    }
    if (names) {
      line_reader l;
      size_t have;
      buf_clear(&one);
      lines_begin(&l, v[i].label.p, v[i].label.n);
      have = lines_next(&l, &one, names);
      buf_add(out, one.data, one.len);
      buf_add_repeat(out, ' ', names - have + 1);
    }
    if (v[i].has_max) { add_filled(out, part, o, width, spec); add_shown(out, v[i].value, max, o->show, 1); continue; }
    {
      size_t full = share(part, width), k;
      text_open(out, spec);
      for (k = 0; k < full; k++) if (o->full.n) text_escape(out, o->full.p, o->full.n); else buf_add_z(out, FULL);
      text_close(out, spec);
      if (o->show == SHOW_NONE) continue;
      if (full) buf_add_c(out, ' ');
      text_number(out, v[i].value);
    }
  }
  if (out->failed == ERR_OK) out->failed = one.failed;
  buf_free(&one);
}

/* Charts ------------------------------------------------------------------- */

/* The mean of the values that belong to one column out of width. */
static double sample(const double *v, size_t n, size_t width, size_t i)
{
  size_t a = i * n / width, b = (i + 1) * n / width, k;
  double mean = 0;
  if (b <= a) b = a + 1;
  for (k = a; k < b; k++) mean += v[k] / (double)(b - a);
  return mean;
}

static size_t level(double v, double min, double max, size_t top)
{
  double f = max > min ? (v / 2 - min / 2) / (max / 2 - min / 2) : 0.5;     /* halved, so that nothing overflows */
  if (!(f > 0)) return 0;
  return f >= 1 ? top : (size_t)(f * (double)top + 0.5);
}

void text_spark(buffer *out, const double *v, size_t n, const chart_opts *o)
{
  size_t i, width = at_least(o->width, 1);
  text_open(out, o->spec);
  for (i = 0; i < width; i++) buf_add_z(out, blocks[1 + level(sample(v, n, width, i), o->min, o->max, 7)]);
  text_close(out, o->spec);
}

size_t graph_margin(double min, double max)
{
  size_t a = number_width(min), b = number_width(max);
  return (a > b ? a : b) + 2;
}

void text_graph(buffer *out, const double *v, size_t n, const chart_opts *o)
{
  size_t names = graph_margin(o->min, o->max) - 2, row, i;
  for (row = o->height; row-- > 0 && out->failed == ERR_OK;) {
    size_t spaces = 0, start;
    int named = row + 1 == o->height || row == 0, styled = 0;
    double name = row == 0 && o->height > 1 ? o->min : o->max;
    if (named) { buf_add_repeat(out, ' ', names - number_width(name)); text_number(out, name); }
    else buf_add_repeat(out, ' ', names);
    buf_add_z(out, named ? " \xe2\x94\xa4" : " \xe2\x94\x82");
    start = out->len;
    for (i = 0; i < o->width; i++) {
      size_t have = level(sample(v, n, o->width, i), o->min, o->max, o->height * 8);
      if (have <= row * 8) { spaces++; continue; }
      if (!styled) { buf_add_repeat(out, ' ', spaces); spaces = 0; text_open(out, o->spec); styled = 1; }
      buf_add_repeat(out, ' ', spaces);
      spaces = 0;
      buf_add_z(out, blocks[have - row * 8 > 8 ? 8 : have - row * 8]);
    }
    if (styled && out->len > start) text_close(out, o->spec);
    buf_add_c(out, '\n');
  }
  buf_add_repeat(out, ' ', names + 1);
  buf_add_z(out, "\xe2\x94\x94");
  text_repeat(out, "\xe2\x94\x80", o->width);
}

/* Grids -------------------------------------------------------------------- */

static int same_cell(cell a, cell b) { return a.n == b.n && (a.n == 0 || memcmp(a.p, b.p, a.n) == 0); }

static void add_named(buffer *out, cell name, size_t width)
{
  line_reader l;
  size_t have;
  lines_begin(&l, name.p, name.n);
  have = lines_next(&l, out, width);
  buf_add_repeat(out, ' ', width - have);
}

void text_grid(buffer *out, const tile *v, const grid_opts *o)
{
  size_t names = 0, r, c;
  for (r = 0; o->down && r < o->rows; r++) {
    size_t w = text_width(o->down[r].p, o->down[r].n);
    if (w > names) names = w;
  }
  if (o->across) {
    if (names) buf_add_repeat(out, ' ', names + 1);
    for (c = 0; c < o->cols; c++) add_named(out, o->across[c], o->columns);
    if (o->rows) buf_add_c(out, '\n');
  }
  for (r = 0; r < o->rows && out->failed == ERR_OK; r++) {
    const tile *row = v + r * o->cols;
    cell now = { "", 0 };
    size_t spaces = 0;
    if (r) buf_add_c(out, '\n');
    if (names) {
      size_t w = text_width(o->down[r].p, o->down[r].n);
      buf_add_repeat(out, ' ', names - w);
      add_named(out, o->down[r], w);
      buf_add_c(out, ' ');
    }
    for (c = 0; c < o->cols; c++) {
      size_t w = text_width(row[c].glyph.p, row[c].glyph.n);
      if (row[c].glyph.n == 0) { spaces += o->columns; continue; }
      if (!same_cell(now, row[c].color)) { text_close(out, now); buf_add_repeat(out, ' ', spaces); spaces = 0; text_open(out, row[c].color); now = row[c].color; }
      buf_add_repeat(out, ' ', spaces);
      text_escape(out, row[c].glyph.p, row[c].glyph.n);
      spaces = o->columns > w ? o->columns - w : 0;
    }
    text_close(out, now);
  }
}

/* Panels ------------------------------------------------------------------- */

static size_t lines_of(const buffer *b)
{
  size_t i, n = 1;
  for (i = 0; i < b->len; i++) n += b->data[i] == '\n';
  return n;
}

/* Without a border, a box is only as wide as its text. */
static size_t panel_width(const panel *v, const buffer *made)
{
  size_t w = text_width(made->data ? made->data : "", made->len);
  return v->box.border == BORDER_NONE && w < v->box.width ? v->box.width : w;
}

/* Those that stand beside each other, each with its box around it. */
static void add_shelf(buffer *out, const panel *v, size_t count, size_t gap, buffer *made)
{
  line_reader l[PANELS_MAX];
  size_t width[PANELS_MAX], i, high = 0, row;
  buffer one;
  for (i = 0; i < count; i++) { size_t n = lines_of(&made[i]); if (n > high) high = n; }
  for (i = 0; i < count; i++) {
    box_opts o = v[i].box;
    size_t have = lines_of(&made[i]), around = (o.border == BORDER_NONE ? 0u : 2u) + (o.border == BORDER_NONE && o.title.n ? 1u : 0u);
    if (have < high) {
      o.height = high - around;
      buf_clear(&made[i]);
      text_box(&made[i], v[i].text.p, v[i].text.n, &o);
    }
    if (made[i].failed != ERR_OK) { out->failed = made[i].failed; return; }
    lines_begin(&l[i], made[i].data ? made[i].data : "", made[i].len);
    width[i] = panel_width(&v[i], &made[i]);
  }
  buf_init(&one, out->area, 0);
  for (row = 0; row < high && out->failed == ERR_OK; row++) {
    size_t spaces = 0;
    if (row) buf_add_c(out, '\n');
    for (i = 0; i < count; i++) {
      size_t have = 0;
      buf_clear(&one);
      if (l[i].more) have = lines_next(&l[i], &one, width[i]);
      if (one.len) { buf_add_repeat(out, ' ', spaces); spaces = 0; buf_add(out, one.data, one.len); }
      spaces += width[i] - have + gap;
    }
  }
  if (out->failed == ERR_OK) out->failed = one.failed;
  buf_free(&one);
}

void text_panels(buffer *out, const panel *v, size_t count, size_t width, size_t gap)
{
  buffer made[PANELS_MAX];
  size_t i, from = 0, used = 0;
  if (count > PANELS_MAX) count = PANELS_MAX;
  for (i = 0; i < count; i++) {
    size_t w;
    buf_init(&made[i], out->area, 0);
    text_box(&made[i], v[i].text.p, v[i].text.n, &v[i].box);
    if (made[i].failed != ERR_OK && out->failed == ERR_OK) out->failed = made[i].failed;
    w = panel_width(&v[i], &made[i]);
    if (i > from && used + gap + w > width) {
      if (from) buf_add_c(out, '\n');
      add_shelf(out, v + from, i - from, gap, made + from);
      from = i;
      used = 0;
    }
    used += (i > from ? gap : 0) + w;
  }
  if (from) buf_add_c(out, '\n');
  if (count && out->failed == ERR_OK) add_shelf(out, v + from, count - from, gap, made + from);
  for (i = 0; i < count; i++) buf_free(&made[i]);
}

/* Trees and lists ---------------------------------------------------------- */

void text_tree(buffer *out, const tree_line *v, size_t count, size_t width, int words)
{
  static const char *const turn[2][2] = {
    { "\xe2\x94\x9c\xe2\x94\x80 ", "\xe2\x94\x94\xe2\x94\x80 " },         /* the first line of an item, */
    { "\xe2\x94\x82  ", "   " }                                           /* and what stands beside the next ones */
  };
  unsigned char last[TREE_DEPTH_MAX];
  size_t i;
  unsigned d;
  buffer w;
  buf_init(&w, out->area, 0);
  memset(last, 0, sizeof last);
  for (i = 0; i < count && out->failed == ERR_OK; i++) {
    unsigned depth = v[i].depth < TREE_DEPTH_MAX ? v[i].depth : TREE_DEPTH_MAX - 1;
    size_t before = (words ? 2u : 3u) * (depth + (words ? 0u : 1u));
    line_reader l;
    int first = 1;
    last[depth] = v[i].last;
    buf_clear(&w);
    text_wrap(&w, v[i].text.p, v[i].text.n, width > before + 5 ? width - before : 5, 0);
    if (w.failed != ERR_OK) { out->failed = w.failed; break; }
    for (lines_begin(&l, w.data ? w.data : "", w.len); l.more && out->failed == ERR_OK; first = 0) {
      if (i || !first) buf_add_c(out, '\n');
      if (words) buf_add_repeat(out, ' ', before);
      else {
        buf_add_z(out, "{dim}");
        for (d = 0; d < depth; d++) buf_add_z(out, turn[1][last[d] != 0]);
        buf_add_z(out, turn[!first][last[depth] != 0]);
        buf_add_z(out, "{/}");
      }
      (void)lines_next(&l, out, TEXT_WIDTH_MAX);
    }
  }
  buf_free(&w);
}

void text_checklist(buffer *out, const check_line *v, size_t count, size_t width, int words)
{
  size_t i;
  for (i = 0; i < count && out->failed == ERR_OK; i++) {
    cell mark = of_z(words ? v[i].done ? "Done: " : "Open: " : v[i].done ? "[{green}x{/}] " : "[ ] ");
    size_t col = words ? 6 : 4;
    if (i) buf_add_c(out, '\n');
    buf_add(out, mark.p, mark.n);
    (void)text_wrap_from(out, v[i].text.p, v[i].text.n, at_least(width, col + 4), words ? 0 : col, col);
  }
}
