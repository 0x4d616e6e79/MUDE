/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Layout of text with markup: everything is measured by what is seen. These
 * are the functions behind the script library "text" and the core's own pages.
 */
#ifndef MUD_TEXTFMT_H
#define MUD_TEXTFMT_H

#include "buffer.h"
#include "markup.h"

typedef struct cell { const char *p; size_t n; } cell;

enum { ALIGN_LEFT, ALIGN_RIGHT, ALIGN_CENTER };
enum { BORDER_NONE, BORDER_LINE, BORDER_DOUBLE, BORDER_ROUND, BORDER_HEAVY, BORDER_ASCII };

#define TEXT_WIDTH_MAX 1000u
#define TABLE_COLS_MAX 32u

/* "line", "double", ... ; -1 if unknown. */
int border_parse(const char *p, size_t n);
int align_parse(const char *p, size_t n);

/* The columns of a text that is exactly one printable character, else 0. */
unsigned text_glyph(const char *p, size_t n);

/* Around something in a style: nothing if it is no style. */
void text_open(buffer *out, cell spec);
void text_close(buffer *out, cell spec);
void text_repeat(buffer *out, const char *z, size_t n);

/* Reads lines out of a text. The style goes on from one to the next, and yet
 * each can stand alone. */
typedef struct line_reader { const char *p; size_t n; style_state st; int more; } line_reader;
void lines_begin(line_reader *l, const char *p, size_t n);
/* Adds the next line to out, at most width columns. Returns its width. */
size_t lines_next(line_reader *l, buffer *out, size_t width);

void text_wrap(buffer *out, const char *p, size_t n, size_t width, size_t indent);
/* For text that goes on where a line stands already: at column col. Returns
 * the column after it. */
size_t text_wrap_from(buffer *out, const char *p, size_t n, size_t width, size_t indent, size_t col);
void text_pad(buffer *out, const char *p, size_t n, size_t width, int align);
void text_cut(buffer *out, const char *p, size_t n, size_t width);
void text_styled(buffer *out, const char *p, size_t n, cell spec);
void text_gradient(buffer *out, const char *p, size_t n, int32_t from, int32_t to);
void text_rule(buffer *out, size_t width, cell title, cell spec);

typedef struct box_opts {
  cell title, spec;        /* spec is the style of the frame */
  size_t width;            /* of the whole box; 0 = as narrow as fits */
  size_t max_width;        /* never wider than this; 0 = TEXT_WIDTH_MAX */
  size_t height;           /* at least so many lines of text */
  int border, align;
} box_opts;
void text_box(buffer *out, const char *p, size_t n, const box_opts *o);

typedef struct table_opts {
  cell title;              /* a line above it, or empty */
  const cell *headers;     /* NULL for none */
  size_t cols;             /* at most TABLE_COLS_MAX */
  unsigned char align[TABLE_COLS_MAX];
  size_t max_width;
  int border;
  cell spec;               /* style of the frame and the headers */
} table_opts;
/* cells holds rows * cols cells, row by row. */
void text_table(buffer *out, const cell *cells, size_t rows, const table_opts *o);
void text_columns(buffer *out, const cell *items, size_t count, size_t width);

void text_list(buffer *out, const cell *items, size_t count);          /* a, b and c */
void text_plural(buffer *out, const char *p, size_t n);                /* goblins */
void text_article(buffer *out, const char *p, size_t n);               /* an apple */
void text_capital(buffer *out, const char *p, size_t n);

#endif
