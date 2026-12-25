/* SPDX-License-Identifier: GPL-2.0-only */
/* Programs that nobody would write, made at random or from what a fuzzer sends,
 * and checks that hold for any text that is laid out. */
#ifndef MUD_TEST_PROGRAM_H
#define MUD_TEST_PROGRAM_H

#include "stage.h"

/* From here on the bytes decide, and then always the first choice. NULL: at random. */
void choose_from(const uint8_t *p, size_t n);
/* Statements, most of them protected, so that the next ones run too. tasks: some
 * go on after the command. */
void make_lines(buffer *out, unsigned n, int tasks);
void make_object(buffer *out, const char *head, int tasks);      /* it answers everything */
extern const char *const program_objects[3][2];                  /* path and head */
void check_whole(const world *w, const char *code);
/* Makes a program and lets Alice run it, ended by an error, by its limit after
 * cut thousand instructions, or by nothing. What fails must change nothing. */
void program_try(stage *g, buffer *code, unsigned lines, int cut, int at_end, int tasks);

/* Any number of texts between start and try. */
void layout_start(buffer *code);
void layout_line(buffer *code, const char *p, size_t n, unsigned width, unsigned other);
void layout_try(stage *g, buffer *code);

#define PRELUDE "local here = pc.location local there = here:neighbor('east') or here\n" \
  "local rat = here:find_one{ object = 'rat' } or here:create('rat') local npc = rat.contents\n" \
  "local bag = pc:find_one{ object = 'bag' } or pc:create('bag')\nlocal v1, v2, v3, v4, v5, v6\n" \
  "local function thing() return pc:find_one{ object = 'thing' } or pc:create('thing') end\n" \
  "local function try(f, ...) local ok, a = pcall(f, ...) if ok then return a end end\n"

#endif
