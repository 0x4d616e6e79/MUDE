/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What happens at the limits of a whole server: memory, time and queues. Each
 * is reached on purpose, and afterwards the game must go on.
 */
#include "game.h"

#include <stdlib.h>

#include "log.h"
#include "memory.h"
#include "platform_time.h"
#include "script.h"
#include "store.h"

/* A command called name with this body. */
static void add_command(const game *g, const char *name, const char *body)
{
  char file[60], text[3000];
  (void)snprintf(file, sizeof file, "commands/%s.lua", name);
  (void)snprintf(text, sizeof text, "command {} function cmd_%s(pc, args) %s end", name, body);
  write_file(g, file, text);
}

/* Memory ------------------------------------------------------------------- */

static void t_world_memory(void)
{
  game g;
  client c;
  int i, k;
  uint64_t limit;
  bag_content(&g);
  g.cfg.v[CFG_WORLD_MEMORY_MB] = 4;
  add_command(&g, "fill", "local l = world.location(args.words[1] * 40, 100, 0) for i = 1, 60 do l:create('coin', { t = ('x'):rep(4000) .. i }) end pc:tell('Filled.')");
  CHECK_OK(game_open(&g));
  limit = mem_limit(MEM_WORLD);
  CHECK_U(limit, 4194304);
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  for (i = 1; i < 100; i++) {
    char line[30];
    (void)snprintf(line, sizeof line, "fill %d", i);
    buf_clear(&c.in);
    client_send(&c, line, strlen(line));
    SEND(&c, "\r\n");
    CHECK(wait_either(&g, &c, "Filled.", "Something went wrong"));
    CHECK(mem_used(MEM_WORLD) <= limit);
    if (!client_saw(&c, "Filled.")) break;
  }
  CHECK(i > 8 && i < 20);
  /* What is only lying around is saved and put away, and then there is room. */
  settle(&g);
  seconds(&g, 15);
  settle(&g);
  seconds(&g, 3);
  CHECK(mem_used(MEM_WORLD) < limit / 2);
  /* Even if there is no time for anything to be idle. */
  for (i = 20; i < 60; i++) {
    char line[30];
    (void)snprintf(line, sizeof line, "fill %d", i);
    expect(&g, &c, line, "Filled.");
    store_hurry(server_store(g.v));
    for (k = 0; k < 2000 && mem_used(MEM_WORLD) > limit / 8 * 7; k++) server_round(g.v, 2);
    CHECK(k < 2000);
  }
  client_close(&c);
  game_close(&g);
}

/* Nothing can be unloaded here: the player stands on it. The command fails, and that is all. */
static void t_world_memory_here(void)
{
  game g;
  client c;
  uint64_t coins;
  bag_content(&g);
  g.cfg.v[CFG_WORLD_MEMORY_MB] = 4;
  add_command(&g, "fill", "for i = 1, 900 do pc.location:create('coin', { t = ('x'):rep(4000) .. i, u = ('y'):rep(4000) .. i }) end pc:tell('Filled.')");
  add_command(&g, "some", "for i = 1, 150 do pc.location:create('coin', { t = ('x'):rep(4000) .. random(1, 1000000) .. i, u = ('y'):rep(4000) .. i }) end pc:tell('Filled.')");
  add_command(&g, "clear", "for r in pc.location:each{ object = 'coin' } do r:delete() end pc:tell('Cleared.')");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  coins = total_of(&g, "coin");
  expect(&g, &c, "fill", "Something went wrong");
  CHECK_U(total_of(&g, "coin"), coins);
  expect(&g, &c, "some", "Filled.");
  expect(&g, &c, "some", "Filled.");
  expect(&g, &c, "some", "Filled.");
  expect(&g, &c, "some", "Something went wrong");
  CHECK_U(total_of(&g, "coin"), coins + 450);
  seconds(&g, 5);
  settle(&g);
  expect(&g, &c, "where", "At 0.");
  expect(&g, &c, "clear", "Cleared.");
  CHECK_U(total_of(&g, "coin"), coins);
  settle(&g);
  expect(&g, &c, "some", "Filled.");
  client_close(&c);
  game_close(&g);
}

/* A timer that fell into a shortage comes back; one that fails for itself does not. */
static void t_timer_memory(void)
{
  game g;
  client c;
  const ref *r;
  uint64_t limit;
  bag_content(&g);
  write_file(&g, "objects/clock.lua", "object { id = 'clock' } listen { activity = 'timer', handler = 'ring' } function ring(self) self.rings = (self.rings or 0) + 1 self.text = ('x'):rep(4000) self:after(1) end");
  add_command(&g, "wind", "pc.location:create('clock'):after(1) pc:tell('Tick.')");
  add_command(&g, "rings", "pc:tell('rings ' .. tostring(pc.location:find_one{ object = 'clock' }.rings) .. '.')");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  expect(&g, &c, "wind", "Tick.");
  settle(&g);
  r = timer_first(server_world(g.v));
  CHECK(r != NULL);
  limit = mem_limit(MEM_UNDO);
  mem_set_limit(MEM_UNDO, 1);                             /* only what is there already */
  mem_set_limit(MEM_WORLD, 1);
  seconds(&g, 5);
  mem_set_limit(MEM_UNDO, limit);
  mem_set_limit(MEM_WORLD, 0);
  CHECK(timer_first(server_world(g.v)) != NULL);
  seconds(&g, 20);
  expect(&g, &c, "rings", "rings ");
  CHECK(!client_saw(&c, "rings nil"));
  client_close(&c);
  game_close(&g);
}

static void t_undo_memory(void)
{
  game g;
  client c;
  bag_content(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 20000;
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 1000000000;
  g.cfg.v[CFG_BUDGET_CPU_MS] = 600000;
  add_command(&g, "churn", "for i = 1, 1e9 do pc:create('purse', { a = i }):delete() end");
  CHECK_OK(game_open(&g));
  CHECK_U(mem_limit(MEM_UNDO), 33554432);
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  expect(&g, &c, "churn", "Something went wrong");
  CHECK(mem_peak(MEM_UNDO) > 30000000 && mem_peak(MEM_UNDO) <= 33554432);
  CHECK(mem_used(MEM_UNDO) < 300000);
  expect(&g, &c, "count", "coins 3 purse 1 bag 7.");
  client_close(&c);
  game_close(&g);
}

/* Clients that never read. The one with most waiting goes; the others stay. */
static void t_session_memory(void)
{
  game g;
  client good, hog[12], late;
  buffer said;
  size_t i;
  uint64_t limit;
  bag_content(&g);
  g.cfg.v[CFG_NET_OUTPUT_MAX] = 16777216;
  g.cfg.v[CFG_NET_MEMORY_MB] = 4;
  add_command(&g, "flood", "for i = 1, 3 do pc:tell(('x'):rep(60000)) end");
  CHECK_OK(game_open(&g));
  limit = mem_limit(MEM_SESSION);
  CHECK_U(limit, 4194304);
  sign_up(&g, &good, "zoe");
  enter_new(&g, &good, "Zoe");
  for (i = 0; i < ARRAY_LEN(hog); i++) {
    char name[20];
    (void)snprintf(name, sizeof name, "hog%c", (int)('a' + i));
    sign_up(&g, &hog[i], name);
    name[0] = 'H';
    enter_new(&g, &hog[i], name);
  }
  for (i = 0; i < 3000 && server_net(g.v)->count == 1 + ARRAY_LEN(hog); i++) {
    size_t k = i % ARRAY_LEN(hog);
    if (!hog[k].eof) SEND(&hog[k], "flood\r\n");
    rounds(&g, 2);
    CHECK(mem_used(MEM_SESSION) <= limit);
    if (i % 20 == 0) time_test_advance_ms(1000);
  }
  CHECK(server_net(g.v)->count < 1 + ARRAY_LEN(hog));     /* some had to go, and early enough */
  buf_init(&said, MEM_GENERAL, 0);
  log_recent(LOG_SERVER, 1000, "too much memory", 15, &said);
  CHECK(said.len > 0);
  buf_free(&said);
  expect(&g, &good, "where", "At 0.");
  for (i = 0; i < ARRAY_LEN(hog); i++) client_close(&hog[i]);
  seconds(&g, 5);
  rounds(&g, 20);
  /* With little left, nobody new comes in, and those inside do not notice. */
  mem_set_limit(MEM_SESSION, mem_used(MEM_SESSION) + mem_used(MEM_SESSION) / 5);
  CHECK_OK(client_open(&late, server_port(g.v)));
  CHECK(wait_for(&g, &late, "The server is full. Please try again later."));
  expect(&g, &good, "where", "At 0.");
  mem_set_limit(MEM_SESSION, limit);
  client_close(&late);
  arrive(&g, &late);
  client_close(&late);
  client_close(&good);
  game_close(&g);
}

/* An empty buffer that was large once is given back. */
static void t_output_given_back(void)
{
  game g;
  client c;
  bag_content(&g);
  add_command(&g, "much", "pc:tell(('word '):rep(8000)) pc:tell('End.')");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  expect(&g, &c, "much", "End.");
  rounds(&g, 5);
  expect(&g, &c, "where", "At 0.");
  rounds(&g, 5);
  CHECK(newest(&g)->out.cap <= 4096);
  client_close(&c);
  game_close(&g);
}

/* Time --------------------------------------------------------------------- */

/* What a command took is charged once, however it was started. */
static void t_charged_once(void)
{
  game g;
  client c;
  session *s;
  uint64_t before, real, charged;
  bag_content(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 5000;
  g.cfg.v[CFG_BUDGET_CPU_MS] = 600000;
  add_command(&g, "spin", "local s = ('x'):rep(1000000) for i = 1, 60 do s:reverse() end pc:tell('Spun.')");
  add_command(&g, "spinlater", "wait(0) local s = ('x'):rep(1000000) for i = 1, 60 do s:reverse() end pc:tell('Spun.')");
  add_command(&g, "spinrun", "pc:run('spin')");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  s = newest(&g);
  rounds(&g, 3);
  before = s->total_us;
  real = time_mono_us();
  expect(&g, &c, "spin", "Spun.");
  real = time_mono_us() - real;
  charged = s->total_us - before;
  fprintf(stderr, "  typed: charged %lu us in %lu us\n", UL(charged), UL(real));
  CHECK(charged > 5000 && charged <= real);
  before = s->total_us;
  real = time_mono_us();
  expect(&g, &c, "spinlater", "Spun.");
  real = time_mono_us() - real;
  charged = s->total_us - before;
  fprintf(stderr, "  waited: charged %lu us in %lu us\n", UL(charged), UL(real));
  CHECK(charged > 5000 && charged <= real);
  before = s->total_us;
  real = time_mono_us();
  expect(&g, &c, "spinrun", "Spun.");
  real = time_mono_us() - real;
  charged = s->total_us - before;
  fprintf(stderr, "  run: charged %lu us in %lu us\n", UL(charged), UL(real));
  CHECK(charged > 5000 && charged <= real);
  client_close(&c);
  game_close(&g);
}

/* Who makes a character pays for it too, also for what comes after an answer. */
static void t_chargen_charged(void)
{
  game g;
  client c;
  session *s;
  uint64_t before;
  int i;
  bag_content(&g);
  g.cfg.v[CFG_BUDGET_CPU_MS] = 30;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 2000;
  write_file(&g, "chargen.lua", "function chargen(session) while true do local a = session:ask('Again? ') local s = ('x'):rep(1000000) for i = 1, 60 do s:reverse() end end end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "zoe");
  expect(&g, &c, "1", "Again? ");
  s = newest(&g);
  before = s->total_us;
  for (i = 0; i < 40 && s->strikes == 0; i++) {
    buf_clear(&c.in);
    SEND(&c, "yes\r\n");
    CHECK(wait_either(&g, &c, "Again? ", "Please wait"));
  }
  CHECK(s->total_us > before + 20000);
  CHECK_U(s->strikes, 1);
  CHECK(wait_for(&g, &c, "You are moving too quickly. Please wait 10 seconds."));
  buf_clear(&c.in);
  SEND(&c, "yes\r\n");
  rounds(&g, 20);
  CHECK(!client_saw(&c, "Again? "));
  seconds(&g, 11);
  CHECK(wait_for(&g, &c, "You may go on."));
  client_close(&c);
  game_close(&g);
}

/* Many commands that wait and many new ones share one slice of each round. */
static void t_slices(void)
{
  game g;
  client c[6];
  size_t i, k;
  uint64_t least = 0;
  bag_content(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;
  g.cfg.v[CFG_BUDGET_CPU_MS] = 600000;
  g.cfg.v[CFG_WORLD_COMMAND_MS] = 200;
  g.cfg.v[CFG_RATE_CMD_QUEUE] = 1000;
  g.cfg.v[CFG_RATE_BYTES_PER_SEC] = 1048576;
  add_command(&g, "busy", "for k = 1, 9 do start(function() for j = 1, 1000 do local s = ('x'):rep(100000) for i = 1, 100 do s:reverse() end wait(0) end end) end");
  add_command(&g, "work", "local s = ('x'):rep(100000) for i = 1, 100 do s:reverse() end");
  CHECK_OK(game_open(&g));
  for (i = 0; i < ARRAY_LEN(c); i++) {
    char name[20];
    (void)snprintf(name, sizeof name, "bob%c", (int)('a' + i));
    sign_up(&g, &c[i], name);
    name[0] = 'B';
    enter_new(&g, &c[i], name);
  }
  for (i = 0; i < ARRAY_LEN(c); i++) { SEND(&c[i], "busy\r\n"); for (k = 0; k < 200; k++) SEND(&c[i], "work\r\n"); }
  rounds(&g, 3);
  for (i = 0; i < 6; i++) {
    uint64_t from, took;
    time_test_advance_ms(100);
    from = time_mono_us();
    server_round(g.v, 0);
    took = time_mono_us() - from;
    if (i == 0 || took < least) least = took;
  }
  for (i = 0; i < server_net(g.v)->count; i++) CHECK(server_net(g.v)->sessions[i]->pending_lines > 0);
  /* One command may begin just before the end of the slice. */
  fprintf(stderr, "  the shortest round: %lu us\n", UL(least));
  CHECK(least > 150000 && least < 260000);
  for (i = 0; i < ARRAY_LEN(c); i++) client_close(&c[i]);
  game_close(&g);
}

/* Queues ------------------------------------------------------------------- */

/* As many lines may wait as the setting says, however long they are. */
static void t_queue(void)
{
  game g;
  client c;
  session *s;
  buffer all;
  int i, k;
  bag_content(&g);
  g.cfg.v[CFG_RATE_BYTES_PER_SEC] = 1048576;
  g.cfg.v[CFG_INPUT_RAW_BYTES] = 65536;
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  s = newest(&g);
  s->hold_until_ms = time_mono_ms() + 1000000;            /* so that they wait */
  buf_init(&all, MEM_GENERAL, 0);
  for (i = 0; i < 25; i++) {
    for (k = 0; k < 512; k++) buf_add_c(&all, (char)('a' + i));
    buf_add(&all, "\r\n", 2);
  }
  client_send(&c, all.data, all.len);
  for (i = 0; i < 400 && s->pending_lines < 20; i++) server_round(g.v, 2);
  rounds(&g, 20);
  CHECK_U(s->pending_lines, 20);
  CHECK_U(s->pending_len, 20 * 514);
  CHECK(s->pending[2] == 'a' && s->pending[19 * 514 + 2] == 't');
  /* An admin has five times the room, once the next tick has seen it. */
  s->factor = 5;
  seconds(&g, 1);
  client_send(&c, all.data, all.len);
  client_send(&c, all.data, all.len);
  client_send(&c, all.data, all.len);
  client_send(&c, all.data, all.len);
  for (i = 0; i < 400 && s->pending_lines < 100; i++) server_round(g.v, 2);
  rounds(&g, 20);
  CHECK_U(s->pending_lines, 100);
  CHECK_U(s->pending_len, 100 * 514);
  /* Nothing is lost when the room shrinks again. */
  s->factor = 1;
  seconds(&g, 1);
  CHECK_U(s->pending_lines, 100);
  CHECK(s->pending[2] == 'a' && s->pending[19 * 514 + 2] == 't');
  buf_free(&all);
  s->hold_until_ms = 0;
  s->pending_len = 0;
  s->pending_lines = 0;
  rounds(&g, 5);
  expect(&g, &c, "where", "At 0.");
  client_close(&c);
  game_close(&g);
}

/* A new limit for the output counts for those who are here too. */
static void t_output_setting(void)
{
  game g;
  client c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "zoe");
  enter_new(&g, &c, "Zoe");
  CHECK_U(newest(&g)->out.max, 65536);
  server_admin(g.v)->cfg->v[CFG_NET_OUTPUT_MAX] = 8192;
  seconds(&g, 1);
  CHECK_U(newest(&g)->out.max, 8192);
  expect(&g, &c, "where", "At 0.");
  client_close(&c);
  game_close(&g);
}

const test_case suite_limits[] = {
  { "world_memory", t_world_memory, 0 },
  { "world_memory_here", t_world_memory_here, 0 },
  { "timer_memory", t_timer_memory, 0 },
  { "undo_memory", t_undo_memory, 0 },
  { "session_memory", t_session_memory, 0 },
  { "output_given_back", t_output_given_back, 0 },
  { "charged_once", t_charged_once, 0 },
  { "chargen_charged", t_chargen_charged, 0 },
  { "slices", t_slices, 0 },
  { "queue", t_queue, 0 },
  { "output_setting", t_output_setting, 0 },
  { NULL, NULL, 0 }
};
