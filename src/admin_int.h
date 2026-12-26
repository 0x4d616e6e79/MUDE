/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared by the admin_*.c files only. */
#ifndef MUD_ADMIN_INT_H
#define MUD_ADMIN_INT_H

#include "admin.h"
#include "platform_time.h"
#include "textfmt.h"

/* A command in the tables. words counts what follows the noun and the verb. */
enum {
  A_VIEW = 1,                          /* changes nothing and leaves no entry */
  A_ASK = 2,                           /* C: shows what it will do and asks */
  A_PASS = 4,                          /* P: asks for the password */
  A_PLAY = 8,                          /* needs a character in the world */
  A_REST = 16,                         /* the last word goes on to the end of the line */
  A_LONG = 32,                         /* the session need not wait for it */
  A_SECRET = 64,                       /* the answer holds a password: nobody who watches sees it */
  A_ANYWAY = 128                       /* stores nothing, so it works while saving fails */
};

typedef struct op op;
typedef struct admin_command {
  const char *noun, *verb;             /* verb NULL: there is none */
  unsigned flags, least, most;
  const char *words, *what, *example;
  /* Reads the words and finds what they name; changes nothing. It runs again
   * after every wait, and must then put the same into effect. What op_say adds
   * is shown before the question. ERR_ARG, ERR_NOT_FOUND and ERR_EXISTS are
   * mistakes in typing and leave no entry. */
  err (*prepare)(op *o);
  void (*run)(op *o);                  /* ends the op, at once or later */
} admin_command;

/* Tables end with a NULL noun. */
extern const admin_command help_commands[], server_commands[], people_commands[], net_commands[], world_commands[], script_commands[];

#define OP_WORDS 8u

struct op {
  link all;
  admin *a;
  const admin_command *cmd;
  int phase;
  uint64_t session, account;
  char who[PLAYER_NAME_MAX + 1], from[NET_ADDR_TEXT];
  net_addr addr;
  char *line;                          /* after the noun and the verb */
  size_t len;
  cell word[OP_WORDS];
  size_t words;
  int agreed;                          /* yes was typed for just this effect */
  int waits;                           /* the session waits for it */
  uint64_t begun_ms;
  int64_t entry;                       /* in the audit log, 0 while there is none */
  int last, noted;                         /* the entry has its outcome */
  buffer effect;                       /* what will happen, and in the audit log what it happens to */
  buffer out;                          /* the answer */
  rider ride;
  void (*ride_put)(void *ctx, db_job *j);
  void (*after)(op *o);
  const char *refusal;                 /* what it means when a statement changes nothing */
  int view;                            /* prepare found out that nothing changes this time */
  err read;                            /* how the loader's work ended */

  /* What prepare found. */
  account_row row, other;
  character_info c;
  location at;
  int has_at;
  uint64_t id;
  int64_t number, until;
  uint32_t object;                     /* its number */
  config changed;
  ban range;
  char name[PLAYER_NAME_MAX + 1];
  char made[PASSWORD_MADE_MAX];
  cell find[2];

  /* What takes too long for one go: a step each tick, until it ends the op or sets it to NULL. */
  void (*step)(op *o);
  struct map_run *maps;                /* @map ... all */
  err result;                          /* what op_ride ends it with: some of it may have failed */
};
void map_run_free(struct map_run *m);

/* admin.c: how an op goes on and ends -------------------------------------- */

session *op_session(const op *o);      /* NULL when it is gone */
/* Adds a line to the answer and returns e. */
err op_say(op *o, err e, const char *fmt, ...);
/* The op is over. Its outcome goes into the audit log, the answer to the admin. */
void op_end(op *o, err e);
/* Changes the world as one command, and ends when that is stored. */
void op_world(op *o, uint64_t actor, err (*fn)(void *ctx));
/* The same for what was changed between commands; o->after may be set. put adds statements to the batch, or is NULL. */
void op_ride(op *o, void (*put)(void *ctx, db_job *j), int first);
/* Changes the database only. NULL when there is no memory; the op is then over.
 * last: this is all of it, so the outcome is stored with it. */
db_job *op_job(op *o);
void op_commit(op *o, db_job *j, int last, void (*after)(op *o));
/* On the loader thread; the report becomes the answer. after may be NULL. */
void op_load(op *o, err (*work)(db_job *j, db_conn *c), void (*after)(op *o));
/* A one-time password in o->made, and its hash in o->row.hash, then after. */
void op_password(op *o, void (*after)(op *o));
/* 1 when nothing can be stored at the moment; the op is then over. */
int op_store_fails(op *o);

/* Reading words. All of them say what is wrong. */
int word_is(const op *o, size_t i, const char *z);
err word_account(op *o, size_t i, account_row *out);
err word_character(op *o, size_t i, character_info *out);      /* me works */
err word_number(op *o, size_t i, int64_t low, int64_t high, int64_t *out);
err word_duration(op *o, size_t i, int64_t *sec);              /* -1 forever */
int duration_parse(const char *p, size_t n, int64_t *sec);
err word_session(op *o, size_t i, session **out);              /* a number or a character */
err word_ref(op *o, size_t i, uint64_t *out);
err word_object(op *o, size_t i, object **out);
/* here, x y z, or nothing if that may be left out, which means here. */
err word_place(op *o, size_t i, location *out);
err op_place_fails(op *o, err e);        /* says why a chunk is not there */
err no_word(op *o, size_t i);          /* nothing may follow */
/* What an admin does to others only. */
err not_oneself(op *o, uint64_t account_id);
void until_text(int64_t until, char out[TIME_TEXT_MAX]);
int64_t until_of(int64_t duration);    /* 0 for none, -1 for forever */

/* Writing. cells of a table are ended by \t and rows by \n. */
void add_escaped(buffer *out, const char *p, size_t n);        /* markup and line ends lose their meaning */
void add_escaped_lines(buffer *out, const char *p, size_t n);  /* but line ends stay */
void add_table(op *o, const char *headers, const char *rows, size_t n);
void add_place(buffer *out, const location *at);
/* One reference in a line, and all that is in a container, one line each. */
void add_ref(buffer *out, const ref *r);
void add_contents(buffer *out, const world *w, const container *c);
/* For %lu session%s */
#define MANY(n) UL(n), (n) == 1 ? "" : "s"
void add_age(buffer *out, uint64_t sec);                       /* 3 days 4 hours */

/* The session of a character's player or of an account; NULL when there is none. */
session *session_of_account(const admin *a, uint64_t account_id);
int people_online(const admin *a);
void tell_all(admin *a, const char *p, size_t n);
void end_account_session(admin *a, uint64_t account_id, const char *why);
/* Nobody goes on watching or tracing who may not do it any more. */
void check_watchers(admin *a);

/* admin_server.c */
void backup_look(admin *a);            /* what is there already */
void backup_start(admin *a, op *o);    /* o is NULL for the daily one */
void server_tick(admin *a, uint64_t now_ms);

#endif
