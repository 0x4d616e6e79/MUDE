/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Between the world and the database: what is loaded, what is saved and when,
 * and what may leave memory. DESIGN.md sections 9 and 14.
 */
#ifndef MUD_STORE_H
#define MUD_STORE_H

#include "db.h"
#include "world.h"

typedef struct placement {             /* that map put this object here */
  idnode by_id;                        /* a hash of the rest */
  struct placement *next;
  str *map, *object;
  location at;
  uint8_t sent;
} placement;

/* Something that must be stored together with what was just changed. It goes
 * with the next batch, in the same transaction, and belongs to the caller. */
typedef struct rider {
  struct rider *next;
  void (*put)(void *ctx, db_job *j);   /* adds statements; none of them may fail for what it says */
  int first;                           /* they go before the batch's own, not after them */
  /* Once: ERR_OK when it is stored, or why it could not be stored at once. It
   * is then tried again with the batch, and nobody is told any more. */
  void (*done)(void *ctx, err e);
  void *ctx;
} rider;

typedef struct store {
  world *w;
  db *d;
  db_job *failed;                      /* waits to be tried again */
  int in_flight;                       /* a batch is with the writer */
  int hurry;                           /* save without waiting for the interval */
  int press;                           /* unload without waiting until something is idle */
  unsigned tries;
  int hasty;                           /* the server is stopping: no long waits between tries */
  uint64_t retry_ms, saved_ms, looked_ms, warned_ms;
  rider *riders, *riding;              /* waiting; with the batch that is on its way */
  uint64_t sent_ms, took_ms;           /* how long the last batch took, from here to there and back */
  uint64_t batches, failures, press_batch;
  int64_t stored_at;                   /* wall time of the last good batch, 0 for none */
  uint64_t start_ms;                   /* world time when the server started */
  int importing, importing_saved;      /* the first import has begun and is not over */
  idmap placed;                        /* placements the database does not have yet */
  placement *placed_first;
  /* Told when saving fails and when it works again. */
  void (*trouble)(void *ctx, const char *text);
  void *trouble_ctx;
} store;

/* Reads the counters, the objects and world.data into a fresh world, and
 * serves its chunks from now on. */
err store_open(store *s, world *w, db *d, buffer *why);
void store_close(store *s);
/* 1 when no map was ever saved: a new game. Or when store_importing(s, 1) was
 * saved and store_importing(s, 0) was not: the start of one was cut short. */
int store_is_new(store *s);
void store_importing(store *s, int on);

/* Everything that waits to be saved goes into the job; nothing is forgotten
 * until store_took. Between commands only. */
err store_collect(store *s, db_job *j);
void store_took(store *s);
/* Is there anything to save? */
int store_is_dirty(const store *s);
/* Starts a batch now if there is something to save and none is on its way. */
err store_save(store *s);
/* Between commands only. The batch starts with the next tick. */
void store_ride(store *s, rider *r);
/* Somebody waits for what was just changed: save at the next tick. */
void store_hurry(store *s);
/* 1 when the last change to a container and all in it is stored for good. */
int store_has(const store *s, const container *c);
/* Saves when it is time, tries again after a failure, unloads idle chunks. */
void store_tick(store *s, uint64_t now_ms);
/* Saves everything and waits, at most ms. ERR_TIMEOUT if that was too short. */
err store_flush(store *s, unsigned ms);
/* Unloads every chunk that has rested longer than this and is safely stored. */
unsigned store_unload(store *s, uint64_t idle_ms);
/* Is world memory three quarters full? */
int store_wants_room(void);
/* Save at the next tick, and then unload everything that nobody stands near.
 * store_is_pressed until that is done. */
void store_press(store *s);
int store_is_pressed(const store *s);
/* The same at once, for a world without players of which all is stored. */
void store_make_room(store *s);

/* The body of a stored character, with everything in it. p is then away, with
 * its timers at rest, until pc_enter. ERR_CORRUPT when it cannot be read. */
err store_load_body(store *s, uint64_t container_id, pc *p);

/* For script_map. */
int store_was_placed(void *ctx, const char *map, const location *at, const str *object);
err store_place(void *ctx, const char *map, const location *at, const str *object);

/* Reads all that is stored and reports what does not fit together, one line
 * each. ERR_CORRUPT when something does not. Needs no world, so it may run on
 * the loader thread. */
err store_check(db_conn *c, buffer *report);

#endif
