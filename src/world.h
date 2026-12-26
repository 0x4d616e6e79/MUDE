/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The world in memory: objects, references, containers, chunks and players.
 * DESIGN.md sections 5, 6 and 9 say what they mean.
 *
 * Everything here runs on the main thread. Every change goes through one of
 * the functions below, which records its undo first. A function that returns
 * an error has changed nothing that a rollback will not take back.
 */
#ifndef MUD_WORLD_H
#define MUD_WORLD_H

#include "config.h"
#include "idmap.h"
#include "undo.h"
#include "value.h"

/* Positions ---------------------------------------------------------------- */

typedef struct location { int32_t x, y, z; } location;

#define WORLD_XY_LIMIT 8388608         /* -limit <= x, y < limit */
#define WORLD_Z_LIMIT 8192
#define CHUNK_SIDE 32
#define CHUNK_LOCATIONS (CHUNK_SIDE * CHUNK_SIDE)

enum {
  DIR_N, DIR_NE, DIR_E, DIR_SE, DIR_S, DIR_SW, DIR_W, DIR_NW, DIR_UP, DIR_DOWN,
  DIR_COUNT, DIR_ALL = DIR_COUNT, DIR_NONE
};

/*
 * IDs. Real ones, for references and containers alike, count up from
 * FIRST_FREE_ID and stay below bit 62. The top two bits name a map location: its
 * location, its terrain or its region.
 */
#define ID_KIND(id) ((unsigned)((id) >> 62))
enum { ID_REAL = 0, ID_REGION = 1, ID_LOCATION = 2, ID_TERRAIN = 3 };
#define FIRST_FREE_ID 1000u
#define WORLD_DATA_CONTAINER 1u
#define WORLD_DATA_REF 2u
#define WORLD_DATA_OBJECT 1u           /* object number */
#define WORLD_DATA_NAME "world_data"

int location_valid(const location *p);
uint64_t location_id(unsigned kind, const location *p);
location location_of_id(uint64_t id);
int location_same(const location *a, const location *b);
/* The neighbor in a direction; 0 at the edge of the world. */
int location_step(const location *from, int dir, location *to);
const char *dir_name(int dir);
/* "north", "n"; DIR_NONE if it is none. */
int dir_parse(const char *p, size_t n);
int dir_opposite(int dir);
/* Euclidean, rounded; locations on different levels are LEVELS_APART. */
#define LEVELS_APART 1000000u
unsigned location_distance(const location *a, const location *b);
int location_direction(const location *a, const location *b);   /* DIR_NONE when equal */

/* Records ------------------------------------------------------------------ */

typedef struct object object;
typedef struct ref ref;
typedef struct container container;
typedef struct chunk chunk;
typedef struct pc pc;
typedef struct world world;

enum { SCOPE_REACH, SCOPE_SELF, SCOPE_HERE, SCOPE_WITHIN };
enum { ACTOR_ANY, ACTOR_PC, ACTOR_NPC };
enum { BLOCKS_MOVE = 1, BLOCKS_ACTIONS = 2 };
enum { CONT_NONE, CONT_CHARACTER, CONT_LOCATION };

/* Activities the core emits. Others are numbered as listeners name them. */
enum { ACT_UNKNOWN, ACT_CREATE, ACT_DELETE, ACT_ENTER, ACT_LEAVE, ACT_UPDATE, ACT_TIMER, ACT_BUILT_IN };

typedef struct listener {
  uint32_t activity;
  uint8_t scope, within, actor;
  uint64_t actor_tag;                  /* a tag bit, 0 for any */
  int fn;                              /* what the script layer calls it by */
} listener;

/* One entry of carries = { } or holds = { }. */
typedef struct supply { str *object; vtable *mods; uint32_t count; } supply;

/* What a script says about its object. */
typedef struct object_def {
  uint64_t tags, max_copies;
  vtable *base;
  listener *listeners;
  uint32_t listener_count;
  supply *supplies;
  uint32_t supply_count;
  uint8_t owns;                        /* CONT_: the container each copy gets */
  void *script;
} object_def;

struct object {
  idnode by_id;                        /* the permanent number */
  object *name_next;
  str *name;
  uint64_t ref_total;                  /* copies in the whole world, locations included */
  object_def def;
  int has_def;                         /* 0: a placeholder, its script is missing */
  uint64_t activity_mask;              /* what its listeners hear */
  uint8_t blocks;                      /* BLOCKS_ in the base values */
  uint8_t alone;                       /* its copies are never made as a stack */
  link dirty;
};

struct ref {
  idnode by_id;
  object *obj;
  uint32_t count;
  uint32_t spawned;                    /* live copies it spawned */
  container *in;                       /* NULL once deleted */
  container *owns;
  ref *prev, *next;                    /* in the container */
  vtable *mods;                        /* NULL while unmodified */
  uint64_t spawner_id, spawner_location;   /* who made it, and where that one was */
  uint64_t due_ms, timer_by;           /* world time, 0 for none; the player to charge */
  ref *heap_child, *heap_next, *heap_prev;
  uint8_t in_heap;
  uint8_t fresh;                       /* may merge when the command commits */
  uint8_t terrain;                     /* the stored form of a location's terrain */
};

struct container {
  idnode by_id;
  uint8_t kind;
  uint8_t gone;
  uint8_t broken;                      /* could not be read: never changed, never saved */
  uint8_t stored;                      /* has a row in the database */
  uint32_t version;                    /* of a character, for migrate() */
  ref *owner;                          /* the NPC or chest */
  pc *player;
  chunk *home;                         /* only on the map */
  uint16_t loc;
  ref *first, *last;
  ref *terrain;                        /* on the map: a terrain with values of its own */
  uint32_t refs;
  /* Unions over what is inside; they may say too much, never too little. */
  uint64_t tag_mask, activity_mask;
  uint8_t blocks;
  uint32_t mask_epoch;
  link dirty, touched;
};

struct chunk {
  idnode by_id;
  int32_t cx, cy, cz;
  uint8_t broken;
  uint8_t stored;
  uint8_t near_read;                   /* its neighbors were read ahead */
  uint32_t refs;                       /* in all of its locations, without what those hold and without terrain */
  uint64_t used_ms;
  uint32_t terrain[CHUNK_LOCATIONS], region[CHUNK_LOCATIONS];
  container *at[CHUNK_LOCATIONS];
  pc *pcs;
  link dirty;
};

/* A player character that is in the world. */
struct pc {
  idnode by_id;
  str *name;
  container *body;
  location at;
  chunk *home;
  pc *prev, *next;                     /* in the chunk */
  int32_t level;                       /* these are copies for scripts to read */
  int64_t muted_until;
  uint64_t account_id;
  uint8_t gone;
  uint8_t is_new;                      /* has no row yet */
  uint8_t deleted;                     /* its row goes with the next batch */
  uint64_t left_ms;                    /* world time when it left; its timers rest since then */
  int64_t created_at, played_at;       /* wall time; played_at once it has left */
  void *user;                          /* the session or character layer's */
  link all, dirty;
};

/* Something a proxy can stand for: a stored reference, a location's terrain, or a
 * region as seen from one location. */
typedef struct view {
  uint64_t id;
  object *obj;
  ref *r;                              /* NULL for bare terrain and regions */
  location at;                          /* terrain and regions */
} view;

/* Activity ----------------------------------------------------------------- */

enum { SUBJ_NONE, SUBJ_REF, SUBJ_CHARACTER, SUBJ_LOCATION };

typedef struct event {
  uint32_t activity;
  uint8_t request, cancelled, subject_kind;
  uint64_t subject;                    /* a reference or a container */
  uint64_t actor;                      /* a character's container, 0 for none */
  uint64_t origin;                     /* the container it takes place in */
  uint64_t region;                     /* a region that hears it as its own */
  uint32_t radius;                     /* how far it spreads */
  uint32_t distance;                   /* of the listener now running */
  uint32_t depth;
  uint64_t late_ms;
  uint64_t timer_by;
  str *key;
  value old, now, data;
} event;

/* Runs one handler for the reference self. An error means that it failed and
 * was not finished; w->doom is set when the whole command must stop. */
typedef err (*handler_fn)(void *ctx, object *o, const listener *l, uint64_t self, event *e);

struct world {
  const config *cfg;
  undo log;
  uint64_t next_id;
  uint64_t now_ms;                     /* world time; runs only while the server does */

  idmap refs, containers, chunks, objects, pcs;
  object *names[1024];                 /* objects by name */
  uint32_t object_count, next_object;
  str *tags[64];                       /* NULL where there is room */
  str **activities;
  uint32_t activity_count, activity_cap;
  uint32_t mask_epoch;                 /* moves when objects change what they block or hear */
  ref *timers;                         /* pairing heap, soonest first */
  link all_pcs;

  link touched;                        /* containers to tidy at the end of the command */
  link dirty_containers, dirty_chunks, dirty_objects, dirty_pcs;
  link dead;                           /* deleted containers whose rows must go */
  int meta_dirty;

  /* The command that is running. */
  uint64_t actor;                      /* its character, 0 for none */
  uint64_t charge_to;                  /* the player who pays for new timers */
  uint32_t depth;
  err doom;                            /* set: everything must be rolled back */
  uint8_t clearing;                    /* an admin makes room: a spawner that cannot be loaded for lack of memory is left out */
  uint32_t untold;                     /* so many were */
  event *facts;                        /* waiting to be heard */
  size_t fact_first, fact_count, fact_cap;
  unsigned facts_heard;
  unsigned facts_extra;                /* more than act.queue_max, for a map import */

  void *script;
  handler_fn run_handler;
  void (*unheard)(void *script, const event *e);         /* for the trace: no listener fits */
  int (*tired)(void *script, size_t units);              /* see world_tired */
  void (*guard)(void *script, int on); /* limits for handlers; around every command */

  /* Fills a new chunk: ERR_NOT_FOUND when nothing is stored, ERR_CORRUPT when
   * it cannot be read. NULL when there is no storage. */
  err (*load_chunk)(void *store, world *w, chunk *c);
  void *store;
};

err world_init(world *w, const config *cfg);
void world_free(world *w);
err world_make_data(world *w);         /* the reference behind world.data */
/* Long loops say how much they did, in steps of about a nanosecond, and ask:
 * stop now? Only a command that is out of time gets a yes. */
int world_tired(world *w, size_t units);

/* One command, or one handler inside it. When the outermost mark closes,
 * stacks merge and empty locations are given back. */
undo_mark world_begin(world *w);
void world_commit(world *w, undo_mark m);
void world_rollback(world *w, undo_mark m);
/* Undo for records of the layers above; see undo_push. */
void *world_undo(world *w, const undo_ops *ops, size_t size);

/* Looks at everything and reports the first thing that is wrong. For tests;
 * 1 when all is well. */
int world_check(const world *w, char *problem, size_t cap);

ref *world_ref(const world *w, uint64_t id);
container *world_container(const world *w, uint64_t id);
pc *world_pc(const world *w, uint64_t char_id);
pc *world_find_pc(const world *w, const char *name, size_t n);
/* Loads the chunk if it must. ERR_NOT_FOUND for a stale ID. */
err world_view(world *w, uint64_t id, view *out);

/* Objects (object.c) ------------------------------------------------------- */

object *object_find(const world *w, const char *name, size_t n);
object *object_by_id(const world *w, uint32_t id);
/* A new record; the script comes with object_define. */
err object_add(world *w, uint32_t id, const char *name, size_t n, object **out);
/* Swaps the definition with *def, which cannot fail. def then holds the old
 * one, for object_def_free. */
void object_define(world *w, object *o, object_def *def);
void object_undefine(world *w, object *o, object_def *old);
void object_def_free(object_def *def);
/* ERR_BUSY while a copy or the script exists. */
err object_delete(world *w, object *o);
int object_name_valid(const char *p, size_t n);
#define PLAYER_NAME_MAX 16
int player_name_valid(const char *p, size_t n);       /* Alice: 3 to 16 letters, none reserved */
/* aLICE becomes Alice. 0 if it cannot be a name. */
int player_name_fix(const char *p, size_t n, char out[PLAYER_NAME_MAX]);
/* The bit for a tag. 0 when it is unknown and make is 0, or the 64 are used. */
uint64_t tag_bit(world *w, const char *p, size_t n, int make, err *e);
int def_alone(const object_def *d);              /* copies are never made as a stack */
uint64_t def_tags(const object_def *d);          /* those of the object, and those it listens for */
/* The 64 names from now on, NULL for none. What uses them must be changed too. */
void tags_replace(world *w, str *const *names);
/* ACT_UNKNOWN when nothing listens to it. */
uint32_t activity_find(const world *w, const char *p, size_t n);
err activity_add(world *w, const char *p, size_t n, uint32_t *out);
const str *activity_name(const world *w, uint32_t a);
uint64_t activity_bit(uint32_t a);
/* The shared values. */
err object_set_base(world *w, object *o, str *key, const value *v);

/* References and containers (container.c) ---------------------------------- */

const value *ref_get(const ref *r, const char *key, size_t n);     /* NULL when nil */
const value *view_get(const view *v, const char *key, size_t n);
int value_truth(const value *v);

err container_new(world *w, uint8_t kind, container **out);        /* with undo, no owner */
/* n copies. Facts are emitted for them and for everything they come with. */
err ref_create(world *w, container *in, object *o, vtable *mods, uint64_t n, ref **out);
err ref_spawn(world *w, ref *spawner, object *o, vtable *mods, ref **out);
err ref_delete(world *w, ref *r);
err ref_move(world *w, ref *r, container *to);
/* The body of a character that is away, with everything in it. */
err body_delete(world *w, container *body);
err ref_split(world *w, ref *r, uint64_t n, ref **out);
/* Changes one value of one copy. On a stack that copy is split off first, and
 * *r becomes it. */
err ref_set(world *w, ref **r, str *key, const value *v);
err ref_timer(world *w, ref **r, uint64_t due_ms);                 /* 0 cancels */
/* The new copy takes over place and contents. */
err ref_replace(world *w, ref *r, object *o, vtable *mods, ref **out);
/* Checks sizes against the limits in the configuration. */
#define VALUE_NAME_MAX 64u             /* bytes in the name of a value */
err value_allowed(const world *w, const value *v);
err mods_allowed(const world *w, const vtable *mods);

/* The outermost container: a location on the map, a player, or world data. */
const container *container_root(const container *c);
/* Where on the map it is; 0 for world data. */
int container_where(const container *c, location *out);
ref *container_ref(const container *c, uint64_t id);
void container_masks(world *w, container *c);        /* brings them up to date */

void container_dirty(world *w, container *c);
void object_dirty(world *w, object *o);
void pc_dirty(world *w, pc *p);

/* For loading: puts a stored reference in place, without undo or facts. */
err ref_restore(world *w, container *in, const ref *what, ref **out);
void container_discard(world *w, container *c);      /* unloading: forget it and all inside */
void container_hold(world *w, container *c);         /* takes its timers out of the heap; pc_enter starts them */

/* Timers (timer.c) --------------------------------------------------------- */

void timer_add(world *w, ref *r);
void timer_remove(world *w, ref *r);
ref *timer_first(const world *w);
/* Fires r's timer: clears it and queues the fact. */
err timer_fire(world *w, ref *r);

/* The map (chunk.c) -------------------------------------------------------- */

err chunk_get(world *w, const location *p, chunk **out);            /* loads or makes it */
chunk *chunk_loaded(const world *w, const location *p);
unsigned chunk_index(const location *p);
location chunk_location(const chunk *c, unsigned index);
void chunk_dirty(world *w, chunk *c);
/* Only when nothing in it is unsaved and nobody stands in it. */
void chunk_discard(world *w, chunk *c);

object *location_terrain(world *w, const chunk *c, unsigned index);
object *location_region(world *w, const chunk *c, unsigned index);
/* The location itself, whose record is made when it is first needed. */
err location_container(world *w, const location *p, container **out);
err location_restore(world *w, chunk *c, unsigned index, container **out);   /* for loading: the bare record */
err location_set_terrain(world *w, const location *p, object *o, vtable *mods);
err location_set_region(world *w, const location *p, object *o);
/* The terrain as a stored reference, so that it can hold values. */
err location_terrain_ref(world *w, const location *p, ref **out);
err location_blocks(world *w, const location *p, unsigned *blocks);

/* May a character step from a location? *to is where it would be. */
err step_allowed(world *w, const location *from, int dir, location *to, int *ok);

err pc_enter(world *w, pc *p, const location *at);                  /* into the world; its timers go on */
err pc_leave(world *w, pc *p);
void pc_remove(world *w, pc *p);                                   /* between commands: cannot fail, tells nobody */
err pc_move(world *w, pc *p, const location *to);

/* Sight and paths (sight.c) ------------------------------------------------ */

typedef struct seen { location at; uint32_t distance; } seen;
typedef struct seen_list { seen *v; size_t count, cap; } seen_list;
void seen_free(seen_list *l);
err seen_add(seen_list *l, const location *at, uint32_t distance);
/* Locations that an action reaches from a location. dir may be DIR_ALL. */
err sight_locations(world *w, const location *from, unsigned distance, int dir, seen_list *out);
err sight_between(world *w, const location *a, const location *b, int *yes);
/* The directions to walk, at most max; *n is 0 when there is no way. */
err sight_path(world *w, const location *a, const location *b, unsigned max, unsigned char *dirs, unsigned *n);

/* Activity (action.c) ------------------------------------------------------ */

void event_init(event *e);
void event_free(event *e);
/* Queues a fact, unless plainly nobody can hear it. Takes over key and the
 * values in e whether it works or not. */
err fact_push(world *w, event *e);
err fact_about_ref(world *w, uint32_t activity, const ref *r, const container *where);
/* A request: heard at once. *allowed is 0 if somebody cancelled it. */
typedef struct request {
  uint32_t activity;
  container *actor;                    /* a character */
  unsigned distance;
  int dir;
  uint64_t filter;                     /* tags, 0 for any */
  uint64_t target;                     /* a reference or character, 0 for an area */
  value data;                          /* still the caller's */
} request;
err request_run(world *w, const request *q, int *allowed);
/* Lets everybody hear the waiting facts, and what follows from them. */
err facts_run(world *w);
void facts_clear(world *w);
/* Runs fn as one command: marks, facts, commit or rollback. */
err world_command(world *w, uint64_t actor, uint64_t charge_to, err (*fn)(void *ctx), void *ctx);

#endif
