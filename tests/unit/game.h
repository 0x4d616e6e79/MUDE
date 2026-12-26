/* SPDX-License-Identifier: GPL-2.0-only */
/* A whole server in the test's process, and people who play on it. */
#ifndef MUD_TEST_GAME_H
#define MUD_TEST_GAME_H

#include "client.h"
#include "server.h"

typedef struct game { config cfg; server *v; buffer why; } game;

#define PASS "seven green teapots sing"

/* Everything is stored in the test's directory. Passwords are hashed quickly. */
void game_config(game *g);
/* A tiny world and one command or two, for tests that open it often. */
void small_content(game *g);
err game_open(game *g);
/* Checks the world, saves it, closes, and checks what is stored. */
void game_close(game *g);

/* Runs the server until the client has seen the text. 0 when that takes too long. */
int wait_for(game *g, client *c, const char *z);
/* Types a line and waits for an answer that contains the text. */
void expect(game *g, client *c, const char *line, const char *z);
/* Data and hang-ups take a moment to arrive, on macOS more than on Linux. */
void hang_up(game *g, client *c);         /* closes, and waits until the server noticed */
void both_here(const session *a, const session *b);      /* until lines of both can be read */
void rounds(game *g, unsigned n);
void seconds(game *g, unsigned n);        /* of the server's time */

void arrive(game *g, client *c);          /* connects, up to the first question */
void sign_up(game *g, client *c, const char *name);
void sign_in(game *g, client *c, const char *name);      /* what follows depends */
/* Makes an account and a character of the same name, and plays it. */
void join(game *g, client *c, const char *people, const char *name);
pc *player(game *g, const char *name);
#define CHARGEN "function chargen(session) local name = session:ask_name('Your name? ') return { name = name, start = { x = 0, y = 0, z = 0 }, " \
                "carries = { { 'coin', count = 3 }, 'bag', { 'purse', { value = 1 } } } } end"

/* A small world with things to carry, where characters choose their names. */
void bag_content(game *g);
void write_file(const game *g, const char *name, const char *text);     /* below content */
void enter_new(game *g, client *c, const char *name);                    /* from the menu */
void make_admin(game *g, const char *name);
void boss(game *g, client *c, const char *name);         /* an admin at the account menu */
void boss_plays(game *g, client *c, const char *name);   /* and in the world */
void plays(game *g, client *c, const char *name);
uint64_t total_of(const game *g, const char *object);
int wait_either(game *g, client *c, const char *a, const char *b);
/* Until what was changed is stored and nobody rests in memory any more. */
void settle(game *g);
void settle_log(game *g);
session *newest(const game *g);
int64_t count_rows(game *g, const char *table);
int64_t ask_db(game *g, const char *sql);
/* The answer as soon as it is want, or what it still is after a while: another
 * thread writes, and a busy disk takes its time. */
int64_t ask_until(game *g, const char *sql, int64_t want);

#endif
