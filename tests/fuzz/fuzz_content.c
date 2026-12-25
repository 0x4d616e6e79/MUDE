/* SPDX-License-Identifier: GPL-2.0-only */
/* A file of the game with any text. It is good or refused, now as when the
 * server starts, and using it does no harm. */
#include "../unit/stage.h"
#include "whole.h"

#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  static const char *const files[][2] = {
    { "objects/x.lua", "object { id = 'x' }" }, { "commands/x.lua", "function cmd_x(pc) end" }, { "lib/x.lua", "return 1" },
    { "chargen.lua", "function chargen(s) end" }, { "prompt.lua", "function prompt(pc) return '> ' end" }
  };
  const char *path;
  stage g;
  buffer text;
  err e[2];
  int k;
  if (n < 1 || n > 3000 || memchr(data + 1, 0, n - 1)) return -1;
  path = files[data[0] % ARRAY_LEN(files)][0];
  buf_init(&text, MEM_GENERAL, 0);
  buf_add(&text, (const char *)data + 1, n - 1);
  buf_add_c(&text, 0);
  stage_basic(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 200000;
  for (k = 0; k < (int)ARRAY_LEN(files); k++) stage_file(&g, files[k][0], files[k][1]);
  stage_file(&g, "commands/go.lua", "function cmd_go(pc) end");      /* so that nobody else takes the word */
  CHECK_OK(script_load(g.s, NULL, 1, &g.problems));
  stage_file(&g, path, text.data);
  for (k = 0; k < 2; k++) {
    buf_clear(&g.problems);
    e[k] = script_load(g.s, path, k, &g.problems);
    buf_add_c(&g.problems, 0);
    if (e[k] != ERR_OK && !strstr(g.problems.data, path)) { fprintf(stderr, "  no reason: %s\n", g.problems.data); abort(); }
  }
  if (e[0] != e[1] && e[0] != ERR_LIMIT && e[0] != ERR_TIMEOUT) { fprintf(stderr, "  %s, then %s\n", err_text(e[0]), err_text(e[1])); abort(); }
  if (e[1] != ERR_OK) stage_file(&g, path, files[data[0] % ARRAY_LEN(files)][1]);      /* everything is loaded once more below */
  (void)type(&g, "x north 5");
  (void)type(&g, "q");
  (void)stage_run(&g, "local x = pc:create('x') pc:tell(x.name, x.contents) pc:tell(use('lib/x')) pc:act('a') x.count = 1 x:after(1)");
  pass_time(&g, 2000);
  buf_free(&text);
  stage_close(&g);
  return 0;
}
