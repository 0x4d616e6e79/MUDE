/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What is looked at rather than read: bars, charts, grids, panels and trees,
 * as text with markup. Most of them also have a form in words, for people who
 * cannot look at them.
 */
#ifndef MUD_WIDGETS_H
#define MUD_WIDGETS_H

#include "textfmt.h"

enum { SHOW_VALUE, SHOW_PERCENT, SHOW_NONE };

typedef struct bar_opts {
  cell label;
  cell spec;               /* the style of the full part */
  const cell *colors;      /* or one for each stage, from empty to full */
  size_t color_count;
  cell full, rest;         /* one character each; empty for blocks in brackets */
  size_t width;
  int show;                /* SHOW_VALUE, ... */
  int words;               /* no bar, only what it says */
} bar_opts;
void text_bar(buffer *out, double value, double max, const bar_opts *o);

/* One below the other. What has no max is compared with the largest value. */
typedef struct bar_item { cell label, spec; double value, max; int has_max; } bar_item;
void text_bars(buffer *out, const bar_item *v, size_t count, const bar_opts *o, size_t screen);

/* Values are finite, and there is at least one. The width is in columns. */
typedef struct chart_opts { double min, max; size_t width, height; cell spec; } chart_opts;
void text_spark(buffer *out, const double *v, size_t n, const chart_opts *o);
void text_graph(buffer *out, const double *v, size_t n, const chart_opts *o);
/* The columns that text_graph needs besides those of the chart. */
size_t graph_margin(double min, double max);
void text_number(buffer *out, double v);

/* A glyph is one printable character of at most as many columns as its cell. */
typedef struct tile { cell glyph, color; } tile;
typedef struct grid_opts {
  size_t cols, rows;
  unsigned columns;        /* of each cell: 1 or 2 */
  const cell *across, *down;     /* names of the columns and rows, or NULL */
} grid_opts;
void text_grid(buffer *out, const tile *v, const grid_opts *o);

/* Side by side, and as high as the highest. What does not fit goes below. */
typedef struct panel { cell text; box_opts box; } panel;
#define PANELS_MAX 32u
void text_panels(buffer *out, const panel *v, size_t count, size_t width, size_t gap);

#define TREE_DEPTH_MAX 16u
typedef struct tree_line { cell text; unsigned char depth, last; } tree_line;
void text_tree(buffer *out, const tree_line *v, size_t count, size_t width, int words);

typedef struct check_line { cell text; int done; } check_line;
void text_checklist(buffer *out, const check_line *v, size_t count, size_t width, int words);

#endif
