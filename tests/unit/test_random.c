/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Programs that nobody would write. A grammar of the whole script API makes
 * them, mostly sensible and never quite, with handlers that answer every change
 * by making more. Each row makes others, and --seed makes them again.
 *
 * What fails must leave the world exactly as it was, whether it fails by itself,
 * at its end, or wherever its instructions run out. What works must leave a
 * world that holds together, and that is the same after a restart.
 */
#include "stage.h"

#include <stdlib.h>

#include "dump.h"
#include "game.h"
#include "log.h"
#include "platform_time.h"
#include "program.h"

static void programs(int tasks)
{
  stage g;
  buffer code;
  unsigned i;
  size_t k;
  buf_init(&code, MEM_GENERAL, 0);
  stage_basic(&g);
  if (test_below(5)) for (k = 0; k < ARRAY_LEN(program_objects); k++) { make_object(&code, program_objects[k][1], tasks); stage_file(&g, program_objects[k][0], code.data); }
  else for (k = 0; k < ARRAY_LEN(program_objects); k++) stage_file(&g, program_objects[k][0], program_objects[k][1]);
  buf_clear(&g.problems);
  if (script_load(g.s, NULL, 1, &g.problems) != ERR_OK) { buf_add_c(&g.problems, 0); fprintf(stderr, "%s\n%s\n", code.data, g.problems.data); CHECK(0); }
  g.w.now_ms += 1000;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 50;
  for (i = 0; i < 20; i++) {
    const int cut = test_below(3) == 0;
    program_try(&g, &code, 2 + (unsigned)test_below(12), cut ? 1 + (int)test_below(30) : 0, !cut && test_below(3) == 0, tasks);
  }
  CHECK(mem_used(MEM_LUA) < 64u << 20);
  buf_free(&code);
  stage_close(&g);
}

/* A whole server: what the programs did is the same after a restart. */
static void t_stored(void)
{
  game g;
  client c;
  buffer code, before, after, places;
  const idnode *n;
  unsigned i;
  size_t k;
  buf_init(&code, MEM_GENERAL, 0);
  buf_init(&before, MEM_GENERAL, 0);
  buf_init(&after, MEM_GENERAL, 0);
  buf_init(&places, MEM_GENERAL, 0);
  bag_content(&g);
  for (k = 0; k < ARRAY_LEN(program_objects); k++) write_file(&g, program_objects[k][0], program_objects[k][1]);
  write_file(&g, "commands/go.lua", "command {} function cmd_go(pc) pc:tell('Nothing.') end");
  write_file(&g, "chargen.lua", "function chargen(session) return { name = 'Alice', start = { x = 0, y = 0, z = 0 }, carries = { 'bag', 'thing', { 'thing', count = 3 } } } end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "alice");
  expect(&g, &c, "1", "Here you are.");
  for (i = 0; i < 12; i++) {
    buf_clear(&code);
    buf_add_z(&code, "command {}\nfunction cmd_go(pc, args)\n" PRELUDE);
    make_lines(&code, 3 + (unsigned)test_below(12), 0);
    buf_add_z(&code, "pc:tell('Finished.')\nend\n");
    buf_add_c(&code, 0);
    write_file(&g, "commands/go.lua", code.data);
    buf_clear(&after);
    if (script_load(server_admin(g.v)->scripts, "commands/go.lua", 1, &after) != ERR_OK) { fprintf(stderr, "%s\n%.*s\n", code.data, (int)after.len, after.data); CHECK(0); }
    buf_clear(&c.in);
    SEND(&c, "go\r\n");
    for (k = 0; k < 1500 && !c.eof && !client_saw(&c, "Finished.") && !client_saw(&c, "wrong"); k++) {
      client_read(&c);
      if (!client_saw(&c, "Finished.") && client_saw(&c, "for more")) { buf_clear(&c.in); SEND(&c, "q\r\n"); }
      server_round(g.v, 2);
    }
    if (client_saw(&c, "for more")) SEND(&c, "q\r\n");
    if (c.eof) {                               /* too much to send: cut off, and may come back */
      client_close(&c);
      sign_in(&g, &c, "alice");
      SEND(&c, "1\r\n");
      CHECK(wait_either(&g, &c, "Here you are.", "Unknown command."));      /* the second if Alice is still there */
    } else if (!client_saw(&c, "Finished.") && !client_saw(&c, "wrong")) { fprintf(stderr, "%s\n  no answer: %.*s\n", code.data, (int)c.in.len, c.in.data); CHECK(0); }
    seconds(&g, 1);
    check_whole(server_world(g.v), code.data);
  }
  settle(&g);
  buf_clear(&before);
  world_dump(server_world(g.v), 0, &before);
  for (n = idmap_next(&server_world(g.v)->chunks, NULL); n; n = idmap_next(&server_world(g.v)->chunks, n)) {
    const chunk *ch = (const chunk *)(const void *)n;
    location p = chunk_location(ch, 0);
    buf_add(&places, (const char *)&p, sizeof p);
  }
  client_close(&c);
  game_close(&g);
  CHECK_OK(game_open(&g));
  write_file(&g, "commands/go.lua", "command {} function cmd_go(pc) end");
  sign_in(&g, &c, "alice");
  expect(&g, &c, "1", "Here you are.");
  for (k = 0; k < places.len; k += sizeof(location)) {
    chunk *ch;
    location p;
    memcpy(&p, places.data + k, sizeof p);
    CHECK_OK(chunk_get(server_world(g.v), &p, &ch));
    CHECK(!ch->broken);
  }
  buf_clear(&after);
  world_dump(server_world(g.v), 0, &after);
  CHECK(same_dump(&before, &after));
  client_close(&c);
  game_close(&g);
  buf_free(&code);
  buf_free(&before);
  buf_free(&after);
  buf_free(&places);
}

static void random_text(buffer *b)
{
  static const char *const pieces[] = { "{red}", "{/}", "{bold}", "{{", "{", "}", "{none}", "{on blue}", "{#ff8800}", " ", " ", "  ", "a", "word", "longerword", "x-y", "tab\there", "\xe6\x97\xa5\xe6\x9c\xac",
    "\xc3\xa4", "e\xcc\x81", "\xf0\x9f\x98\x80", "\xff", "\xe2\x82", "\r", "\033[31m", "\177", "\n", "\n\n", ".", "'", "\"", "\\", "{style name}", "{b", "\xe2\x80\x8b", "\xe2\x80\xae", "\xc2\xa0" };
  size_t n = (size_t)test_below(test_below(4) ? 12 : 80);
  while (n--) buf_add_z(b, pieces[test_below(test_below(3) ? 20 : ARRAY_LEN(pieces))]);
}

static void t_layout(void)
{
  stage g;
  buffer code, words;
  size_t i;
  buf_init(&code, MEM_GENERAL, 0);
  buf_init(&words, MEM_GENERAL, 0);
  stage_basic(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 10000;
  layout_start(&code);
  for (i = 0; i < 12; i++) {
    unsigned width = 1 + (unsigned)test_below(test_below(3) ? 30 : 100);
    buf_clear(&words);
    random_text(&words);
    layout_line(&code, words.data, words.len, width, (unsigned)test_below(12));
  }
  layout_try(&g, &code);
  buf_free(&code);
  buf_free(&words);
  stage_close(&g);
}

static void t_programs(void) { programs(0); }
static void t_tasks(void) { programs(1); }

const test_case suite_random[] = {
  { "programs", t_programs, T_ROWS(300) },
  { "tasks", t_tasks, T_ROWS(200) },
  { "stored", t_stored, T_ROWS(150) },
  { "layout", t_layout, T_ROWS(200) },
  { NULL, NULL, 0 }
};
