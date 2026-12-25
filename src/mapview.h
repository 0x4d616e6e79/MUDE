/* SPDX-License-Identifier: GPL-2.0-only */
/* What a character sees around it, as a picture or as a sentence. */
#ifndef MUD_MAPVIEW_H
#define MUD_MAPVIEW_H

#include "output.h"
#include "world.h"

/* Rows of text with markup, without the last line end. self is the character
 * in the middle. The radius shrinks to what the screen can show. */
err map_draw(world *w, const cellpos *at, uint64_t self, unsigned radius, const term_caps *caps, buffer *out);
/* The same for a screen reader: what is near, how far, and where one can go. */
err map_describe(world *w, const cellpos *at, uint64_t self, unsigned radius, buffer *out);
/* The largest radius that fits. */
unsigned map_fits(const term_caps *caps);

#endif
