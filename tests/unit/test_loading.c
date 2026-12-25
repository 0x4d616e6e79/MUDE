/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Loading scripts: whatever is accepted while the server runs must also load
 * when it starts again, and what is refused leaves no trace.
 */
#include "stage.h"

#include <stdlib.h>

#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "textfmt.h"

static void has_loaded(stage *g, const char *path)
{
  buf_clear(&g->problems);
  if (script_load(g->s, path, 1, &g->problems) == ERR_OK) return;
  fprintf(stderr, "  %.*s", (int)g->problems.len, g->problems.data ? g->problems.data : "");
  CHECK(0);
}

static void now_loads(stage *g, const char *path, const char *text) { stage_file(g, path, text); has_loaded(g, path); }

/* Refused, by the check and for real, and for this reason. */
static void not_now(stage *g, const char *path, const char *why)
{
  int commit;
  for (commit = 0; commit < 2; commit++) {
    buf_clear(&g->problems);
    if (script_load(g->s, path, commit, &g->problems) == ERR_OK) { fprintf(stderr, "  loaded: %s\n", path); CHECK(0); }
    buf_add_c(&g->problems, 0);
    CHECK_SEES(g->problems.data, why);
  }
}

static void remove_it(const char *path)
{
  char full[200];
  (void)snprintf(full, sizeof full, "content/%s", path);
  CHECK_OK(file_remove(test_path(full)));
}

/* A server that starts with the same files. */
static void starts_again(stage *g) { has_loaded(g, NULL); }

/* Words -------------------------------------------------------------------- */

static void t_words(void)
{
  stage g;
  stage_basic(&g);
  now_loads(&g, "commands/walk.lua", "command { aliases = { 'march', 'stroll' } } function cmd_walk(pc) pc:tell('walk') end");
  /* A new file whose own name is another's alias. */
  stage_file(&g, "commands/march.lua", "function cmd_march(pc) pc:tell('march') end");
  not_now(&g, "commands/march.lua", "'march' is already used by commands/walk.lua");
  not_now(&g, NULL, "'march' is already used by commands/walk.lua");
  CHECK_TEXT(type(&g, "march"), "walk");
  /* The other way round, and alias against alias. */
  remove_it("commands/march.lua");
  stage_file(&g, "commands/trot.lua", "command { aliases = { 'walk' } } function cmd_trot() end");
  not_now(&g, "commands/trot.lua", "'walk' is already used by commands/walk.lua");
  stage_file(&g, "commands/trot.lua", "command { aliases = { 'stroll' } } function cmd_trot() end");
  not_now(&g, "commands/trot.lua", "'stroll' is already used by commands/walk.lua");
  /* A word that walk gives up is free at once, and one it takes back is not. */
  now_loads(&g, "commands/walk.lua", "command { aliases = { 'march' } } function cmd_walk(pc) pc:tell('walk') end");
  has_loaded(&g, "commands/trot.lua");
  stage_file(&g, "commands/walk.lua", "command { aliases = { 'march', 'stroll' } } function cmd_walk(pc) pc:tell('walk') end");
  not_now(&g, "commands/walk.lua", "'stroll' is already used by commands/trot.lua");
  /* A command whose file is gone needs no words. */
  remove_it("commands/trot.lua");
  has_loaded(&g, "commands/trot.lua");
  has_loaded(&g, "commands/walk.lua");
  CHECK_TEXT(type(&g, "stroll"), "walk");
  starts_again(&g);
  stage_close(&g);
}

/* Files that go ------------------------------------------------------------ */

static void t_still_needed(void)
{
  stage g;
  stage_basic(&g);
  remove_it("objects/thing.lua");
  not_now(&g, "objects/thing.lua", "objects/bag.lua: there is no object 'thing'");
  not_now(&g, "objects/thing.lua", "objects/rat.lua: there is no object 'thing'");
  not_now(&g, NULL, "there is no object 'thing'");
  CHECK_TEXT(stage_run(&g, "pc:tell(pc:create('bag').contents:find_one{ object = 'thing' }.name)"), "red thing");
  now_loads(&g, "objects/bag.lua", "object { id = 'bag', holds = {} }");
  not_now(&g, "objects/thing.lua", "objects/rat.lua: there is no object 'thing'");
  now_loads(&g, "objects/rat.lua", "object { id = 'rat', carries = { 'floor' } }");
  has_loaded(&g, "objects/thing.lua");
  CHECK(!object_find(&g.w, "thing", 5)->has_def);
  /* It is a placeholder now, and nothing new can hold it. */
  stage_file(&g, "objects/bag.lua", "object { id = 'bag', holds = { 'thing' } }");
  not_now(&g, "objects/bag.lua", "there is no object 'thing'");
  now_loads(&g, "objects/bag.lua", "object { id = 'bag' }");
  starts_again(&g);
  stage_close(&g);
}

static void t_library_needed(void)
{
  stage g;
  stage_basic(&g);
  now_loads(&g, "lib/deep.lua", "function one() return 1 end");
  now_loads(&g, "lib/mid.lua", "local deep = use('lib/deep') function two() return deep.one() + 1 end");
  now_loads(&g, "commands/sum.lua", "local mid = use('lib/mid') use('lib/mid.lua') function cmd_sum(pc) pc:tell('sum ' .. mid.two()) end");
  now_loads(&g, "commands/late.lua", "function cmd_late(pc) pc:tell('late ' .. use('lib/deep').one()) end");
  remove_it("lib/deep.lua");
  not_now(&g, "lib/deep.lua", "lib/mid.lua: it needs lib/deep.lua");
  remove_it("lib/mid.lua");
  not_now(&g, "lib/mid.lua", "commands/sum.lua: it needs lib/mid.lua");
  CHECK_TEXT(type(&g, "sum"), "sum 2");
  now_loads(&g, "commands/sum.lua", "function cmd_sum(pc) pc:tell('none') end");
  has_loaded(&g, "lib/mid.lua");
  has_loaded(&g, "lib/deep.lua");
  CHECK_TEXT(type(&g, "sum"), "none");
  CHECK_SEES(type(&g, "late"), "Something went wrong");    /* used only while it runs: nobody can know */
  starts_again(&g);
  stage_close(&g);
}

/* What fits ---------------------------------------------------------------- */

static void t_supplies(void)
{
  stage g;
  int i, k;
  char path[60], text[2000];
  size_t n;
  stage_basic(&g);
  g.cfg.v[CFG_OBJ_REFS_MAX] = 5000;
  /* thing stays small, but what holds it does not. */
  stage_file(&g, "objects/thing.lua", "object { id = 'thing', holds = { 'bag' } }");
  not_now(&g, "objects/thing.lua", "holds itself");
  now_loads(&g, "objects/thing.lua", "object { id = 'thing' }");
  now_loads(&g, "objects/a.lua", "object { id = 'a', holds = {} }");
  for (i = 1; i < 8; i++) {                                /* obj.nest_max is 8 */
    (void)snprintf(path, sizeof path, "objects/%c.lua", 'a' + i);
    (void)snprintf(text, sizeof text, "object { id = '%c', holds = { '%c' } }", 'a' + i, 'a' + i - 1);
    now_loads(&g, path, text);
  }
  stage_file(&g, "objects/i.lua", "object { id = 'i', holds = { 'h' } }");
  not_now(&g, "objects/i.lua", "too many things inside things");
  remove_it("objects/i.lua");
  now_loads(&g, "objects/z.lua", "object { id = 'z', holds = {} }");
  stage_file(&g, "objects/a.lua", "object { id = 'a', holds = { 'z' } }");
  not_now(&g, "objects/a.lua", "objects/h.lua: it holds itself, or too many things");
  now_loads(&g, "objects/a.lua", "object { id = 'a', holds = { 'floor' } }");
  /* More than fits: alone, together, and when what is held changes. */
  stage_file(&g, "objects/x.lua", "object { id = 'x', holds = { { 'z', count = 5001 } } }");
  not_now(&g, "objects/x.lua", "more than a container can hold");
  stage_file(&g, "objects/x.lua", "object { id = 'x', holds = { { 'z', count = 2500 }, { 'z', { n = 1 }, count = 2501 } } }");
  not_now(&g, "objects/x.lua", "more than a container can hold");
  now_loads(&g, "objects/x.lua", "object { id = 'x', holds = { { 'z', count = 2500 }, { 'z', { n = 1 }, count = 2500 } } }");
  now_loads(&g, "objects/pile.lua", "object { id = 'pile', holds = { { 'floor', count = 1000000 } } }");
  CHECK_TEXT(stage_run(&g, "pc:tell(pc:create('pile').contents:count{} .. '')"), "1000000");
  stage_file(&g, "objects/floor.lua", "object { id = 'floor' } listen { activity = 'timer', handler = 'h' } function h() end");
  not_now(&g, "objects/floor.lua", "objects/pile.lua: it carries more than a container can hold");
  remove_it("objects/x.lua");
  has_loaded(&g, "objects/x.lua");
  /* Many ways that all lead to the same: 40 to the power of 7 of them. */
  for (i = 0; i < 8; i++) {
    n = (size_t)snprintf(text, sizeof text, "object { id = 'w%d', holds = {", i);
    for (k = 0; i && k < 40; k++) n += (size_t)snprintf(text + n, sizeof text - n, " { 'w%d', { n = %d } },", i - 1, k);
    (void)snprintf(text + n, sizeof text - n, " } }");
    (void)snprintf(path, sizeof path, "objects/w%d.lua", i);
    now_loads(&g, path, text);
  }
  now_loads(&g, "objects/floor.lua", "object { id = 'floor' }");
  starts_again(&g);
  stage_close(&g);
}

/* Each byte in an alias: what cannot be typed as the first word is refused. */
static void t_alias(void)
{
  unsigned c;
  stage g;
  stage_basic(&g);
  for (c = (unsigned)test_row() * 16; c < (unsigned)test_row() * 16 + 16; c++) {
    int good = c > ' ' && c < 127 && c != '@' && c != '{' && !(c >= 'A' && c <= 'Z');
    char text[120];
    (void)sprintf(text, "command { aliases = { 'x\\%03uy' } } function cmd_odd() end", c);
    if (good) { now_loads(&g, "commands/odd.lua", text); continue; }
    stage_file(&g, "commands/odd.lua", text);
    not_now(&g, "commands/odd.lua", "cannot be an alias");
  }
  stage_close(&g);
}

/* A library that somebody needs cannot go, wherever it stands among the others. */
static void t_needed(void)
{
  size_t row = test_row(), uses = row / 3 + 1, gone = row % 3, i, n;
  stage g;
  char text[400], path[40], why[60];
  stage_basic(&g);
  for (i = 0; i < 3; i++) {
    (void)sprintf(path, "lib/l%lu.lua", UL(i));
    now_loads(&g, path, "return { n = 1 }");
  }
  for (i = n = 0; i < uses; i++) n += (size_t)sprintf(text + n, "local l%lu = use('lib/l%lu') ", UL(i), UL(i));
  (void)sprintf(text + n, "function cmd_need(pc) pc:tell('need ' .. l0.n) end");
  now_loads(&g, "commands/need.lua", text);
  (void)sprintf(path, "lib/l%lu.lua", UL(gone));
  remove_it(path);
  (void)sprintf(why, "commands/need.lua: it needs lib/l%lu.lua", UL(gone));
  if (gone < uses) not_now(&g, path, why); else has_loaded(&g, path);
  CHECK_TEXT(type(&g, "need"), "need 1");
  stage_close(&g);
}

/* Tags --------------------------------------------------------------------- */

static void tagged(stage *g, const char *id, const char *prefix, int count)
{
  char path[60], text[2000];
  size_t n;
  int i;
  (void)snprintf(path, sizeof path, "objects/%s.lua", id);
  n = (size_t)snprintf(text, sizeof text, "object { id = '%s', tags = {", id);
  for (i = 0; i < count; i++) n += (size_t)snprintf(text + n, sizeof text - n, " '%s%d',", prefix, i);
  (void)snprintf(text + n, sizeof text - n, " } }");
  stage_file(g, path, text);
}

static void t_tags(void)
{
  stage g;
  int i;
  stage_basic(&g);                                         /* uses 'item' and 'creature' */
  now_loads(&g, "objects/ear.lua", "object { id = 'ear' } listen { activity = 'poke', actor_tag = 'magic', handler = 'h' } function h(self) self.heard = (self.heard or 0) + 1 end");
  tagged(&g, "x", "t", 61);
  has_loaded(&g, "objects/x.lua");
  tagged(&g, "x", "t", 62);
  not_now(&g, "objects/x.lua", "at most 64 different tags");
  tagged(&g, "y", "u", 1);
  not_now(&g, "objects/y.lua", "at most 64 different tags");
  CHECK_TEXT(stage_run(&g, "local x = pc:create('x') pc:tell(#x:tags() .. tostring(x:has_tag('t60')) .. tostring(x:has_tag('t61')) .. #pc:find{ tag = 't0' })"), "61truefalse1");
  /* Names that nobody uses any more make room for others, again and again. */
  for (i = 0; i < 40; i++) {
    char prefix[20];
    (void)snprintf(prefix, sizeof prefix, "n%d_", i);
    tagged(&g, "x", prefix, i % 2 ? 20 : 30);
    has_loaded(&g, "objects/x.lua");
  }
  CHECK_TEXT(stage_run(&g, "pc:tell(#pc:find{ tag = 'n39_0' } .. #pc:find{ tag = 'n38_0' } .. #pc:find{ tag = 't0' } .. #world.objects('n39_19') .. #world.objects('item'))"), "10012");
  CHECK_TEXT(stage_run(&g, "pc:create('bag') pc:tell(#pc:find{ tag = 'item' } .. #pc:create('rat'):tags())"), "11");
  /* The one that is only listened for was never given to another. */
  now_loads(&g, "objects/wand.lua", "object { id = 'wand', tags = { 'magic' } }");
  CHECK_TEXT(stage_run(&g, "pc.location:create('ear') pc:act('poke') pc:tell(tostring(pc.location:find_one{ object = 'ear' }.heard))"), "nil");
  CHECK_TEXT(stage_run(&g, "pc:create('wand') pc:act('poke') pc:tell(tostring(pc.location:find_one{ object = 'ear' }.heard))"), "1");
  starts_again(&g);
  stage_close(&g);
}

/* Time --------------------------------------------------------------------- */

static void t_ten_times(void)
{
  stage g;
  uint64_t from, took;
  stage_basic(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 30;
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 1000000000;
  stage_file(&g, "lib/slow.lua", "while true do end");
  from = time_mono_us();
  CHECK(script_load(g.s, "lib/slow.lua", 1, &g.problems) != ERR_OK);
  took = time_mono_us() - from;
  fprintf(stderr, "  %lu us\n", UL(took));
  CHECK(took >= 300000 && took < 450000);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 60;
  from = time_mono_us();
  CHECK(script_load(g.s, "lib/slow.lua", 1, &g.problems) != ERR_OK);
  took = time_mono_us() - from;
  CHECK(took >= 600000 && took < 800000);
  stage_close(&g);
}

/* Other small things of the API -------------------------------------------- */

static void t_warn(void)
{
  stage g;
  buffer b;
  stage_basic(&g);
  CHECK_TEXT(stage_run(&g, "warn('mind the ', 5, nil, {} ~= nil, '\\27[31m\\n gap') pc:tell('ok')"), "ok");
  buf_init(&b, MEM_GENERAL, 0);
  log_recent(LOG_SCRIPT, 10, "mind the", 8, &b);
  buf_add_c(&b, 0);
  CHECK_SEES(b.data, "WARN");
  CHECK_SEES(b.data, "commands/go.lua:2");
  CHECK_SEES(b.data, "mind the  5 nil true");
  CHECK(!strchr(b.data, 27));
  buf_free(&b);
  /* What is left out of the basic functions is really not there. */
  CHECK_TEXT(stage_run(&g, "local out = '' for n in ('assert error getmetatable ipairs next pairs pcall print rawequal rawget rawlen rawset select setmetatable "
                           "tonumber tostring type warn xpcall'):gmatch('%S+') do if type(_ENV[n]) ~= 'function' then out = out .. n .. ' ' end end pc:tell('[' .. out .. ']')"), "[]");
  CHECK_TEXT(stage_run(&g, "local out = '' for n in ('load loadfile dofile require collectgarbage io os debug package coroutine _G arg'):gmatch('%S+') do "
                           "if _ENV[n] ~= nil then out = out .. n .. ' ' end end pc:tell('[' .. out .. ']')"), "[]");
  stage_close(&g);
}

static void t_target_filter(void)
{
  stage g;
  stage_basic(&g);
  /* A target replaces the filter, also one that nothing fits. */
  CHECK_TEXT(stage_run(&g, "local r = pc.location:create('rat') pc:act('poke', { target = r, filter = 'nosuchtag' }) pc:tell(tostring(r.poked))"), "1");
  CHECK_TEXT(stage_run(&g, "local r = pc.location:find_one{ object = 'rat' } pc:act('poke', { target = r, filter = { 'item' } }) pc:tell(tostring(r.poked))"), "2");
  CHECK_TEXT(stage_run(&g, "local r = pc.location:find_one{ object = 'rat' } pc:act('poke', { filter = 'nosuchtag' }) pc:tell(tostring(r.poked))"), "2");
  CHECK_TEXT(stage_run(&g, "local r = pc.location:find_one{ object = 'rat' } pc:act('poke', { filter = { 'nosuchtag', 'creature' } }) pc:tell(tostring(r.poked))"), "3");
  CHECK_TEXT(stage_run(&g, "local r = pc.location:find_one{ object = 'rat' } pc:act('poke', { filter = {} }) pc:tell(tostring(r.poked))"), "3");
  stage_close(&g);
}

/* Text in pieces is wrapped like text in one. */
static void t_write_wraps(void)
{
  stage g;
  int i;
  stage_basic(&g);
  g.at[ALICE].caps.width = 40;
  CHECK_TEXT(stage_run(&g, "for i = 1, 6 do pc:write('0123456789 ') end pc:tell('end')"),
             "0123456789 0123456789 0123456789 \n0123456789 0123456789 0123456789 end");
  for (i = 0; i < 300; i++) {
    char code[1200];
    const char *seen, *line;
    size_t n = 0, width = 20 + (size_t)test_below(60), words = 1 + (size_t)test_below(60), k;
    g.at[ALICE].caps.width = (uint16_t)width;
    buf_clear(&g.at[ALICE].out);
    for (k = 0; k < words; k++) {
      static const char *const kinds[] = { "word", "{red}ab{/}", "x", "quite_long_word", "{bold}", "a {green}b{/} c" };
      const char *w = kinds[test_below(ARRAY_LEN(kinds))];
      n += (size_t)snprintf(code + n, sizeof code - n, "%s ", w);
      session_write(&g.at[ALICE], w, strlen(w));
      session_write(&g.at[ALICE], " ", 1);
    }
    session_tell(&g.at[ALICE], "", 0);
    seen = seen_by(&g, ALICE);
    for (line = seen; line; line = strchr(line, '\n')) {
      size_t len;
      if (*line == '\n') line++;
      len = strcspn(line, "\r\n");
      while (len > 0 && line[len - 1] == ' ') len--;
      if (len > width) { fprintf(stderr, "  %lu columns: %.*s\n", UL(width), (int)len, line); CHECK(0); }
    }
  }
  stage_close(&g);
}

const test_case suite_loading[] = {
  { "alias", t_alias, T_ROWS(16) },
  { "needed", t_needed, T_ROWS(9) },
  { "words", t_words, 0 },
  { "still_needed", t_still_needed, 0 },
  { "library_needed", t_library_needed, 0 },
  { "supplies", t_supplies, 0 },
  { "tags", t_tags, 0 },
  { "ten_times", t_ten_times, 0 },
  { "warn", t_warn, 0 },
  { "target_filter", t_target_filter, 0 },
  { "write_wraps", t_write_wraps, 0 },
  { NULL, NULL, 0 }
};
