/* SPDX-License-Identifier: GPL-2.0-only */
/* What a unit test sees. See DESIGN.md, section 18. */
#ifndef MUD_TEST_H
#define MUD_TEST_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "error.h"

enum {
  T_PLAIN = 0,
  T_SWEEP = 1,     /* --sweep reruns it with the 1st, 2nd, ... call failing */
  T_CRASHES = 2,   /* passes only if the runner reports a crash */
  T_HANGS = 4,     /* passes only if the runner reports a timeout */
  T_LEAKS = 8,     /* passes only if the runner reports a leak */
  T_FAILS = 16,    /* passes only if a check fails */
  T_LONG = 32,     /* allow much more time */
  T_WAITS = 64     /* sleeps nearly all the time, so four run in the place of one */
};

typedef struct test_case {
  const char *name;
  void (*fn)(void);
  int flags;
} test_case;

/* A test with a table: the function runs once for each row, every time in a
 * process of its own, and asks test_row() which one it is. Add it to flags. */
#define T_ROWS(n) ((int)(n) * 256)
size_t test_row(void);

/* Each suite ends with an entry whose name is NULL. suites.h lists them. */

void test_failed(const char *file, int line, const char *what);
void test_note(const char *what, unsigned long a, unsigned long b);
/* True while the fault sweep is running this test. */
int test_sweeping(void);
/* A path in a directory made for this test and removed after it. */
const char *test_path(const char *name);
/* The server that was built with these tests. */
const char *test_program(void);
/* Random numbers that --seed replays. */
uint64_t test_random(void);
uint64_t test_below(uint64_t n);

#define CHECK(x) do { if (!(x)) test_failed(__FILE__, __LINE__, #x); } while (0)
#define CHECK_U(a, b) do { unsigned long a_ = UL(a), b_ = UL(b); \
    if (a_ != b_) { test_note(#a " == " #b, a_, b_); test_failed(__FILE__, __LINE__, #a " == " #b); } } while (0)
#define CHECK_OK(e) do { err e_ = (e); \
    if (e_ != ERR_OK) { fprintf(stderr, "  got: %s\n", err_text(e_)); test_failed(__FILE__, __LINE__, #e); } } while (0)
#define CHECK_MEM(p, n, lit) do { \
    if ((n) != sizeof(lit) - 1 || memcmp((p), (lit), sizeof(lit) - 1) != 0) { \
      fprintf(stderr, "  got: \"%.*s\"\n", (int)(n), (const char *)(p)); \
      test_failed(__FILE__, __LINE__, #p " is " #lit); } } while (0)
/* Under the sweep an error is expected: run the cleanup and leave. */
#define TRY(e, cleanup) do { err try_ = (e); \
    if (try_ != ERR_OK) { if (!test_sweeping()) CHECK_OK(try_); goto cleanup; } } while (0)

#endif
