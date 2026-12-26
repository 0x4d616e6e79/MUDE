/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Player characters: making them, bringing stored ones into the world, and
 * keeping those who have left in memory until they are safely stored.
 */
#ifndef MUD_CHARACTER_H
#define MUD_CHARACTER_H

#include "account.h"
#include "session.h"
#include "store.h"
#include "world.h"

typedef struct character {
  pc p;                          /* first: a pc in the world is one of these */
  uint64_t lost_ms;              /* since when nobody is connected, 0 if somebody is */
  int leaving;                   /* asked for by a script, done between commands */
  link rest;                     /* away, but not yet stored */
} character;

character *character_of(pc *p);

typedef struct characters {
  world *w;
  db *d;
  store *s;
  link resting;
} characters;

void characters_init(characters *cs, world *w, db *d, store *s);
/* Forgets everybody. Nobody may be in the world any more. */
void characters_free(characters *cs);
/* Forgets those who rest and are stored. */
void characters_tidy(characters *cs);

typedef struct character_plan {
  str *name;
  location start;
  uint32_t version;
  const supply *supplies;
  uint32_t supply_count;
  const account *owner;
  session *user;
} character_plan;

/* Makes a character and everything it starts with, and puts it in the world,
 * as one command. ERR_EXISTS if the name is taken. */
err character_make(characters *cs, const character_plan *plan, character **out);
/* Brings a character of this account into the world where it left. ERR_CORRUPT
 * when it or the place cannot be read. */
err character_play(characters *cs, const account *owner, uint64_t char_id, session *user, character **out);
/* Takes it out of the world. Whatever its scripts were waiting for must have
 * ended. It stays in memory until it is stored. */
void character_leave(characters *cs, character *c);
/* Deletes one that is not in the world, with everything it has. It is over
 * when character_is_gone says so. */
err character_delete(characters *cs, uint64_t account_id, uint64_t char_id);
int character_is_gone(characters *cs, uint64_t char_id);

/* The one of this account that is in the world, or NULL. */
character *character_playing(const characters *cs, uint64_t account_id);
/* 1 when nobody has the name. When that cannot be found out: 0. */
int character_name_free(const characters *cs, const char *p, size_t n);

/* For administration ------------------------------------------------------- */

/* Every stored character that could not be played, one line each. ERR_CORRUPT
 * when there is one. The containers are store_check's. */
err character_check(db_conn *c, buffer *report);

typedef struct character_info {
  uint64_t id, account_id;
  char name[PLAYER_NAME_MAX + 1];
  location at;
  int64_t played_at;
  int online;
} character_info;
/* By name, stored or not. ERR_NOT_FOUND when there is none. */
err character_named(const characters *cs, const char *p, size_t n, character_info *out);
/* One that is in the world, or resting, or stored: it then rests. */
err character_fetch(characters *cs, uint64_t account_id, uint64_t char_id, character **out);
/* These are stored with the next batch. The caller has checked that the name
 * is free, that the account exists and that the place is one. */
err character_rename(characters *cs, character *c, const char *p, size_t n);
void character_give_to(characters *cs, character *c, uint64_t account_id);     /* one that rests */
void character_put_at(characters *cs, character *c, const location *at);        /* one that rests */

typedef struct character_row { uint64_t id; char name[PLAYER_NAME_MAX + 1]; int64_t played_at; } character_row;
/* All of an account, stored or not, at most max. */
err characters_of(const characters *cs, uint64_t account_id, character_row *out, size_t max, size_t *n);

#endif
