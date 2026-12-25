/* SPDX-License-Identifier: GPL-2.0-only */
#include "error.h"

#include <stdio.h>
#include <stdlib.h>

static const char *const err_names[ERR_COUNT] = {
  "ok", "out of memory", "limit reached", "bad argument", "not found",
  "already exists", "blocked", "full", "nested too deep", "denied", "busy",
  "system error", "database error", "corrupt data", "script error",
  "timed out", "closed"
};

const char *err_text(err e)
{
  if ((int)e < 0 || e >= ERR_COUNT) return "unknown error";
  return err_names[e];
}

#ifdef BUILD_DEBUG
void assert_failed(const char *what, const char *file, int line)
{
  fprintf(stderr, "assertion failed: %s (%s:%d)\n", what, file, line);
  fflush(stderr);
  abort();
}
#endif
