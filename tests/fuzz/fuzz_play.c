/* SPDX-License-Identifier: GPL-2.0-only */
/* What a player sends while playing: from bytes to lines, lines to commands,
 * commands to arguments and things, and the scripts behind them. */
#include "whole.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  static whole w;
  if (!w.g.v) whole_new(&w, 0);
  if (n > 2000) return -1;
  whole_check(&w, whole_type(&w, (const char *)data, n));
  return 0;
}
