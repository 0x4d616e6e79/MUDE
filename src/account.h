/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Accounts: their rows, the live record of everybody who is signed in, and
 * the brake on guessing passwords. DESIGN.md section 11.2.
 */
#ifndef MUD_ACCOUNT_H
#define MUD_ACCOUNT_H

#include "auth.h"
#include "config.h"
#include "db.h"
#include "world.h"

enum { LEVEL_PLAYER = 0, LEVEL_ADMIN = 100 };

/* One that is signed in. The level is always read from here, so a change
 * counts from the next command on. */
typedef struct account {
  link all;
  uint64_t id;
  char name[PLAYER_NAME_MAX + 1];
  int32_t level;
  int must_change;                     /* a one-time password */
  int64_t muted_until, created_at;
  int64_t seen_at;                     /* the sign-in before this one, 0 for none */
  uint64_t session;
} account;

typedef struct account_row {
  account a;                           /* link and session are not set */
  char hash[PASS_HASH_MAX];
  int64_t locked_until;                /* wall seconds, 0 no, -1 forever */
  char lock_reason[160];
} account_row;

/* Every account that nobody could sign in to, one line each. ERR_CORRUPT when
 * there is one. */
err account_check(db_conn *c, buffer *report);
/* ERR_NOT_FOUND when there is none. */
err account_named(db_conn *c, const char *name, size_t n, account_row *out);
err account_by_id(db_conn *c, uint64_t id, account_row *out);
int account_is_locked(const account_row *r, int64_t wall_now);

/* The brake ---------------------------------------------------------------- */

/* Failed sign-ins by name, whether there is such an account or not: a name
 * that is never slowed down would give away that it does not exist. */
typedef struct guess {
  struct guess *next;
  char name[PLAYER_NAME_MAX + 1];
  unsigned failures, running;          /* checks that are not over yet */
  uint64_t last_ms;
  int known;
} guess;

typedef struct brake { guess *first; size_t count; } brake;

#define BRAKE_NAMES_MAX 4096u
#define BRAKE_AT_ONCE 5u

/* Before a password is checked. ERR_DENIED while the name has to wait, with
 * the time that is left; ERR_BUSY when too many checks are running. */
err brake_begin(brake *b, const char *name, int known, uint64_t now_ms, uint64_t *wait_ms);
/* After it: ERR_OK, ERR_DENIED for a wrong password, else it did not count.
 * Returns the failures so far. */
unsigned brake_end(brake *b, const char *name, err result, uint64_t now_ms);
void brake_free(brake *b);

/* For the command line, while no server runs: makes the account an admin, or
 * creates it with a one-time password, which is then in password. */
err account_make_admin(db *d, const config *cfg, const char *name, char password[PASSWORD_MADE_MAX], buffer *why);

#endif
