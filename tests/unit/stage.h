/* SPDX-License-Identifier: GPL-2.0-only */
/* A small game for tests: a world, scripts from memory and two players with
 * terminals that only collect what they are sent. */
#ifndef MUD_TEST_STAGE_H
#define MUD_TEST_STAGE_H

#include "script.h"
#include "test.h"

typedef struct stage {
  config cfg;
  world w;
  script *s;
  pc who[2];
  session at[2];
  char sub[2][64];
  int open;
  buffer problems, seen;
  unsigned left;                  /* players who asked to leave */
  unsigned paid[2];               /* how often each was charged for a timer or a task */
} stage;

#define ALICE 0
#define BOB 1

err stage_open(stage *g);                        /* with no content */
void stage_close(stage *g);                      /* checks the world first */
void stage_file(stage *g, const char *path, const char *text);
void stage_lines(stage *g, const char *path, const char *const *lines);
err stage_load(stage *g);                        /* all files, then the players enter */
void stage_must_load(stage *g);
/* What Alice sees after typing a line, without the prompt. */
const char *type(stage *g, const char *line);
const char *type_as(stage *g, int who, const char *line);
const char *seen_by(stage *g, int who);          /* since the last look */
void pass_time(stage *g, uint64_t ms);
extern const char stage_thing[];                          /* the text of objects/thing.lua */
/* A few objects - thing, bag, rat, floor - and both players. */
void stage_basic(stage *g);
/* Alice runs a piece of Lua as a command, with pc and args. */
const char *stage_run(stage *g, const char *code);
/* The newest lines of the script log, for a failed check. */
void script_said(void);
#define CHECK_SEES(text, part) do { const char *t_ = (text); if (!strstr(t_, (part))) { \
    fprintf(stderr, "  seen: %s\n", t_); script_said(); test_failed(__FILE__, __LINE__, #part " is seen"); } } while (0)
#define CHECK_TEXT(text, want) do { const char *t_ = (text); if (strcmp(t_, (want)) != 0) { \
    fprintf(stderr, "  seen: %s\n", t_); script_said(); test_failed(__FILE__, __LINE__, "sees " #want); } } while (0)

#endif
