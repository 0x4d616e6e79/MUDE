/* SPDX-License-Identifier: GPL-2.0-only */
/* A small world for tests: a floor with two players, and objects to misuse. */
#ifndef MUD_TEST_PLACE_H
#define MUD_TEST_PLACE_H

#include "store.h"
#include "test.h"

enum { COIN, SWORD, BAG, GOBLIN, CLOCK, WALL, FLOOR, OBJECTS };

typedef struct place { config cfg; world w; object *o[OBJECTS]; pc player[2]; int has_world; db *d; store s; } place;

/* Close it even when opening failed. Closing checks the world, and saves nothing. */
err place_open(place *p);
err place_open_stored(place *p, const char *dir, buffer *why);
void place_close(place *p);

err player_return(place *p, int i);
void player_forget(place *p, int i);

container *cell(place *p, int32_t x, int32_t y);
err set_int(world *w, ref **r, const char *key, int64_t n);
err unset(world *w, ref **r, const char *key);
int64_t get_int(const ref *r, const char *key);

#endif
