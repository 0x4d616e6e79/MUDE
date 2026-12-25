/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What a connection goes through before and after play: signing in, making an
 * account, and the account menu. DESIGN.md section 11.
 */
#ifndef MUD_SIGNIN_H
#define MUD_SIGNIN_H

#include "account.h"
#include "audit.h"
#include "character.h"
#include "net.h"

#define VISITOR_CHARACTERS 100u

/* The person at the other end of a session; session.user. */
typedef struct visitor {
  account *acc;                        /* signed in as, or NULL */
  character *c;                        /* plays it, or NULL */
  uint64_t used_ms, looked_ms;         /* of the time to sign in, and when that was counted last */
  char name[PLAYER_NAME_MAX + 1];      /* what was typed for the account */
  char pass[PASSWORD_BYTES];           /* the first of two; wiped after the second */
  size_t pass_len;
  character_row rows[VISITOR_CHARACTERS];     /* as the menu showed them */
  size_t row_count;
  uint64_t deleting, deleting_ms;      /* a character whose end is being stored */
  char deleted[PLAYER_NAME_MAX + 1];
  uint64_t proven_ms;                  /* when the password was last given on this session */
  void (*proved)(void *ctx, session *s, int ok);
  void *prove_ctx;
} visitor;

#define MOTD_MAX 1000u

typedef struct signin {
  const config *cfg;
  network *net;
  db *d;
  auth *hasher;
  audit *log;
  characters *cs;
  brake guesses;
  link live;                           /* accounts that are signed in */
  int closed;                          /* maintenance: only admins may sign in */
  char closed_text[MOTD_MAX + 1], motd[MOTD_MAX + 1];
  void *ctx;                           /* the layer above */
  void (*chargen)(void *ctx, session *s);
  void (*play)(void *ctx, session *s, uint64_t char_id);
  void (*take_up)(void *ctx, session *s, character *c);     /* plays one that is in the world already */
  void (*let_go)(void *ctx, session *s);                    /* its character stays, without a player */
  void (*admin_help)(void *ctx, session *s);
} signin;

void signin_init(signin *sn);
void signin_free(signin *sn);
visitor *visitor_of(const session *s);

void signin_open(signin *sn, session *s);        /* greets, and asks for a name */
void signin_closed(signin *sn, session *s);      /* the session is about to go */
void signin_menu(signin *sn, session *s);        /* back at the account menu */
void signin_tick(signin *sn, uint64_t now_ms);
/* A line that began with @ and was not a command for this account. */
void signin_refused(signin *sn, session *s, const char *p, size_t n);
/* Asks for the password once more, before the questions that are open. done is
 * called once, unless the session ends while the password is being checked. */
void signin_prove(signin *sn, session *s, void (*done)(void *ctx, session *s, int ok), void *ctx);
/* What an account may do depends on this; called after a change of its level. */
void signin_level(signin *sn, account *a, int32_t level);
account *signin_live(const signin *sn, uint64_t account_id);

#endif
