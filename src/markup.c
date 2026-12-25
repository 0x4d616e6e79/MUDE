/* SPDX-License-Identifier: GPL-2.0-only */
#include "markup.h"

#include <string.h>

#include "utf8.h"

typedef struct named { const char *name; int32_t color; } named;

static const named colors[] = {
  { "black", 0 }, { "red", 1 }, { "green", 2 }, { "yellow", 3 }, { "blue", 4 },
  { "magenta", 5 }, { "cyan", 6 }, { "white", 7 },
  { "gray", 8 }, { "grey", 8 }, { "bright_black", 8 }, { "bright_red", 9 },
  { "bright_green", 10 }, { "bright_yellow", 11 }, { "bright_blue", 12 },
  { "bright_magenta", 13 }, { "bright_cyan", 14 }, { "bright_white", 15 },
#define RGB(name, hex) { name, COLOR_RGB | hex }
  RGB("orange", 0xff8700), RGB("gold", 0xffd700), RGB("amber", 0xffbf00),
  RGB("brown", 0x8b5a2b), RGB("tan", 0xd2b48c), RGB("khaki", 0xc3b091),
  RGB("bronze", 0xcd7f32), RGB("copper", 0xb87333), RGB("silver", 0xc0c0c0),
  RGB("pink", 0xff87af), RGB("rose", 0xff5f87), RGB("crimson", 0xdc143c),
  RGB("maroon", 0x800000), RGB("salmon", 0xfa8072), RGB("coral", 0xff7f50),
  RGB("peach", 0xffcba4), RGB("lime", 0x87ff00), RGB("olive", 0x808000),
  RGB("forest", 0x228b22), RGB("mint", 0x98ff98), RGB("teal", 0x008080),
  RGB("turquoise", 0x40e0d0), RGB("aqua", 0x00ffff), RGB("sky", 0x87cefa),
  RGB("azure", 0x007fff), RGB("navy", 0x000080), RGB("indigo", 0x4b0082),
  RGB("violet", 0x8f5fff), RGB("purple", 0x800080), RGB("lavender", 0xb497ff),
  RGB("plum", 0xdda0dd), RGB("fuchsia", 0xff00ff), RGB("beige", 0xf5f5dc),
  RGB("ivory", 0xfffff0), RGB("slate", 0x708090), RGB("steel", 0x4682b4),
  RGB("charcoal", 0x36454f)
#undef RGB
};

static const struct { const char *name; unsigned attr; } attrs[] = {
  { "bold", ATTR_BOLD }, { "dim", ATTR_DIM }, { "italic", ATTR_ITALIC },
  { "underline", ATTR_UNDERLINE }, { "blink", ATTR_BLINK },
  { "reverse", ATTR_REVERSE }, { "strike", ATTR_STRIKE }
};

static int is_word(const char *p, size_t n, const char *z)
{
  size_t i;
  for (i = 0; i < n; i++) if (z[i] != p[i] || z[i] == 0) return 0;
  return z[n] == 0;
}

static int hex_digit(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

int color_parse(const char *p, size_t n, int32_t *out)
{
  size_t i;
  if (n == 0) return 0;
  if (p[0] == '#') {
    int32_t v = 0;
    if (n != 4 && n != 7) return 0;
    for (i = 1; i < n; i++) {
      int d = hex_digit(p[i]);
      if (d < 0) return 0;
      v = n == 4 ? v * 256 + d * 17 : v * 16 + d;
    }
    *out = COLOR_RGB | v;
    return 1;
  }
  if (p[0] >= '0' && p[0] <= '9') {
    int32_t v = 0;
    if (n > 3) return 0;
    for (i = 0; i < n; i++) {
      if (p[i] < '0' || p[i] > '9') return 0;
      v = v * 10 + (p[i] - '0');
    }
    if (v > 255) return 0;
    *out = v;
    return 1;
  }
  for (i = 0; i < ARRAY_LEN(colors); i++)
    if (is_word(p, n, colors[i].name)) { *out = colors[i].color; return 1; }
  return 0;
}

int style_parse(const char *p, size_t n, style_change *out)
{
  size_t at = 0;
  int words = 0;
  memset(out, 0, sizeof *out);
  while (at < n) {
    size_t start, len, i;
    int32_t color;
    int found = 0;
    if (p[at] == ' ') { at++; continue; }
    start = at;
    while (at < n && p[at] != ' ') at++;
    len = at - start;
    words++;
    for (i = 0; i < ARRAY_LEN(attrs); i++)
      if (is_word(p + start, len, attrs[i].name)) { out->attrs |= attrs[i].attr; found = 1; }
    if (found) continue;
    if (len > 3 && memcmp(p + start, "on_", 3) == 0) {
      if (!color_parse(p + start + 3, len - 3, &color)) return 0;
      out->has_bg = 1;
      out->bg = color;
    } else {
      if (!color_parse(p + start, len, &color)) return 0;
      out->has_fg = 1;
      out->fg = color;
    }
  }
  return words > 0;
}

void mk_next(const char *p, size_t n, mk_token *t)
{
  uint32_t cp;
  t->kind = MK_CHAR;
  if (p[0] == '\n') { t->kind = MK_NEWLINE; t->bytes = 1; return; }
  if (p[0] == '{' && n > 1) {
    const char *end;
    size_t len;
    if (p[1] == '{') { t->bytes = 2; t->cp = '{'; t->width = 1; return; }
    end = memchr(p + 1, '}', n - 1 < 80 ? n - 1 : 80);
    if (end) {
      len = (size_t)(end - p) - 1;
      t->bytes = len + 2;
      if (len == 1 && p[1] == '/') { t->kind = MK_POP; return; }
      if (is_word(p + 1, len, "reset")) { t->kind = MK_RESET; return; }
      if (style_parse(p + 1, len, &t->change)) { t->kind = MK_STYLE; return; }
    }
    t->bytes = 1;                     /* not markup after all */
    t->cp = '{';
    t->width = 1;
    return;
  }
  t->bytes = utf8_next(p, n, &cp, NULL);
  if (cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) cp = ' ';
  t->cp = cp;
  t->width = utf8_width(cp);
}

style style_plain(void)
{
  style s;
  s.fg = s.bg = COLOR_NONE;
  s.attrs = 0;
  return s;
}

int style_equal(const style *a, const style *b)
{
  return a->fg == b->fg && a->bg == b->bg && a->attrs == b->attrs;
}

void style_begin(style_state *s)
{
  s->now = style_plain();
  s->depth = 0;
}

void style_feed(style_state *s, const mk_token *t)
{
  switch (t->kind) {
    case MK_STYLE:
      if (s->depth == STYLE_STACK) {   /* forget the oldest */
        memmove(s->stack, s->stack + 1, sizeof s->stack - sizeof s->stack[0]);
        s->depth--;
      }
      s->stack[s->depth++] = s->now;
      if (t->change.has_fg) s->now.fg = t->change.fg;
      if (t->change.has_bg) s->now.bg = t->change.bg;
      s->now.attrs |= t->change.attrs;
      break;
    case MK_POP:
      s->now = s->depth ? s->stack[--s->depth] : style_plain();
      break;
    case MK_RESET: style_begin(s); break;
    default: break;
  }
}

size_t text_width(const char *p, size_t n)
{
  size_t width = 0, best = 0;
  mk_token t;
  while (n > 0) {
    mk_next(p, n, &t);
    if (t.kind == MK_CHAR) width += t.width;
    else if (t.kind == MK_NEWLINE) { if (width > best) best = width; width = 0; }
    p += t.bytes;
    n -= t.bytes;
  }
  return width > best ? width : best;
}

void text_strip(buffer *out, const char *p, size_t n)
{
  mk_token t;
  while (n > 0) {
    mk_next(p, n, &t);
    if (t.kind == MK_NEWLINE) buf_add_c(out, '\n');
    else if (t.kind == MK_CHAR) {
      char u[4];
      buf_add(out, u, utf8_put(t.cp, u));
    }
    p += t.bytes;
    n -= t.bytes;
  }
}

void text_escape(buffer *out, const char *p, size_t n)
{
  while (n > 0) {
    const char *brace = memchr(p, '{', n);
    size_t len = brace ? (size_t)(brace - p) : n;
    buf_add(out, p, len);
    if (!brace) return;
    buf_add(out, "{{", 2);
    p += len + 1;
    n -= len + 1;
  }
}

/* Colors ------------------------------------------------------------------- */

static const unsigned char base16[16][3] = {
  { 0, 0, 0 }, { 170, 0, 0 }, { 0, 170, 0 }, { 170, 85, 0 },
  { 0, 0, 170 }, { 170, 0, 170 }, { 0, 170, 170 }, { 170, 170, 170 },
  { 85, 85, 85 }, { 255, 85, 85 }, { 85, 255, 85 }, { 255, 255, 85 },
  { 85, 85, 255 }, { 255, 85, 255 }, { 85, 255, 255 }, { 255, 255, 255 }
};

static unsigned cube_level(unsigned i) { return i ? 55 + i * 40 : 0; }

void color_to_rgb(int32_t color, unsigned *r, unsigned *g, unsigned *b)
{
  unsigned c = (unsigned)color;
  if (color & COLOR_RGB) {
    *r = (c >> 16) & 255u;
    *g = (c >> 8) & 255u;
    *b = c & 255u;
  } else if (c < 16) {
    *r = base16[c][0];
    *g = base16[c][1];
    *b = base16[c][2];
  } else if (c < 232) {
    c -= 16;
    *r = cube_level(c / 36);
    *g = cube_level(c / 6 % 6);
    *b = cube_level(c % 6);
  } else {
    *r = *g = *b = 8 + (c - 232) * 10;
  }
}

/* Weighted, because the eye is most sensitive to green. */
static unsigned long apart(unsigned r, unsigned g, unsigned b, unsigned r2, unsigned g2, unsigned b2)
{
  long dr = (long)r - (long)r2, dg = (long)g - (long)g2, db = (long)b - (long)b2;
  return (unsigned long)(3 * dr * dr + 6 * dg * dg + 2 * db * db);
}

int color_to_256(int32_t color)
{
  unsigned r, g, b, i, best = 16, r2, g2, b2, cube, gray;
  unsigned near_r, near_g, near_b;
  if (!(color & COLOR_RGB)) return color;
  color_to_rgb(color, &r, &g, &b);
#define NEAREST(v) ((v) < 48 ? 0u : (v) < 115 ? 1u : ((v) - 35) / 40)
  near_r = NEAREST(r);
  near_g = NEAREST(g);
  near_b = NEAREST(b);
#undef NEAREST
  cube = 16 + 36 * near_r + 6 * near_g + near_b;
  i = (r + g + b) / 3;
  gray = 232 + (i < 8 ? 0 : i > 238 ? 23 : (i - 3) / 10);
  color_to_rgb((int32_t)cube, &r2, &g2, &b2);
  best = cube;
  {
    unsigned long d = apart(r, g, b, r2, g2, b2);
    color_to_rgb((int32_t)gray, &r2, &g2, &b2);
    if (apart(r, g, b, r2, g2, b2) < d) best = gray;
  }
  return (int)best;
}

int color_to_16(int32_t color)
{
  unsigned r, g, b;
  int i, best = 0;
  unsigned long least = ~0ul;
  if (color >= 0 && color < 16) return color;
  color_to_rgb(color, &r, &g, &b);
  for (i = 0; i < 16; i++) {
    unsigned long d = apart(r, g, b, base16[i][0], base16[i][1], base16[i][2]);
    if (d < least) { least = d; best = i; }
  }
  return best;
}
