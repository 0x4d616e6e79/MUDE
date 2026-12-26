/* SPDX-License-Identifier: GPL-2.0-only */
/* The elements of the terminal where a table of answers is not enough: other
 * screens, screen readers, and lines that grow while everything else goes on.
 * See DESIGN.md, sections 7.4 and 10.5. */
#include "stage.h"

#include <stdlib.h>

#include "console.h"
#include "log.h"
#include "platform_file.h"

static void open_with(stage *g, int reader, int utf8, unsigned width)
{
  stage_basic(g);
  g->at[ALICE].tn.caps.utf8 = (uint8_t)utf8;
  g->at[ALICE].tn.caps.reader = (uint8_t)reader;
  g->at[ALICE].tn.caps.width = (uint16_t)width;
  session_refresh_caps(&g->at[ALICE]);
}

/* As on the wire, without \r. Nothing is forgotten about the line, unlike seen_by. */
static const char *sent(stage *g)
{
  session *s = &g->at[ALICE];
  size_t i;
  buf_clear(&g->seen);
  for (i = 0; i < s->out.len; i++) if (s->out.data[i] != '\r') buf_add_c(&g->seen, s->out.data[i]);
  buf_clear(&s->out);
  buf_add_c(&g->seen, 0);
  return buf_err(&g->seen) == ERR_OK ? g->seen.data : "";
}

/* Runs a command and lets time pass, with everything that was sent since. */
static const char *over(stage *g, const char *code, uint64_t ms)
{
  char file[4000];
  int known;
  (void)snprintf(file, sizeof file, "function cmd_go(pc, args)\n%s\nend\n", code);
  stage_file(g, "commands/go.lua", file);
  buf_clear(&g->problems);
  CHECK_OK(script_load(g->s, "commands/go.lua", 1, &g->problems));
  CHECK_OK(script_command(g->s, g->who[ALICE].by_id.id, "go", 2, &known));
  (void)script_run_ready(g->s, 10000000);
  pass_time(g, ms);
  return sent(g);
}

typedef struct shown { const char *code, *want; } shown;

/* What a screen reader says: no lines, no pictures, and every value in words. */
static const shown words[] = {
  { "pc:bar(5, 10, { label = 'HP' })", "HP 5/10\n" },
  { "pc:bar(5, 10, { label = 'HP', show = 'percent', glyphs = { '#', '.' }, colors = { 'red' } })", "HP 50%\n" },
  { "pc:bar(5, 10, { show = 'none' })", "50%\n" },
  { "pc:bars({ { 'HP', 5, 10 }, { 'Gold', 7 } }, { title = 'You', border = true })", "You\nHP 5/10\nGold 7\n" },
  { "pc:spark({ 3, 1, 2 })", "lowest 1, highest 3, last 2\n" },
  { "pc:graph({ 3, 1, 2.5 }, { title = 'Rain', border = 'line' })", "Rain\nlowest 1, highest 3, last 2.5\n" },
  { "pc:spark({}) pc:graph({})", "\n\n" },
  { "pc:grid({ 'ab' }, { alt = 'Two letters.', legend = { a = { name = 'x' } } })", "Two letters.\n" },
  { "pc:grid({ 'a.', '.b' }, { legend = { a = { name = 'a chest' } }, marks = { { x = 2, y = 2, name = 'you' }, { x = 9, y = 9, name = 'nobody' } } })", "you at 2, 2, a chest at 1, 1\n" },
  { "pc:grid({ 'a.', '.b' }, { labels = true, legend = { b = { name = 'king' } } })", "king at b2\n" },
  { "pc:grid({ '#######' }, { legend = { ['#'] = { name = 'wall' } } })", "wall 7 times\n" },
  { "pc:grid({ 'x o', '' , { false, 'x' } })", "1: x empty o\n2: empty\n3: empty x\n" },
  { "local t = {} for i = 1, 30 do t[i] = ('x'):rep(30) end pc:grid(t)", "A picture of 30 by 30.\n" },
  { "pc:grid({ 'a.', '.b' }, { legend = { a = { name = 'chest' }, b = { name = 'king' } }, marks = { { x = 1, y = 2, name = 'you' }, { x = 2, y = 1, name = 'the door' }, { x = 0, y = 1, name = 'left' }, { x = 1, y = -5, name = 'up' }, { x = 1, y = 3, name = 'down' }, { x = 1, y = 1 } } })", "you at 1, 2, the door at 2, 1, chest at 1, 1, king at 2, 2\n" },
  { "pc:grid({ 'ab', 'ba' }, { labels = { columns = { 'x' } }, legend = { a = { name = 'pawn' } } })", "pawn at 1, 1, pawn at 2, 2\n" },
  { "pc:grid({ 'ab', 'cd' }, { labels = { rows = { 'x', 'y' } } })", "x: a b\ny: c d\n" },
  { "local m = {} for i = 1, 30 do m[i] = { x = i, y = 1, name = 'n' .. i } end pc:tell((#pc.text.grid({ ('.'):rep(30) }, { marks = m }):gsub(' at %d+, 1', '')))", "109\n" },          /* 24 of them */
  { "pc:panels({ { 'a', title = 'One' }, 'b' })", "One\na\nb\n" },
  { "pc:compass({ 'up', 'north' })", "Ways: north, up.\n" },
  { "pc:compass({})", "There is no way out.\n" },
  { "pc:tree({ 'a', { 'b', 'c' } })", "a\nb\n  c\n" },
  { "pc:checklist({ 'a', { 'b', true } })", "Open: a\nDone: b\n" },
  { "pc:minimap{ distance = 2, marks = { { at = world.location(0, -2), name = 'the inn' } }, title = 'Here' }",
    "Here\nNearby: Bob 1 east. Marked: the inn 2 north. Ways: north, northeast, east,\nsoutheast, south, southwest, west, northwest.\n" },
  { "pc:progress('Digging', 5)", "Digging: 5 seconds.\nDigging: done.\n" },
  { "pc:progress('Digging', 1)", "Digging: 1 second.\nDigging: done.\n" },
  { "local n = 0 pc:progress('Digging', 5, { stop = function() n = n + 1 return n == 4 end })", "Digging: 5 seconds.\nDigging: stopped.\n" }
};

static void t_words(void)
{
  const shown *a = &words[test_row()];
  stage g;
  fprintf(stderr, "  %s\n", a->code);
  open_with(&g, 1, 1, 80);
  CHECK_TEXT(over(&g, a->code, 6000), a->want);
  stage_close(&g);
}

#define FULL "\xe2\x96\x88"
#define REST "\xe2\x96\x91"

/* A line that grows, and what may come between. Without a prompt at the end. */
static const shown growing[] = {
  { "pc:progress('Dig', 2, { width = 4 }) pc:tell('Gold!')", "Dig [" FULL FULL FULL FULL "]\nGold!\n" },
  { "start(function() wait(0.6) pc:tell('A rat bites you.') end) pc:progress('Dig', 2, { width = 4 })", "Dig [" FULL "\nA rat bites you.\nDig [" FULL FULL FULL FULL "]\n" },
  { "local n = 0 pc:progress('Dig', 2, { width = 4, stop = function() n = n + 1 return n > 2 end })", "Dig [" FULL FULL REST REST "]\n" },
  { "pc:write('So: ') pc:progress('Dig', 1, { width = 2 })", "So: \nDig [" FULL FULL "]\n" },
  /* Two at once: the second is only shown when it is done. */
  { "start(function() pc:progress('B', 1, { width = 2 }) end) pc:progress('A', 2, { width = 2 })", "A [" FULL "\nB [" FULL FULL "]\nA [" FULL FULL "]\n" },
  /* A label is one line, and never longer than the screen. */
  { "pc:progress('one\\ntwo', 0, { width = 1 })", "one [" FULL "]\n" },
  { "pc:progress('{red}x{', 0, { width = 1 })", "x{ [" FULL "]\n" },
  /* It ends with an error like everything else, and its line with it. */
  { "local ok = pcall(pc.progress, pc, 'Dig', 2, { width = 2, stop = function() error('no') end }) pc:tell('Then.')", "Then.\n" },
  { "local n = 0 pcall(pc.progress, pc, 'Dig', 2, { width = 2, stop = function() n = n + 1 if n > 3 then error('no') end end }) pc:tell('Then.')", "Dig [" FULL "\nThen.\n" },
  { "pcall(pc.progress, pc, 'Dig', 1, { stop = function() wait(1) end }) pc:tell('Then.')", "Then.\n" },
  /* Nobody sees that of an NPC, but it takes the time. */
  { "local rat = pc.location:create('rat').contents local t = world.time() rat:progress('Dig', 1) pc:tell(tostring(world.time() > t))", "true\n" },
  { "local rat = pc.location:create('rat') start(function() wait(0.5) rat:delete() end) pc:tell(tostring(rat.contents:progress('Dig', 60)))", "false\n" },
  { "world.find_pc('Bob'):progress('Dig', 1) pc:tell('Done.')", "Done.\n" },
  /* Whose bar it is may be gone after the question whether to go on. */
  { "local rat = pc.location:create('rat') pc:tell(tostring(rat.contents:progress('Dig', 60, { stop = function() rat:delete() end })))", "false\n" },
  /* It is only asked, and nothing is new: what others wrote is not answered with the same bar again. */
  { "start(function() wait(1) pc:tell('Rain.') end) pc:progress('Dig', 2.9, { width = 1, stop = function() end })", "Dig [\nRain.\nDig [" FULL "]\n" }
};

static void t_growing(void)
{
  const shown *a = &growing[test_row()];
  stage g;
  fprintf(stderr, "  %s\n", a->code);
  open_with(&g, 0, 1, 80);
  CHECK_TEXT(over(&g, a->code, 3000), a->want);
  CHECK(!g.at[ALICE].growing);
  stage_close(&g);
}

/* Too much is too much, as with tell. Nothing can be told after that, so the reason is in the log. */
static void t_too_much(void)
{
  static const char *const loud[] = { "pc:progress(('x'):rep(30), 0, { width = 40 })", "pc:tell(('x'):rep(300))", "pc:bar(1, 2, { width = 70 })", "pc:minimap()" };
  char code[300];
  stage g;
  buffer b;
  open_with(&g, 0, 1, 80);
  (void)snprintf(code, sizeof code, "local ok, why for i = 1, 1e5 do ok, why = pcall(function() %s end) if not ok then break end end error(why, 0)", loud[test_row()]);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 20000;
  CHECK_SEES(stage_run(&g, code), "went wrong");
  buf_init(&b, MEM_GENERAL, 0);
  log_recent(LOG_SCRIPT, 1, "", 0, &b);
  buf_add_c(&b, 0);
  CHECK_SEES(b.data, "limit reached");
  buf_free(&b);
  CHECK(!g.at[ALICE].dead && !g.at[ALICE].growing);
  CHECK_TEXT(stage_run(&g, "pc:tell('fine')"), "fine");
  stage_close(&g);
}

/* However narrow the screen, the bar stays on one line. */
static void t_narrow(void)
{
  unsigned width = (unsigned)test_row() + 1;
  const char *z;
  size_t longest = 0, n;
  stage g;
  open_with(&g, 0, 0, width < 10 ? 10 : width);
  for (z = over(&g, "for _, w in ipairs{ 1, 7, 20, 1000 } do pc:progress('A long label here', 1, { width = w }) end", 5000); *z; z += n + (z[n] == '\n')) {
    n = strcspn(z, "\n");
    if (n > longest) longest = n;
    CHECK(n && z[n - 1] == ']');
  }
  CHECK(longest <= g.at[ALICE].caps.width);
  stage_close(&g);
}

/* However wide it is, a picture has an end. */
static void t_wide(void)
{
  static const char rows[] = "local t = { ('x'):rep(1000) } for i = 2, 1000 do t[i] = 'y' end";
  char code[300];
  stage g;
  open_with(&g, 0, 0, 200);
  (void)snprintf(code, sizeof code, "%s local ok, why = pcall(pc.grid, pc, t) pc:tell(why)", rows);
  CHECK_SEES(over(&g, code, 0), "the grid is too large");
  (void)snprintf(code, sizeof code, "%s local s = pc.text.grid(t, { height = 500, y = 1000 }) pc:tell(#s .. s:sub(1, 3))", rows);
  CHECK_TEXT(over(&g, code, 0), "999y\ny\n");               /* the last 500 rows, of one letter each */
  stage_close(&g);
}

/* The example of DESIGN.md section 7.4 works as it is written there. */
static void t_manual(void)
{
  char code[2000], *text, *from, *to;
  size_t len;
  stage g;
  const char *seen;
  CHECK_OK(file_read_all("DESIGN.md", 1u << 20, &text, &len));
  text[len ? len - 1 : 0] = 0;
  from = strstr(text, "pc:panels{\n");
  to = from ? strstr(from, "```") : NULL;
  CHECK(from && to && to - from < 1500);
  *to = 0;
  (void)snprintf(code, sizeof code, "local quest = { location = world.location(4, -4) }\n%s", from);
  free(text);
  open_with(&g, 0, 1, 80);
  seen = over(&g, code, 6000);
  CHECK_SEES(seen, "\xe2\x94\x8c\xe2\x94\x80 Anna ");
  CHECK_SEES(seen, "\xe2\x94\x8c\xe2\x94\x80 Map ");
  CHECK_SEES(seen, "!");
  CHECK_SEES(seen, "12/20");
  CHECK_SEES(seen, "]\nYou find a chest.\n");
  stage_close(&g);
}

/* The player types, asks, leaves or is told to wait in the middle of it. */
static void t_interrupted(void)
{
  static const char dig[] = "pc:progress('Dig', 4, { width = 4 }) pc:tell('Gold!')";
  stage g;
  session *s = &g.at[ALICE];
  const char *text;
  open_with(&g, 0, 1, 80);
  /* Something else is written while it grows, by another task than its own. */
  CHECK_TEXT(over(&g, dig, 1100), "Dig [" FULL);
  CHECK(s->growing && s->midline && s->growing_until_ms > 0);
  session_tell_z(s, "It rains.");
  CHECK(!s->growing);
  CHECK_TEXT(sent(&g), "\nIt rains.\n");
  pass_time(&g, 1000);
  CHECK_TEXT(sent(&g), "Dig [" FULL FULL);
  /* A prompt is never put into the middle of a line. */
  session_prompt(s, "> ", 2);
  CHECK(!s->growing && !s->midline);
  text = sent(&g);
  CHECK(text[0] == '\n' && !strstr(text, "Dig"));
  pass_time(&g, 3000);
  CHECK_TEXT(sent(&g), "\nDig [" FULL FULL FULL FULL "]\nGold!\n");
  /* The screen is cleared: it starts again at the top. */
  CHECK_TEXT(over(&g, dig, 1100), "Dig [" FULL);
  s->tn.caps.colors = 16;                                  /* a plain terminal is never cleared */
  session_refresh_caps(s);
  session_clear(s);
  CHECK(!s->growing && !s->midline);
  (void)sent(&g);
  pass_time(&g, 1000);
  CHECK_TEXT(sent(&g), "Dig [" FULL FULL);
  /* The player is gone; nothing is written to nobody, and the task ends by itself. */
  script_player_left(g.s, g.who[ALICE].by_id.id);
  pass_time(&g, 5000);
  text = sent(&g);
  CHECK(!strstr(text, "Gold!"));
  stage_close(&g);
}

/* The session itself, with a line that something else tears apart. */
static void t_line(void)
{
  stage g;
  session *s = &g.at[ALICE];
  open_with(&g, 0, 1, 80);
  session_grow(s, 1, "ab", 2, "ab", 2, 1000, 2000);
  session_grow(s, 1, "abc", 3, "c", 1, 1100, 2000);
  CHECK_TEXT(sent(&g), "abc");
  session_grow(s, 2, "x", 1, "x", 1, 1200, 2000);          /* the first is still alive */
  CHECK_TEXT(sent(&g), "");
  session_grow(s, 2, "xy", 2, "y", 1, 2000, 3000);         /* nobody adds to the first any more */
  CHECK_TEXT(sent(&g), "\nxy");
  session_grow(s, 2, "xy", 2, "", 0, 2900, 3900);          /* lives longer, without a word */
  session_grow(s, 1, "abc", 3, "", 0, 3100, 4000);         /* nothing new, and not on the screen either */
  session_grow(s, 1, "abcd", 4, "d", 1, 3200, 4000);       /* the other one is still alive */
  CHECK_TEXT(sent(&g), "");
  CHECK(s->growing == 2 && s->growing_until_ms == 3900);
  session_grow(s, 2, "xyz", 3, "z", 1, 3300, 0);
  CHECK_TEXT(sent(&g), "z\n");
  CHECK(!s->growing && !s->midline && s->want_prompt);
  session_grow(s, 3, "all", 3, "", 0, 2200, 0);            /* over before it was ever seen */
  CHECK_TEXT(sent(&g), "all\n");
  s->asking = (struct question *)(void *)&g;               /* only looked at, never opened */
  session_grow(s, 4, "a", 1, "a", 1, 2300, 3000);
  CHECK_TEXT(sent(&g), "");
  CHECK(!s->growing);
  session_grow(s, 4, "ab", 2, "b", 1, 2400, 0);
  CHECK_TEXT(sent(&g), "ab\n");
  s->asking = NULL;
  session_grow(s, 5, "", 0, "", 0, 2500, 3000);
  session_grow(s, 5, "", 0, "", 0, 2600, 0);
  CHECK_TEXT(sent(&g), "\n");
  session_grow(s, (uint64_t)-1, "a", 1, "a", 1, (uint64_t)-1, (uint64_t)-1);
  session_grow(s, (uint64_t)-1, "a", 1, "", 0, 0, 0);
  CHECK_TEXT(sent(&g), "a\n");
  s->dead = 1;
  session_grow(s, 6, "a", 1, "a", 1, 1, 2);
  CHECK_TEXT(sent(&g), "");
  s->dead = 0;
  stage_close(&g);
}

/* Not enough memory at any place, for each element. */
static const char *const swept[] = {
  "pc:bars({ { 'HP', 1, 2, color = 'red' }, { 'Gold', 5 } }, { title = 't', border = true, colors = { 'red', 'blue' } })",
  "pc:spark({ 1, 2, 3 }) pc:graph({ 1, 2, 3 }, { title = 't', border = true })",
  "pc:grid({ 'ab', { 'c', false } }, { legend = { a = { glyph = '#', color = 'red', name = 'wall' } }, marks = { { x = 1, y = 2, name = 'you' } }, key = true, labels = true, border = true })",
  "pc:panels({ 'a', { 'b', title = 't' } }) pc:tree({ 'a', { 'b', 'c' } }) pc:checklist({ 'a', { 'b', true } })",
  "pc:compass() pc:minimap{ distance = 2, marks = { { at = pc, name = 'x' } }, locations = { pc.location }, title = 't', border = true } pc:draw_map{ distance = 2 }",
  "pc:progress('Dig', 0.5, { width = 2, stop = function() return false end })",
  "pc:tell(pc.text.box('x') .. pc.text.bar(1, 2)):write(tostring(pc.text))"
};

static void t_sweep(void)
{
  char file[600];
  stage g;
  int known, i;
  const char *text;
  err e = stage_open(&g);
  if (e != ERR_OK) { CHECK(test_sweeping()); stage_close(&g); return; }
  (void)snprintf(file, sizeof file, "function cmd_p(pc) pc.location:create('thing') %s pc:tell('Finished.') end", swept[test_row()]);
  stage_file(&g, "objects/thing.lua", stage_thing);
  stage_file(&g, "commands/p.lua", file);
  if (stage_load(&g) == ERR_OK) {
    unsigned long before = g.w.refs.count;
    int waits = strstr(file, "progress") != NULL;
    e = script_command(g.s, g.who[ALICE].by_id.id, "p", 1, &known);
    text = sent(&g);
    if (strstr(text, "Finished.")) CHECK(waits || g.w.refs.count > before);
    else if (g.w.refs.count > before && !waits) {          /* it happened, so only the way to the player may have broken */
      CHECK(test_sweeping());
      CHECK(g.at[ALICE].dead || buf_err(&g.at[ALICE].out) != ERR_OK || buf_err(&g.seen) != ERR_OK);
    }
    for (i = 0; i < 20; i++) pass_time(&g, 100);
    CHECK(!g.at[ALICE].growing || test_sweeping());
    if (!test_sweeping()) { CHECK_OK(e); CHECK_U(g.w.refs.count, before + 1); }
  } else CHECK(test_sweeping());
  stage_close(&g);
}

const test_case suite_elements[] = {
  { "words", t_words, T_ROWS(ARRAY_LEN(words)) },
  { "growing", t_growing, T_ROWS(ARRAY_LEN(growing)) },
  { "narrow", t_narrow, T_ROWS(40) },
  { "too_much", t_too_much, T_ROWS(4) },
  { "interrupted", t_interrupted, T_PLAIN },
  { "line", t_line, T_PLAIN },
  { "wide", t_wide, T_PLAIN },
  { "manual", t_manual, T_PLAIN },
  { "sweep", t_sweep, T_SWEEP | T_ROWS(ARRAY_LEN(swept)) },
  { NULL, NULL, 0 }
};
