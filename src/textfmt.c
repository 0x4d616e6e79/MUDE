/* SPDX-License-Identifier: GPL-2.0-only */
#include "textfmt.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "utf8.h"

/* Styled runs -------------------------------------------------------------- */

/*
 * Copies text so that every styled run is closed where it ends: {red}..{/}.
 * A line cut out of the middle of a text then keeps its look and never
 * changes the look of what is put after it.
 */
typedef struct runs { buffer *out; style shown; } runs;

static void add_color_name(buffer *out, int32_t color, const char *before)
{
  if (color == COLOR_NONE) return;
  buf_add_z(out, before);
  if (color & COLOR_RGB) buf_addf(out, "#%06x", (unsigned)color & 0xffffffu);
  else buf_addf(out, "%d", (int)color);
}

static void runs_set(runs *r, const style *s)
{
  static const char *const names[] = { "bold", "dim", "italic", "underline", "blink", "reverse", "strike" };
  style plain = style_plain();
  size_t start, i;
  if (style_equal(&r->shown, s)) return;
  if (!style_equal(&r->shown, &plain)) buf_add_z(r->out, "{/}");
  r->shown = *s;
  if (style_equal(s, &plain)) return;
  buf_add_c(r->out, '{');
  start = r->out->len;
  for (i = 0; i < ARRAY_LEN(names); i++) {
    if (!(s->attrs & (1u << i))) continue;
    if (r->out->len > start) buf_add_c(r->out, ' ');
    buf_add_z(r->out, names[i]);
  }
  add_color_name(r->out, s->fg, r->out->len > start ? " " : "");
  add_color_name(r->out, s->bg, r->out->len > start ? " on_" : "on_");
  buf_add_c(r->out, '}');
}

static void runs_begin(runs *r, buffer *out) { r->out = out; r->shown = style_plain(); }
static void runs_end(runs *r) { style plain = style_plain(); runs_set(r, &plain); }

static void runs_char(runs *r, uint32_t cp)
{
  char u[4];
  if (cp == '{') buf_add(r->out, "{{", 2);
  else buf_add(r->out, u, utf8_put(cp, u));
}

void lines_begin(line_reader *l, const char *p, size_t n)
{
  if (n > 0 && p[n - 1] == '\n') n--;     /* a final newline ends a line, not starts one */
  l->p = p;
  l->n = n;
  l->more = 1;
  style_begin(&l->st);
}

size_t lines_next(line_reader *l, buffer *out, size_t width)
{
  runs r;
  size_t col = 0;
  mk_token t;
  runs_begin(&r, out);
  while (l->n > 0) {
    mk_next(l->p, l->n, &t);
    l->p += t.bytes;
    l->n -= t.bytes;
    if (t.kind == MK_NEWLINE) { runs_end(&r); return col; }
    if (t.kind != MK_CHAR) { style_feed(&l->st, &t); continue; }
    if (col + t.width > width) continue;
    runs_set(&r, &l->st.now);
    runs_char(&r, t.cp);
    col += t.width;
  }
  runs_end(&r);
  l->more = 0;
  return col;
}

/* Simple layout ------------------------------------------------------------ */

unsigned text_glyph(const char *p, size_t n)
{
  uint32_t cp;
  int valid;
  if (n == 0 || utf8_next(p, n, &cp, &valid) != n || !valid || cp < 32 || cp == 127) return 0;
  return utf8_width(cp);
}

static size_t clamp_width(size_t w) { return w < 1 ? 1 : w > TEXT_WIDTH_MAX ? TEXT_WIDTH_MAX : w; }

/* A lone brace is written as two, so that it cannot join what follows it. */
static void add_token(buffer *out, const char *p, const mk_token *t)
{
  if (t->kind == MK_CHAR && t->cp == '{') buf_add(out, "{{", 2);
  else buf_add(out, p, t->bytes);
}

size_t text_wrap_from(buffer *out, const char *p, size_t n, size_t width, size_t indent, size_t col)
{
  mk_token t;
  width = clamp_width(width);
  if (indent + 2 > width) indent = 0;       /* a wide character must fit beside it */
  while (n > 0 && out->failed == ERR_OK) {
    const char *q = p;
    size_t left = n, spaces = 0, word = 0, word_len;
    /* A run of spaces, then a word: everything up to the next space. */
    while (left > 0 && *q == ' ') { q++; left--; spaces++; }
    p = q;
    n = left;
    while (left > 0) {
      mk_next(q, left, &t);
      if (t.kind == MK_NEWLINE || (t.kind == MK_CHAR && *q == ' ')) break;
      if (t.kind == MK_CHAR) word += t.width;
      q += t.bytes;
      left -= t.bytes;
    }
    word_len = (size_t)(q - p);
    if (word > 0 && col > 0 && col + spaces + word > width) {
      buf_add_c(out, '\n');
      buf_add_repeat(out, ' ', indent);
      col = indent;
    } else if (word > 0 || word_len > 0) {
      size_t room = width > col ? width - col : 0;
      if (spaces > room) spaces = room;
      buf_add_repeat(out, ' ', spaces);
      col += spaces;
    }                                       /* spaces before a line end are dropped */
    {
      size_t at = 0;
      while (at < word_len) {
        mk_next(p + at, word_len - at, &t);
        if (t.kind == MK_CHAR) {            /* breaks only a word longer than a line */
          if (col > 0 && col + t.width > width) {
            buf_add_c(out, '\n');
            buf_add_repeat(out, ' ', indent);
            col = indent;
          }
          col += t.width;
        }
        add_token(out, p + at, &t);
        at += t.bytes;
      }
    }
    p = q;
    n = left;
    if (n > 0 && *p == '\n') { buf_add_c(out, '\n'); p++; n--; col = 0; }
  }
  return col;
}

void text_wrap(buffer *out, const char *p, size_t n, size_t width, size_t indent)
{
  (void)text_wrap_from(out, p, n, width, indent, 0);
}

static void add_padded(buffer *out, const char *p, size_t n, size_t have, size_t width, int align)
{
  size_t gap = width > have ? width - have : 0, before = 0;
  if (align == ALIGN_RIGHT) before = gap;
  else if (align == ALIGN_CENTER) before = gap / 2;
  buf_add_repeat(out, ' ', before);
  buf_add(out, p, n);
  buf_add_repeat(out, ' ', gap - before);
}

void text_pad(buffer *out, const char *p, size_t n, size_t width, int align)
{
  if (width > TEXT_WIDTH_MAX) width = TEXT_WIDTH_MAX;
  for (;;) {
    const char *end = n ? memchr(p, '\n', n) : NULL;
    size_t len = end ? (size_t)(end - p) : n;
    add_padded(out, p, len, text_width(p, len), width, align);
    if (!end) return;
    buf_add_c(out, '\n');
    p = end + 1;
    n -= len + 1;
  }
}

void text_cut(buffer *out, const char *p, size_t n, size_t width)
{
  line_reader l;
  if (text_width(p, n) <= width) { buf_add(out, p, n); return; }
  lines_begin(&l, p, n);
  if (width == 0) return;
  (void)lines_next(&l, out, width - 1);
  buf_add_z(out, "\xe2\x80\xa6");
}

static int spec_ok(cell spec)
{
  style_change c;
  return spec.n > 0 && spec.n < 80 && style_parse(spec.p, spec.n, &c);
}

void text_styled(buffer *out, const char *p, size_t n, cell spec)
{
  int ok = spec_ok(spec);
  size_t braces = 0;
  if (ok) { buf_add_c(out, '{'); buf_add(out, spec.p, spec.n); buf_add_c(out, '}'); }
  buf_add(out, p, n);
  if (!ok) return;
  while (n > 0 && p[n - 1] == '{') { n--; braces++; }
  if (braces % 2) buf_add_c(out, '{');        /* as in add_token */
  buf_add_z(out, "{/}");
}

void text_gradient(buffer *out, const char *p, size_t n, int32_t from, int32_t to)
{
  unsigned a[3], b[3];
  size_t count = 0, i = 0, left = n;
  const char *q = p;
  runs r;
  style_state st;
  mk_token t;
  color_to_rgb(from, &a[0], &a[1], &a[2]);
  color_to_rgb(to, &b[0], &b[1], &b[2]);
  while (left > 0) {
    mk_next(q, left, &t);
    if (t.kind == MK_CHAR) count++;
    q += t.bytes;
    left -= t.bytes;
  }
  runs_begin(&r, out);
  style_begin(&st);
  while (n > 0 && out->failed == ERR_OK) {
    mk_next(p, n, &t);
    if (t.kind == MK_NEWLINE) { runs_end(&r); buf_add_c(out, '\n'); }
    else if (t.kind != MK_CHAR) style_feed(&st, &t);
    else {
      style s = st.now;
      int32_t c = 0;
      unsigned k;
      for (k = 0; k < 3; k++) {
        double f = count > 1 ? (double)i / (double)(count - 1) : 0;
        double v = (double)a[k] + ((double)b[k] - (double)a[k]) * f;
        c = c * 256 + (int32_t)(v + 0.5);
      }
      s.fg = COLOR_RGB | c;
      if (t.cp != ' ' || s.bg != COLOR_NONE) runs_set(&r, &s);
      runs_char(&r, t.cp);
      i++;
    }
    p += t.bytes;
    n -= t.bytes;
  }
  runs_end(&r);
}

/* Frames ------------------------------------------------------------------- */

typedef struct frame {      /* corners, tees and lines, as UTF-8 */
  const char *h, *v, *tl, *tm, *tr, *ml, *mm, *mr, *bl, *bm, *br;
} frame;

#define U(x) "\xe2\x94" x
#define D(x) "\xe2\x95" x
static const frame frames[] = {
  { "", "", "", "", "", "", "", "", "", "", "" },
  { U("\x80"), U("\x82"), U("\x8c"), U("\xac"), U("\x90"), U("\x9c"), U("\xbc"), U("\xa4"), U("\x94"), U("\xb4"), U("\x98") },
  { D("\x90"), D("\x91"), D("\x94"), D("\xa6"), D("\x97"), D("\xa0"), D("\xac"), D("\xa3"), D("\x9a"), D("\xa9"), D("\x9d") },
  { U("\x80"), U("\x82"), D("\xad"), U("\xac"), D("\xae"), U("\x9c"), U("\xbc"), U("\xa4"), D("\xb0"), U("\xb4"), D("\xaf") },
  { U("\x81"), U("\x83"), U("\x8f"), U("\xb3"), U("\x93"), U("\xa3"), D("\x8b"), U("\xab"), U("\x97"), U("\xbb"), U("\x9b") },
  { "-", "|", "+", "+", "+", "+", "+", "+", "+", "+", "+" }
};
#undef U
#undef D

int border_parse(const char *p, size_t n)
{
  static const char *const names[] = { "none", "line", "double", "round", "heavy", "ascii" };
  size_t i;
  for (i = 0; i < ARRAY_LEN(names); i++)
    if (strlen(names[i]) == n && memcmp(names[i], p, n) == 0) return (int)i;
  return -1;
}

int align_parse(const char *p, size_t n)
{
  if (n == 4 && memcmp(p, "left", 4) == 0) return ALIGN_LEFT;
  if (n == 5 && memcmp(p, "right", 5) == 0) return ALIGN_RIGHT;
  if (n == 6 && memcmp(p, "center", 6) == 0) return ALIGN_CENTER;
  return -1;
}

void text_open(buffer *out, cell spec)
{
  if (!spec_ok(spec)) return;
  buf_add_c(out, '{');
  buf_add(out, spec.p, spec.n);
  buf_add_c(out, '}');
}

void text_close(buffer *out, cell spec) { if (spec_ok(spec)) buf_add_z(out, "{/}"); }

void text_repeat(buffer *out, const char *z, size_t n) { while (n--) buf_add_z(out, z); }

static void framed(buffer *out, const char *z, cell spec)
{
  text_open(out, spec);
  buf_add_z(out, z);
  text_close(out, spec);
}

void text_box(buffer *out, const char *p, size_t n, const box_opts *o)
{
  const frame *f = &frames[o->border];
  size_t max = clamp_width(o->max_width ? o->max_width : TEXT_WIDTH_MAX);
  size_t side = o->border == BORDER_NONE ? 0 : 2, inner, title = text_width(o->title.p, o->title.n), rows = 0;
  buffer w, one;
  line_reader l;
  if (o->width && o->width < max) max = o->width;
  if (max < 2 * side + 1) max = 2 * side + 1;
  buf_init(&w, out->area, 0);
  buf_init(&one, out->area, 0);
  text_wrap(&w, p, n, max - 2 * side, 0);
  inner = o->width ? max - 2 * side : text_width(w.data, w.len);
  if (!o->width && title && title + 2 > inner) inner = title + 2;
  if (inner > max - 2 * side) inner = max - 2 * side;
  if (inner < 1) inner = 1;
  if (title) {
    text_cut(&one, o->title.p, o->title.n, inner > 2 ? inner - 2 : inner);
    title = text_width(one.data, one.len);
  }
  if (side) {
    text_open(out, o->spec);
    buf_add_z(out, f->tl);
    if (title && inner >= title + 2) {
      buf_add_z(out, f->h);
      text_close(out, o->spec);
      buf_add_c(out, ' ');
      buf_add(out, one.data, one.len);
      buf_add_c(out, ' ');
      text_open(out, o->spec);
      text_repeat(out, f->h, inner + 2 - title - 3);
    } else text_repeat(out, f->h, inner + 2);
    buf_add_z(out, f->tr);
    text_close(out, o->spec);
    buf_add_c(out, '\n');
  } else if (title) {
    buf_add(out, one.data, one.len);
    buf_add_c(out, '\n');
  }
  lines_begin(&l, w.data, w.len);
  while ((l.more || rows < o->height) && out->failed == ERR_OK && w.failed == ERR_OK) {
    size_t have = 0;
    buf_clear(&one);
    if (l.more) have = lines_next(&l, &one, inner);
    if (one.failed != ERR_OK) break;
    rows++;
    if (side) { framed(out, f->v, o->spec); buf_add_c(out, ' '); }
    add_padded(out, one.data, one.len, have, side ? inner : have, o->align);
    if (side) { buf_add_c(out, ' '); framed(out, f->v, o->spec); }
    if (side || l.more || rows < o->height) buf_add_c(out, '\n');
  }
  if (side) {
    text_open(out, o->spec);
    buf_add_z(out, f->bl);
    text_repeat(out, f->h, inner + 2);
    buf_add_z(out, f->br);
    text_close(out, o->spec);
  }
  if (out->failed == ERR_OK) out->failed = w.failed != ERR_OK ? w.failed : one.failed;
  buf_free(&w);
  buf_free(&one);
}

void text_rule(buffer *out, size_t width, cell title, cell spec)
{
  const char *h = frames[BORDER_LINE].h;
  size_t have = 0;
  buffer one;
  width = clamp_width(width);
  buf_init(&one, out->area, 0);
  if (title.n && width > 6) {
    text_cut(&one, title.p, title.n, width - 5);
    have = text_width(one.data, one.len);
  }
  text_open(out, spec);
  if (have) {
    text_repeat(out, h, 2);
    text_close(out, spec);
    buf_add_c(out, ' ');
    buf_add(out, one.data, one.len);
    buf_add_c(out, ' ');
    text_open(out, spec);
    text_repeat(out, h, width - have - 4);
  } else text_repeat(out, h, width);
  text_close(out, spec);
  if (out->failed == ERR_OK) out->failed = one.failed;
  buf_free(&one);
}

/* Tables ------------------------------------------------------------------- */

static void table_line(buffer *out, const table_opts *o, const size_t *w,
                       const char *left, const char *mid, const char *right)
{
  size_t c;
  text_open(out, o->spec);
  buf_add_z(out, left);
  for (c = 0; c < o->cols; c++) {
    if (c) buf_add_z(out, mid);
    text_repeat(out, frames[o->border].h, w[c] + 2);
  }
  buf_add_z(out, right);
  text_close(out, o->spec);
  buf_add_c(out, '\n');
}

static void table_row(buffer *out, const cell *row, const table_opts *o, const size_t *w, int header, buffer *tmp, buffer *one)
{
  line_reader l[TABLE_COLS_MAX];
  size_t c, start[TABLE_COLS_MAX + 1];
  const cell none = { NULL, 0 };
  const frame *f = &frames[o->border];
  int more = 1;
  buf_clear(tmp);
  for (c = 0; c < o->cols; c++) {     /* wrap every cell first; tmp may move */
    start[c] = tmp->len;
    text_wrap(tmp, row[c].p, row[c].n, w[c], 0);
  }
  start[c] = tmp->len;
  if (tmp->failed != ERR_OK) { out->failed = tmp->failed; return; }
  for (c = 0; c < o->cols; c++)
    lines_begin(&l[c], tmp->data ? tmp->data + start[c] : "", start[c + 1] - start[c]);
  while (more && out->failed == ERR_OK) {
    more = 0;
    for (c = 0; c < o->cols; c++) {
      size_t have = 0;
      buf_clear(one);
      if (l[c].more) have = lines_next(&l[c], one, w[c]);
      if (one->failed != ERR_OK) { out->failed = one->failed; return; }
      if (l[c].more) more = 1;
      if (o->border) { framed(out, f->v, o->spec); buf_add_c(out, ' '); }
      else if (c) buf_add_z(out, "  ");
      if (header) text_open(out, o->spec.n ? o->spec : none);
      add_padded(out, one->data, one->len, have,
                 o->border || c + 1 < o->cols ? w[c] : o->align[c] == ALIGN_LEFT ? have : w[c], o->align[c]);
      if (header) text_close(out, o->spec.n ? o->spec : none);
      if (o->border) buf_add_c(out, ' ');
    }
    if (o->border) framed(out, f->v, o->spec);
    buf_add_c(out, '\n');
  }
}

void text_table(buffer *out, const cell *cells, size_t rows, const table_opts *o)
{
  size_t w[TABLE_COLS_MAX], r, c, total = 0, extra, max = clamp_width(o->max_width ? o->max_width : TEXT_WIDTH_MAX);
  const frame *f = &frames[o->border];
  buffer tmp, one;
  if (o->cols == 0 || o->cols > TABLE_COLS_MAX) return;
  for (c = 0; c < o->cols; c++) {
    w[c] = o->headers ? text_width(o->headers[c].p, o->headers[c].n) : 0;
    for (r = 0; r < rows; r++) {
      size_t have = text_width(cells[r * o->cols + c].p, cells[r * o->cols + c].n);
      if (have > w[c]) w[c] = have;
    }
    if (w[c] < 1) w[c] = 1;
    if (w[c] > TEXT_WIDTH_MAX) w[c] = TEXT_WIDTH_MAX;
    total += w[c];
  }
  extra = o->border ? 3 * o->cols + 1 : 2 * (o->cols - 1);
  while (total + extra > max) {       /* narrow the widest column until it fits */
    size_t widest = 0;
    for (c = 1; c < o->cols; c++) if (w[c] > w[widest]) widest = c;
    if (w[widest] <= 1) break;
    w[widest]--;
    total--;
  }
  buf_init(&tmp, out->area, 0);
  buf_init(&one, out->area, 0);
  if (o->title.n) {
    buf_add_z(out, "{bold}");
    text_cut(out, o->title.p, o->title.n, max);
    buf_add_z(out, "{/}\n");
  }
  if (o->border) table_line(out, o, w, f->tl, f->tm, f->tr);
  if (o->headers) {
    table_row(out, o->headers, o, w, 1, &tmp, &one);
    if (o->border) table_line(out, o, w, f->ml, f->mm, f->mr);
    else {
      text_open(out, o->spec);
      for (c = 0; c < o->cols; c++) {
        if (c) buf_add_z(out, "  ");
        text_repeat(out, frames[BORDER_LINE].h, w[c]);
      }
      text_close(out, o->spec);
      buf_add_c(out, '\n');
    }
  }
  for (r = 0; r < rows && out->failed == ERR_OK; r++)
    table_row(out, cells + r * o->cols, o, w, 0, &tmp, &one);
  if (o->border) table_line(out, o, w, f->bl, f->bm, f->br);
  if (out->len > 0 && out->failed == ERR_OK) buf_truncate(out, out->len - 1);   /* the last line end */
  buf_free(&tmp);
  buf_free(&one);
}

void text_columns(buffer *out, const cell *items, size_t count, size_t width)
{
  size_t widest = 1, i, cols, rows, r, c;
  buffer one;
  width = clamp_width(width);
  if (count == 0) return;
  for (i = 0; i < count; i++) {
    size_t w = text_width(items[i].p, items[i].n);
    if (w > widest) widest = w;
  }
  if (widest > width) widest = width;
  cols = (width + 2) / (widest + 2);
  if (cols < 1) cols = 1;
  rows = (count + cols - 1) / cols;
  buf_init(&one, out->area, 0);
  for (r = 0; r < rows && out->failed == ERR_OK; r++) {
    if (r) buf_add_c(out, '\n');
    for (c = 0; c < cols && r + c * rows < count; c++) {
      const cell *it = &items[r + c * rows];
      line_reader l;
      size_t have;
      int last = r + (c + 1) * rows >= count || c + 1 == cols;
      buf_clear(&one);
      lines_begin(&l, it->p, it->n);
      have = lines_next(&l, &one, widest);
      buf_add(out, one.data, one.len);
      if (!last) buf_add_repeat(out, ' ', widest - have + 2);
    }
  }
  if (out->failed == ERR_OK) out->failed = one.failed;
  buf_free(&one);
}

/* English ------------------------------------------------------------------ */

void text_list(buffer *out, const cell *items, size_t count)
{
  size_t i;
  for (i = 0; i < count; i++) {
    if (i) buf_add_z(out, i + 1 == count ? " and " : ", ");
    buf_add(out, items[i].p, items[i].n);
  }
}

static int lower_at(const char *p, size_t n, size_t from_end)
{
  return n > from_end ? tolower((unsigned char)p[n - 1 - from_end]) : 0;
}

static int is_vowel(int c) { return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u'; }

/* whole: only as a word of its own, or a mongoose would become mongeese. */
static int ends_with(const char *p, size_t n, const char *z, int whole)
{
  size_t len = strlen(z), i;
  if (n < len) return 0;
  for (i = 0; i < len; i++) if (tolower((unsigned char)p[n - len + i]) != z[i]) return 0;
  return !whole || n == len || !isalpha((unsigned char)p[n - len - 1]);
}

/* Up to the word that counts: "sack of flour", "man in black". */
static size_t head_noun(const char *p, size_t n)
{
  static const char *const joins[] = { " of ", " with ", " without ", " in ", " on ", " from ", " for ", " to ", " at " };
  size_t at, i;
  for (at = 1; at < n; at++) {
    if (p[at] != ' ' || p[at - 1] == ' ') continue;
    for (i = 0; i < ARRAY_LEN(joins); i++) if (n - at > strlen(joins[i]) && memcmp(p + at, joins[i], strlen(joins[i])) == 0) return at;
  }
  return n;
}

static void plural_noun(buffer *out, const char *p, size_t n)
{
  static const char *const odd[][2] = {                     /* as words of their own */
    { "foot", "feet" }, { "goose", "geese" }, { "elf", "elves" }, { "half", "halves" }, { "life", "lives" }, { "scarf", "scarves" },
    { "die", "dice" }, { "ox", "oxen" }, { "lens", "lenses" }
  };
  static const char *const tails[][2] = {                   /* and at the end of others: werewolf, grandchild */
    { "man", "men" }, { "child", "children" }, { "tooth", "teeth" }, { "mouse", "mice" }, { "wolf", "wolves" }, { "knife", "knives" }, { "dwarf", "dwarves" },
    { "thief", "thieves" }, { "shelf", "shelves" }, { "loaf", "loaves" }, { "leaf", "leaves" }, { "wife", "wives" }, { "staff", "staves" }, { "hoof", "hooves" },
    { "hero", "heroes" }, { "potato", "potatoes" }, { "tomato", "tomatoes" }, { "echo", "echoes" }, { "sheep", "sheep" }, { "fish", "fish" }, { "deer", "deer" }
  };
  static const char *const plain[] = { "human", "shaman", "talisman", "caiman", "roman", "german", "ottoman" };
  size_t i;
  int c = lower_at(p, n, 0), d = lower_at(p, n, 1);
  for (i = 0; i < ARRAY_LEN(plain); i++) if (ends_with(p, n, plain[i], 0)) { buf_add(out, p, n); buf_add_c(out, 's'); return; }
  for (i = 0; i < ARRAY_LEN(odd) + ARRAY_LEN(tails); i++) {
    const char *const *w = i < ARRAY_LEN(odd) ? odd[i] : tails[i - ARRAY_LEN(odd)];
    if (!ends_with(p, n, w[0], i < ARRAY_LEN(odd))) continue;
    buf_add(out, p, n - strlen(w[0]) + 1);       /* keeps the case of the first letter */
    buf_add_z(out, w[1] + 1);
    return;
  }
  if (c == 'y' && d && !is_vowel(d)) { buf_add(out, p, n - 1); buf_add_z(out, "ies"); return; }
  buf_add(out, p, n);
  if (c == 's' && d && !strchr("saiu", d)) return;             /* boots, gloves */
  if (c == 's' || c == 'x' || c == 'z' || (c == 'h' && (d == 'c' || d == 's'))) buf_add_z(out, "es");
  else if (c) buf_add_c(out, 's');
}

void text_plural(buffer *out, const char *p, size_t n)
{
  size_t head = head_noun(p, n);
  plural_noun(out, p, head);
  buf_add(out, p + head, n - head);
}

/* Skips markup and spaces to the first thing seen. */
static size_t first_seen(const char *p, size_t n)
{
  size_t at = 0;
  mk_token t;
  while (at < n) {
    mk_next(p + at, n - at, &t);
    if (t.kind == MK_CHAR && t.cp != ' ') break;
    at += t.bytes;
  }
  return at;
}

static int starts_with(const char *p, size_t n, const char *z)
{
  size_t len = strlen(z), i;
  if (n < len) return 0;
  for (i = 0; i < len; i++) if (tolower((unsigned char)p[i]) != z[i]) return 0;
  return 1;
}

void text_article(buffer *out, const char *p, size_t n)
{
  static const char *const an[] = { "hour", "honest", "honor", "honour", "heir", "uniden", "unim", "unin", "unill", "oner" };
  static const char *const has[] = { "the ", "a ", "an ", "some " };
  static const char *const a[] = { "ubiq", "uku", "uni", "ura", "use", "usu", "ute", "uti", "uto", "eu", "ewe", "once", "one" };
  size_t at = first_seen(p, n), i;
  int vowel = at < n && is_vowel(tolower((unsigned char)p[at])), none = at < n && isupper((unsigned char)p[at]);
  for (i = 0; i < ARRAY_LEN(has); i++) if (starts_with(p + at, n - at, has[i])) none = 1;
  if (none) { buf_add(out, p, n); return; }                    /* Excalibur, the old bell */
  for (i = 0; i < ARRAY_LEN(a); i++) if (starts_with(p + at, n - at, a[i])) vowel = 0;
  for (i = 0; i < ARRAY_LEN(an); i++) if (starts_with(p + at, n - at, an[i])) vowel = 1;
  buf_add_z(out, vowel ? "an " : "a ");
  buf_add(out, p, n);
}

void text_capital(buffer *out, const char *p, size_t n)
{
  size_t at = first_seen(p, n);
  buf_add(out, p, at);
  if (at < n) buf_add_c(out, (char)toupper((unsigned char)p[at]));
  if (at + 1 < n) buf_add(out, p + at + 1, n - at - 1);
}
