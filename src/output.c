/* SPDX-License-Identifier: GPL-2.0-only */
#include "output.h"

#include <string.h>

#include "textfmt.h"
#include "utf8.h"

void caps_default(term_caps *c)
{
  memset(c, 0, sizeof *c);
  c->colors = 16;
  c->width = 80;
  c->height = 24;
}

static void add_color(buffer *out, const term_caps *caps, int32_t color, int background)
{
  unsigned r, g, b;
  if (color == COLOR_NONE) return;
  if (caps->colors >= 16777216 && (color & COLOR_RGB)) {
    color_to_rgb(color, &r, &g, &b);
    buf_addf(out, ";%d;2;%u;%u;%u", background ? 48 : 38, r, g, b);
    return;
  }
  if (caps->colors >= 256) {
    int c = color_to_256(color);
    if (c >= 16) { buf_addf(out, ";%d;5;%d", background ? 48 : 38, c); return; }
    color = c;
  }
  {
    int c = color_to_16(color);
    if (background) c += c < 8 ? 40 : 92;
    else c += c < 8 ? 30 : 82;
    buf_addf(out, ";%d", c);
  }
}

static void change_style(buffer *out, const term_caps *caps, const style *to)
{
  static const int codes[] = { 1, 2, 3, 4, 5, 7, 9 };
  unsigned i;
  if (caps->colors == 0) return;
  buf_add_z(out, "\x1b[0");
  for (i = 0; i < ARRAY_LEN(codes); i++)
    if (to->attrs & (1u << i)) buf_addf(out, ";%d", codes[i]);
  add_color(out, caps, to->fg, 0);
  add_color(out, caps, to->bg, 1);
  buf_add_c(out, 'm');
}

/* The nearest ASCII character of the same width. */
static char plain_char(uint32_t cp)
{
  if (cp >= 0x2500 && cp <= 0x257f) {          /* box drawing */
    if (cp == 0x2500 || cp == 0x2501 || cp == 0x2550 || cp == 0x2504 || cp == 0x2505) return '-';
    if (cp == 0x2502 || cp == 0x2503 || cp == 0x2551 || cp == 0x2506 || cp == 0x2507) return '|';
    if (cp == 0x2571) return '/';
    if (cp == 0x2572) return '\\';
    return '+';
  }
  if (cp >= 0x2581 && cp <= 0x2587) return "_.-=+*%"[cp - 0x2581];     /* lower blocks, from low to high */
  if (cp >= 0x2589 && cp <= 0x258f) return '#';
  if (cp >= 0xc0 && cp <= 0xff) return "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"[cp - 0xc0];
  switch (cp) {
    case 0x2580: case 0x2588: case 0x2590: case 0x2593: return '#';
    case 0x2591: return '.';
    case 0x2592: return ':';
    case 0xa0: return ' ';
    case 0xb7: return '.';
    case 0x25a0: case 0x25aa: case 0x25fc: return '#';
    case 0x25a1: case 0x25ab: case 0x25fb: case 0x2606: case 0x2661: return '.';     /* hollow ones */
    case 0x25cb: case 0x25c7: return 'o';
    case 0x25b2: case 0x25b4: return '^';
    case 0x25bc: case 0x25be: case 0x2713: case 0x2714: return 'v';
    case 0x25c0: case 0x25c2: return '<';
    case 0x25b6: case 0x25b8: return '>';
    case 0x2717: case 0x2718: return 'x';
    case 0x2196: case 0x2198: return '\\';
    case 0x2197: case 0x2199: return '/';
    case 0x2018: case 0x2019: case 0x2032: return '\'';
    case 0x201c: case 0x201d: case 0x2033: return '"';
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return '-';
    case 0x2026: return '.';
    case 0x2022: case 0x25cf: case 0x25c6: case 0x2605: case 0x2665: case 0x2666: return '*';
    case 0x2190: return '<';
    case 0x2192: return '>';
    case 0x2191: return '^';
    case 0x2193: return 'v';
    default: return '?';
  }
}

void out_render(buffer *out, const term_caps *caps, const char *p, size_t n)
{
  style_state st;
  style shown = style_plain(), plain = style_plain();
  mk_token t;
  style_begin(&st);
  while (n > 0) {
    mk_next(p, n, &t);
    if (t.kind == MK_NEWLINE) {
      /* A background must not run to the edge of the screen. */
      if (shown.bg != COLOR_NONE) { change_style(out, caps, &plain); shown = plain; }
      buf_add(out, "\r\n", 2);
    } else if (t.kind != MK_CHAR) {
      style_feed(&st, &t);
    } else {
      if (!style_equal(&shown, &st.now)) { change_style(out, caps, &st.now); shown = st.now; }
      if (t.cp < 0x80) buf_add_c(out, (char)t.cp);
      else if (caps->utf8) {       /* UTF-8 never contains byte 255 */
        char u[4];
        buf_add(out, u, utf8_put(t.cp, u));
      } else if (t.width > 0) {
        buf_add_repeat(out, plain_char(t.cp), t.width);
      }
    }
    p += t.bytes;
    n -= t.bytes;
  }
  if (!style_equal(&shown, &plain)) change_style(out, caps, &plain);
}

size_t out_render_wrapped(buffer *out, const term_caps *caps, const char *p, size_t n, size_t col)
{
  buffer w;
  buf_init(&w, MEM_GENERAL, 0);
  col = text_wrap_from(&w, p, n, caps->width, 0, col);
  if (buf_err(&w) == ERR_OK) out_render(out, caps, w.data, w.len);
  else if (out->failed == ERR_OK) out->failed = w.failed;
  buf_free(&w);
  return col;
}
