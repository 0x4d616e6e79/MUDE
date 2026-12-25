/* SPDX-License-Identifier: GPL-2.0-only */
/* Admin commands: every line gets its @, so that no time is lost on others. */
#include "whole.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  static whole w;
  const char *p = (const char *)data, *end = p + n;
  int alive = 1, lines;
  if (!w.g.v) whole_new(&w, 1);
  if (n > 1000) return -1;
  for (lines = 0; p < end && alive && lines < 8; lines++) {
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    size_t len = (size_t)((nl ? nl : end) - p);
    char line[1002];
    line[0] = '@';
    memcpy(line + 1, p, len);
    if (len == 3 && memcmp(p, "yes", 3) == 0) alive = whole_type(&w, "yes", 3); else alive = whole_type(&w, line, len + 1);
    p += len + 1;
  }
  if (alive) alive = whole_type(&w, "", 0);               /* a question that is still open */
  whole_check(&w, alive);
  return 0;
}
