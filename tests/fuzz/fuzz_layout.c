/* SPDX-License-Identifier: GPL-2.0-only */
/* Any text through every function that lays text out, with what must hold for
 * all of them: words are kept, and nothing is wider than it may be. */
#include "../unit/program.h"
#include "whole.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  stage g;
  buffer code;
  if (n < 2 || n > 300) return -1;
  buf_init(&code, MEM_GENERAL, 0);
  stage_basic(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 10000;
  layout_start(&code);
  layout_line(&code, (const char *)data + 2, n - 2, 1 + data[0] % 200u, data[1] % 12u);
  layout_try(&g, &code);
  buf_free(&code);
  stage_close(&g);
  return 0;
}
