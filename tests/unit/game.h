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
void rounds(game *g, unsigned n);
void seconds(game *g, unsigned n);        /* of the server's time */

void arrive(game *g, client *c);          /* connects, up to the first question */
void sign_up(game *g, client *c, const char *name);
void sign_in(game *g, client *c, const char *name);      /* what follows depends */
/* Makes an account and a character of the same name, and plays it. */
void join(game *g, client *c, const char *people, const char *name);
pc *player(game *g, const char *name);
int64_t count_rows(game *g, const char *table);
int64_t ask_db(game *g, const char *sql);

#endif
