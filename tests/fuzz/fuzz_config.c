/* SPDX-License-Identifier: GPL-2.0-only */
#include "config.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  config c;
  buffer problems;
  config_defaults(&c);
  buf_init(&problems, MEM_GENERAL, 1u << 20);
  if (config_read_text(&c, (const char *)data, n, &problems) != ERR_OK) ASSERT(problems.len > 0 || buf_err(&problems) != ERR_OK);
  buf_free(&problems);
  return 0;
}
