/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Passwords: what a good one is, and the thread that hashes them, because one
 * hash takes a noticeable part of a second. Passwords are wiped after use and
 * never logged. DESIGN.md section 11.2.
 */
#ifndef MUD_AUTH_H
#define MUD_AUTH_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"
#include "platform_net.h"

#define PASSWORD_MIN 12u                /* characters */
#define PASSWORD_MAX 128u
#define PASSWORD_BYTES (4u * PASSWORD_MAX)
#define PASS_HASH_MAX 160u              /* argon2's encoded form: settings, salt, hash */
#define PASSWORD_MADE_MAX 24u
#define AUTH_NAME_MAX 24u

/* NULL when the password may be used, or else what is wrong with it. */
const char *password_problem(const char *p, size_t n, const char *name);
/* A one-time password that is easy to read out. */
err password_make(char out[PASSWORD_MADE_MAX]);
/* Hashes at once. Slow: only for the command line. */
err password_hash(const char *p, size_t n, uint32_t memory_kb, uint32_t passes, char out[PASS_HASH_MAX]);

/* Whether a stored hash is one at all. */
int password_hash_valid(const char *hash);

typedef struct auth auth;

typedef struct auth_job {
  char pass[PASSWORD_BYTES];
  size_t pass_len;
  /* Checking: what it must match. Empty means that there is no such account;
   * that takes as long and is always wrong. Setting: the old one, or empty. */
  char hash[PASS_HASH_MAX];
  int set;                              /* a new password */
  uint32_t memory_kb, passes;
  /* ERR_OK, ERR_DENIED for a wrong password, ERR_EXISTS when the new one is
   * the old one. Anything else: it could not be done, so the answer is no. */
  err result;
  char fresh[PASS_HASH_MAX];            /* a hash to be stored from now on, or empty */
  void (*done)(void *ctx, struct auth_job *j);    /* on the main thread */
  void *ctx;
  /* The caller's notes: who it is about, even if the session is gone. */
  uint64_t session, account_id;
  int what;
  char name[AUTH_NAME_MAX];
  net_addr addr;
  char addr_text[NET_ADDR_TEXT];
} auth_job;

err auth_open(auth **out, wake_pipe *wake);
void auth_close(auth *a);               /* outcomes that still wait are dropped */
auth_job *auth_job_new(void);
void auth_job_free(auth_job *j);        /* wipes it */
/* Hands the job over. ERR_BUSY when too many wait; it is then still the caller's. */
err auth_send(auth *a, auth_job *j);
size_t auth_waiting(const auth *a);     /* handed over, and not back yet */
/* Calls done for what has come back; returns how many. */
unsigned auth_results(auth *a);

#endif
