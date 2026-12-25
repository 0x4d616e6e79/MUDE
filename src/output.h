/* SPDX-License-Identifier: GPL-2.0-only */
/* Turns text with markup into what one client can show. */
#ifndef MUD_OUTPUT_H
#define MUD_OUTPUT_H

#include "buffer.h"
#include "markup.h"

typedef struct term_caps {
  int32_t colors;          /* 0, 16, 256 or 16777216 */
  uint16_t width, height;
  uint8_t utf8;
  uint8_t reader;          /* a screen reader: no maps, no frames, no clearing */
  uint8_t no_map;
} term_caps;

void caps_default(term_caps *c);

/* Adds text to out: CR LF line ends, byte 255 doubled, no control characters
 * of its own, and plain style again at the end. */
void out_render(buffer *out, const term_caps *caps, const char *p, size_t n);
/* The same, breaking lines at the client's width. The text goes on at column
 * col; the column after it is returned. */
size_t out_render_wrapped(buffer *out, const term_caps *caps, const char *p, size_t n, size_t col);

#endif
