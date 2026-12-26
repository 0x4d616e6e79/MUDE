/* SPDX-License-Identifier: GPL-2.0-only */
/* What players type, when it does not come as a script expects: several lines
 * at once, letters that do not exist here, more than anybody can type. */
#include "game.h"

#include <stdio.h>
#include <string.h>

#include "platform_time.h"
#include "signin.h"
#include "store.h"

/* Several lines at once --------------------------------------------------- */

/* A command, what arrives in one packet behind it, and what is seen in this
 * order. After a | come texts that must not be seen. */
static const struct { const char *body, *typed, *seen; } together[] = {
  { "local a = pc:ask('A? ') local b = pc:ask('B? ') local c = pc:ask('C? ') pc:tell('got ' .. a .. b .. c)", "one\r\ntwo\r\nthree\r\n", "got onetwothree|Unknown" },
  { "local a = pc:ask('A? ') local b = pc:ask('B? ') pc:tell('got ' .. a .. b)", "more\r\nmore\r\ncount\r\n", "got moremore;coins 3 purse 1|Now" },
  { "local t = pc:ask_lines('Text:') pc:tell('<' .. t:gsub('\\n', '/') .. '>')", "a b\r\n\r\nmore\r\nquit\r\n.\r\ncount\r\n", "<a b//more/quit>;coins 3|Now;Choose 1-;Unknown" },
  { "local t = pc:ask_lines('Text:', { max = 2 }) pc:tell('<' .. t:gsub('\\n', '/') .. '>')", "a\r\nb\r\ncount\r\n", "<a/b>;coins 3|Unknown" },
  { "local a, i = pc:menu('Which?', { 'red', 'blue' }) local n = pc:ask_number('How many? ', { min = 1, max = 9 }) local y = pc:confirm('Sure?') pc:tell(a .. n .. tostring(y))", "2\r\n7\r\nyes\r\n", "blue7true|Unknown" },
  { "local n = pc:ask_number('How many? ', { min = 1, max = 9 }) pc:tell('n ' .. n)", "ten\r\n99\r\nmore\r\n4\r\ncount\r\n", "n 4;coins 3|Now" },
  { "local a = pc:ask('A? ', { secret = true }) local b = pc:ask('B? ') pc:tell('got ' .. #a .. b)", "hidden\r\nmore\r\n", "got 6more|Now;hidden" },
  { "local a = pc:ask('A? ') pc:tell('got ' .. a)", "more\r\nmore\r\nmore\r\n", "got more;Now 2;Now 3|Now 4" },
  { "local a = pc:ask('A? ') error('no')", "x\r\ncount\r\n", "Something went wrong;coins 3" },
  { "local a = pc:ask('A? ') pc:leave_game()", "x\r\n1\r\ncount\r\n", "Choose 1-;Here you are;coins 3" },
  { "pc:ask('A? ') wait(1) local b = pc:ask('B? ') pc:tell('got ' .. b)", "x\r\ncount\r\n", "coins 3;B? |got" },
  { "start(function() local a = pc:ask('T? ') local b = pc:ask('U? ') pc:tell('task ' .. a .. b) end) local a = pc:ask('A? ') local b = pc:ask('B? ') pc:tell('own ' .. a .. b)", "more\r\nmore\r\nmore\r\nmore\r\ncount\r\n", "coins 3|Now;Unknown" },
  { "for i = 1, 12 do local a = pc:ask(i .. '? ') if a ~= tostring(i) then error('no') end end pc:tell('all')", "1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n9\r\n10\r\n11\r\n12\r\n", "all|wrong;Unknown" },
  { "pc:page(('line\\n'):rep(60)) local a = pc:ask('A? ') pc:tell('got ' .. a)", "\r\n\r\nmore\r\ncount\r\n", "got more;coins 3|Now" },
  { "local a = pc:ask('A? ') pc:run('more') local b = pc:ask('B? ') pc:tell('got ' .. a .. b)", "x\r\ny\r\ncount\r\n", "got xy;coins 8|Unknown" },
  { "local a = pc:ask('A? ', { max = 3 }) pc:tell('got ' .. a)", "toolong\r\nabc\r\ncount\r\n", "too long;got abc;coins 3|Unknown" },
  { "local a = pc:ask('A? ') pc:tell('got ' .. a) local b = pc:ask('B? ') pc:tell('got ' .. b)", "@help\r\nx\r\n", "got x;B? " }
};

static int in_order(const client *c, const char *list, const char *end, const char **missing)
{
  static char want[200];
  const char *at = c->in.data;
  while (list < end) {
    size_t n = strcspn(list, ";|");
    (void)sprintf(want, "%.*s", (int)n, list);
    at = at ? strstr(at, want) : NULL;
    if (!at) { *missing = want; return 0; }
    at += n;
    list += n + 1;
  }
  return 1;
}

static void t_together(void)
{
  const char *body = together[test_row()].body, *typed = together[test_row()].typed, *seen = together[test_row()].seen;
  const char *end = strchr(seen, '|') ? strchr(seen, '|') : seen + strlen(seen), *missing = NULL;
  char file[900], line[700];
  game g;
  client a;
  unsigned i;
  bag_content(&g);
  (void)sprintf(file, "command {} function cmd_try(pc) %s end", body);
  write_file(&g, "commands/try.lua", file);
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "anna");
  buf_clear(&a.in);
  (void)sprintf(line, "try\r\n%s", typed);
  client_send(&a, line, strlen(line));
  for (i = 0; i < 400; i++) {
    client_read(&a);
    buf_add_c(&a.in, 0);
    a.in.len--;
    if (in_order(&a, seen, end, &missing)) break;
    if (i > 100) time_test_advance_ms(100);                /* lines beyond the burst take their time */
    server_round(g.v, 2);
  }
  rounds(&g, 20);
  client_read(&a);
  buf_add_c(&a.in, 0);
  a.in.len--;
  if (!in_order(&a, seen, end, &missing)) { fprintf(stderr, "  not seen: %s\n  %s\n", missing, a.in.data); CHECK(0); }
  while (*end) {
    char bad[100];
    size_t n = strcspn(++end, ";");
    (void)sprintf(bad, "%.*s", (int)n, end);
    if (client_saw(&a, bad)) { fprintf(stderr, "  seen: %s\n  %s\n", bad, a.in.data); CHECK(0); }
    end += n;
  }
  client_close(&a);
  game_close(&g);
}

/* Everything from the first question up to a command in one packet, as a program sends it. */
static void t_ahead(void)
{
  static const char all[] = "new\r\nanna\r\n" PASS "\r\n" PASS "\r\n1\r\nHuman\r\nAnna\r\ncount\r\nmore\r\n";
  game g;
  client a;
  bag_content(&g);
  write_file(&g, "chargen.lua", "function chargen(session) session:ask('Race? ') wait(1) local name = session:ask_name('Name? ') return { name = name, start = { x = 0, y = 0, z = 0 }, "
                                "carries = { { 'coin', count = 3 }, 'bag', { 'purse', { value = 1 } } } } end");
  CHECK_OK(game_open(&g));
  arrive(&g, &a);
  SEND(&a, all);
  CHECK(wait_for(&g, &a, "Your account is ready."));
  seconds(&g, 2);
  if (!wait_for(&g, &a, "Now 2")) { fprintf(stderr, "  %.*s\n", (int)a.in.len, a.in.data); CHECK(0); }
  CHECK(client_saw(&a, "coins 3 purse 1") && !client_saw(&a, "Unknown") && player(&g, "anna"));
  client_close(&a);
  game_close(&g);
}

/* Somebody else answers, and the one whose command asks may not go on for now. */
static void t_others(void)
{
  game g;
  client a, b;
  session *s;
  bag_content(&g);
  write_file(&g, "commands/bother.lua", "command {} function cmd_bother(pc) local b = world.find_pc('Bert') local x = b:ask('Who? ') local y = b:ask('Why? ') world.tell_all('Because ' .. x .. y) end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "anna");
  sign_up(&g, &b, "bert");
  enter_new(&g, &b, "bert");
  buf_clear(&b.in);
  SEND(&a, "bother\r\n");
  CHECK(wait_for(&g, &b, "Who? "));
  SEND(&b, "me\r\nyes\r\nmore\r\n");
  CHECK(wait_for(&g, &b, "Now 2"));
  CHECK(client_saw(&b, "Because meyes") && !client_saw(&b, "Unknown"));
  buf_clear(&b.in);
  SEND(&a, "bother\r\n");
  CHECK(wait_for(&g, &b, "Who? "));
  s = player(&g, "anna")->user;
  session_hold(s, 60000, time_mono_ms());
  expect(&g, &b, "me", "> ");
  expect(&g, &b, "count", "coins 8");                      /* he need not wait for her */
  time_test_advance_ms(61000);
  CHECK(wait_for(&g, &b, "Why? "));
  /* She is gone, and he answers nobody. */
  hang_up(&g, &a);
  seconds(&g, 70);
  CHECK(!player(&g, "anna"));
  expect(&g, &b, "count", "coins 8");
  client_close(&b);
  game_close(&g);
}

/* Whatever is typed at once into whatever asks: each line is an answer or a command, once. */
static void t_together_storm(void)
{
  game g;
  client a;
  int round, k;
  unsigned long mores = 1;
  bag_content(&g);
  write_file(&g, "commands/quiz.lua", "command {} function cmd_quiz(pc, args) for i = 1, tonumber(args.words[1]) do local a = pc:ask('Q? ') if a ~= 'more' then pc:tell('BAD ' .. a) end end pc:tell('Over.') end");
  g.cfg.v[CFG_RATE_CMD_QUEUE] = 1000;
  g.cfg.v[CFG_RATE_CMD_BURST] = 1000;
  g.cfg.v[CFG_RATE_CMD_PER_SEC] = 1000;
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "anna");
  for (round = 0; round < 40; round++) {
    buffer b;
    char want[60];
    int quizzes = 1 + (int)test_below(6);
    buf_init(&b, MEM_GENERAL, 0);
    for (k = 0; k < quizzes; k++) {
      unsigned n = (unsigned)test_below(9), i, extra = (unsigned)test_below(3);
      buf_addf(&b, "quiz %u\r\n", n);
      for (i = 0; i < n + extra; i++) buf_add_z(&b, "more\r\n");
      mores += extra;
    }
    buf_addf(&b, "count\r\n");
    CHECK_OK(buf_err(&b));
    buf_clear(&a.in);
    for (k = 0; k < (int)b.len; ) {                        /* in pieces of any size */
      size_t n = 1 + test_below(200);
      if (n > b.len - (size_t)k) n = b.len - (size_t)k;
      client_send(&a, b.data + k, n);
      k += (int)n;
      if (test_below(3) == 0) server_round(g.v, 0);
    }
    (void)sprintf(want, "coins %lu purse %lu", 3 + 5 * (mores - 1), mores);
    if (!wait_for(&g, &a, want)) { fprintf(stderr, "  want %s\n  %.*s\n", want, (int)a.in.len, a.in.data); CHECK(0); }
    CHECK(!client_saw(&a, "BAD") && !client_saw(&a, "Unknown"));
    buf_free(&b);
    time_test_advance_ms(1000);
  }
  client_close(&a);
  game_close(&g);
}

/* Lines that are lost, and letters that are left out ----------------------- */

static void t_too_many(void)
{
  game g;
  client a;
  buffer b;
  int i;
  size_t at, n = 0;
  bag_content(&g);
  g.cfg.v[CFG_RATE_CMD_QUEUE] = 10;
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "anna");
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < 400; i++) buf_add_z(&b, "more\r\n");
  buf_clear(&a.in);
  client_send(&a, b.data, b.len);
  CHECK(wait_for(&g, &a, "some of your lines are lost"));
  seconds(&g, 30);
  client_read(&a);
  for (at = 0; at + 10 < a.in.len; at++) n += memcmp(a.in.data + at, "are lost", 8) == 0;
  CHECK(n >= 1 && n < 60);                                 /* once until nothing waits any more */
  expect(&g, &a, "count", "coins");
  buf_clear(&a.in);
  expect(&g, &a, "count", "coins");
  CHECK(!client_saw(&a, "lost"));
  buf_free(&b);
  client_close(&a);
  game_close(&g);
}

static void t_letters(void)
{
  static const char *const odd[] = { "\303\234", "\342\200\231", "\360\237\230\200", "\351", "\200", "\303\234\303\234\303\234\303\234\303\234\303\234", "\355\240\200", "\302\205" };
  const char *z = odd[test_row()];
  char line[200];
  game g;
  client a;
  bag_content(&g);
  write_file(&g, "commands/echo.lua", "command {} function cmd_echo(pc, args) pc:tell('<' .. args.text .. '>') end");
  CHECK_OK(game_open(&g));
  arrive(&g, &a);
  expect(&g, &a, "new", ": ");
  /* A name is not made from the rest of what was typed. */
  (void)sprintf(line, "%sdouard", z);
  expect(&g, &a, line, "Only the letters A to Z");
  CHECK(!client_saw(&a, "assword"));
  expect(&g, &a, "edouard", "assword");
  (void)sprintf(line, "seven %s green teapots sing", z);
  expect(&g, &a, line, "Only the letters A to Z");
  expect(&g, &a, PASS, "again");
  expect(&g, &a, line, "Only the letters A to Z");
  expect(&g, &a, PASS, "Choose 1-");
  enter_new(&g, &a, "edouard");
  /* In play the rest is said, and it is mentioned now and then. */
  (void)sprintf(line, "echo a%sb", z);
  expect(&g, &a, line, "<ab>");
  CHECK(client_saw(&a, "left out"));
  expect(&g, &a, line, "<ab>");
  CHECK(!client_saw(&a, "left out"));
  time_test_advance_ms(61000);
  expect(&g, &a, line, "<ab>");
  CHECK(client_saw(&a, "left out"));
  expect(&g, &a, "echo plain", "<plain>");
  /* A key that sends a control code is no letter. */
  expect(&g, &a, "echo a\033[Ab", "<a[Ab>");
  CHECK(!client_saw(&a, "left out"));
  expect(&g, &a, "quit", "Choose 1-");
  client_close(&a);
  sign_in(&g, &a, "edouard");
  CHECK(client_saw(&a, "Choose 1-"));
  client_close(&a);
  game_close(&g);
}

const test_case suite_typed[] = {
  { "together", t_together, T_ROWS(ARRAY_LEN(together)) },
  { "ahead", t_ahead, T_PLAIN },
  { "others", t_others, T_PLAIN },
  { "together_storm", t_together_storm, T_ROWS(4) },
  { "too_many", t_too_many, T_PLAIN },
  { "letters", t_letters, T_ROWS(8) },
  { NULL, NULL, 0 }
};
