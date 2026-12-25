/* SPDX-License-Identifier: GPL-2.0-only */
/* What the test runner gives to tests, for a fuzzer that has none. */
#include <stdlib.h>

#include "../unit/test.h"
#include "platform_file.h"
#include "platform_time.h"
#include "whole.h"


void test_failed(const char *file, int line, const char *what)
{
  fprintf(stderr, "  %s:%d: failed: %s\n", file, line, what);
  abort();                                                /* so that the fuzzer keeps the input */
}

void test_note(const char *what, unsigned long a, unsigned long b) { fprintf(stderr, "  %s: %lu and %lu\n", what, a, b); }
int test_sweeping(void) { return 0; }
uint64_t test_below(uint64_t n) { (void)n; return 0; }                    /* what the fuzzer does must not depend on chance */

const char *test_path(const char *name)
{
  static char dir[200], out[8][600];
  static int next;
  static uint64_t mine;                                   /* different in every process */
  char *p = out[next = (next + 1) % 8];
  if (!mine) mine = time_mono_us();
  (void)snprintf(dir, sizeof dir, "build/fuzz-%lu/%lu", UL(mine), whole_worlds);
  (void)dir_make(dir);
  (void)snprintf(p, sizeof out[0], "%s/%s", dir, name);
  return p;
}
