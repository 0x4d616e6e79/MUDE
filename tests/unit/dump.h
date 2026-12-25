/* SPDX-License-Identifier: GPL-2.0-only */
/* Everything that is in a world, as text, so that two states can be compared. */
#ifndef MUD_TEST_DUMP_H
#define MUD_TEST_DUMP_H

#include "buffer.h"
#include "world.h"

/* all is 0 for what a restart keeps: timers go on meanwhile, and the shared
 * values of an object are those of its script again. */
void world_dump(const world *w, int all, buffer *out);
/* Shows the first lines that differ. 1 when there are none. */
int same_dump(const buffer *a, const buffer *b);

#endif
