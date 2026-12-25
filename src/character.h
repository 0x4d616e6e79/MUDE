/* Player characters: making them and moving them into and out of the world. */
#ifndef MUD_CHARACTER_H
#define MUD_CHARACTER_H

#include "session.h"
#include "world.h"

typedef struct character {
  pc p;                          /* first: a pc in the world is one of these */
  uint64_t lost_ms;              /* since when nobody is connected, 0 if somebody is */
  int leaving;                   /* asked for by a script, done between commands */
} character;

character *character_of(pc *p);

typedef struct character_plan {
  str *name;
  cellpos start;
  uint32_t version;
  const supply *supplies;
  uint32_t supply_count;
  uint64_t account_id;
  int32_t level;
  session *user;
} character_plan;

/* Makes a character and everything it starts with, and puts it in the world,
 * as one command. ERR_EXISTS if a character here has the name. */
err character_make(world *w, const character_plan *plan, character **out);
/* Takes it out of the world and forgets it. Whatever its scripts were waiting
 * for must have ended. */
void character_leave(world *w, character *c);

#endif
