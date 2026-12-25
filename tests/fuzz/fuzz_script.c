/* SPDX-License-Identifier: GPL-2.0-only */
/* Programs of the whole script API: the bytes choose from the grammar of the
 * random tests, so that the fuzzer looks for programs and not for Lua. */
#include "../unit/program.h"
#include "whole.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  stage g;
  buffer code;
  size_t k, head = n / 3;
  unsigned i;
  if (n < 12 || n > 1500) return -1;
  buf_init(&code, MEM_GENERAL, 0);
  stage_basic(&g);
  /* A third for the objects that answer what happens, the rest for two programs. */
  choose_from(data + 4, head);
  for (k = 0; k < ARRAY_LEN(program_objects); k++) {
    if (data[0] & (1u << k)) { make_object(&code, program_objects[k][1], data[0] >> 7); stage_file(&g, program_objects[k][0], code.data); }
    else stage_file(&g, program_objects[k][0], program_objects[k][1]);
  }
  CHECK_OK(script_load(g.s, NULL, 1, &g.problems));
  g.w.now_ms += 1000;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 200000;
  choose_from(data + 4 + head, n - 4 - head);
  for (i = 0; i < 2; i++) program_try(&g, &code, 1 + data[1 + i] % 8u, data[3] % 4 == 1 ? 1 + data[3] / 4 : 0, data[3] % 4 == 2, data[0] >> 7);
  choose_from(NULL, 0);
  buf_free(&code);
  stage_close(&g);
  return 0;
}
