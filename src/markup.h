/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Color and style markup, as scripts write it (DESIGN.md, section 7.4):
 * {red} {#ff8800} {on_blue} {bold white on_red} {/} {reset} {{
 */
#ifndef MUD_MARKUP_H
#define MUD_MARKUP_H

#include <stddef.h>
#include <stdint.h>

#include "buffer.h"

#define COLOR_NONE (-1)               /* the terminal's own */
#define COLOR_RGB 0x1000000           /* | 0xrrggbb; below 256 is an index */

enum {
  ATTR_BOLD = 1, ATTR_DIM = 2, ATTR_ITALIC = 4, ATTR_UNDERLINE = 8,
  ATTR_BLINK = 16, ATTR_REVERSE = 32, ATTR_STRIKE = 64
};

typedef struct style { int32_t fg, bg; unsigned attrs; } style;

typedef struct style_change {
  int has_fg, has_bg;
  int32_t fg, bg;
  unsigned attrs;                     /* turned on */
} style_change;

typedef enum mk_kind { MK_CHAR, MK_NEWLINE, MK_STYLE, MK_POP, MK_RESET } mk_kind;

typedef struct mk_token {
  mk_kind kind;
  size_t bytes;                       /* of the source text */
  uint32_t cp;                        /* MK_CHAR */
  unsigned width;                     /* MK_CHAR: columns on the screen */
  style_change change;                /* MK_STYLE */
} mk_token;

/* Reads one token; n must not be 0. Control characters come out as spaces. */
void mk_next(const char *p, size_t n, mk_token *t);

/* The words inside braces: "bold red on_blue". 0 if any is unknown. */
int style_parse(const char *p, size_t n, style_change *out);
int color_parse(const char *p, size_t n, int32_t *out);
style style_plain(void);
int style_equal(const style *a, const style *b);

/* Tracks the style through a text, with {/} and {reset}. */
#define STYLE_STACK 16
typedef struct style_state { style now; style stack[STYLE_STACK]; unsigned depth; } style_state;
void style_begin(style_state *s);
void style_feed(style_state *s, const mk_token *t);   /* ignores characters */

size_t text_width(const char *p, size_t n);           /* of the widest line */
void text_strip(buffer *out, const char *p, size_t n);   /* no markup, one brace per {{ */
void text_escape(buffer *out, const char *p, size_t n);  /* the opposite of acting as markup */

void color_to_rgb(int32_t color, unsigned *r, unsigned *g, unsigned *b);
int color_to_256(int32_t color);
int color_to_16(int32_t color);

#endif
