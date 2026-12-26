/* SPDX-License-Identifier: GPL-2.0-only */
/* What a character sees around it, as a picture or as a sentence. */
#ifndef MUD_MAPVIEW_H
#define MUD_MAPVIEW_H

#include "output.h"
#include "textfmt.h"
#include "world.h"

/* Something that a script wants to be seen on the map. */
typedef struct map_mark {
  location at;
  cell glyph, color, name;       /* glyph: one printable character */
  int edge;                      /* when it is farther away, show it at the edge */
} map_mark;

typedef struct map_opts {
  location at;                    /* the middle */
  uint64_t self;                 /* the character who looks, or 0 */
  unsigned radius;
  int narrow;                    /* one column for each location, not two */
  int pixels;                    /* each location is half a character, only a color */
  int all;                       /* also what cannot be seen from the middle */
  const unsigned char *only;     /* or just these: (2 * radius + 1) squared, row by row */
  const map_mark *marks;
  size_t mark_count;
} map_opts;

/* Rows of text with markup, without the last line end. */
err map_draw(world *w, const map_opts *o, int utf8, buffer *out);
/* The same for a screen reader: what is near, how far, and where one can go. */
err map_describe(world *w, const map_opts *o, buffer *out);
/* The largest radius that fits, with a frame around it or without one. */
unsigned map_fits(const term_caps *caps, const map_opts *o, int framed);

#endif
