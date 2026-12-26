/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Everything at once. People who trade while the server is killed, and a crowd
 * that signs up, floods, hangs up and never reads, while an admin reloads
 * broken scripts and makes backups. One person in the middle just plays.
 */
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#define link link_in_unistd                    /* the world has a link of its own */
#include <unistd.h>
#undef link

#include "dump.h"
#include "game.h"

#include "auth.h"
#include "fault.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "store.h"

/* Killed in the middle of trades ------------------------------------------- */

#define TRADERS 6
static const char *const traders[TRADERS] = { "Anna", "Bert", "Carl", "Dora", "Emil", "Fred" };

static const char trade[] =
  "command {}\nfunction cmd_trade(pc)\n"
  "  local all = { pc, pc.location, pc.location:neighbor('east') or pc.location, pc.location:neighbor('west') or pc.location }\n"
  "  for _, other in ipairs(world.pcs()) do all[#all + 1] = other end\n"
  "  for bag in pc:each{ object = 'bag' } do all[#all + 1] = bag.contents end\n"
  "  for i = 1, random(6) do\n";
static const char trade_more[] =
  "    local from, to = pick(all), pick(all)\n"
  "    local some = pick(from:find{ object = pick{ 'coin', 'coin', 'coin', 'bag' } })\n"
  "    if some and not (some.contents and some.contents == to) then some:split(random(some.count)):move_to(to) end\n"
  "    local other = pick(world.pcs()) pc:add('purse', -1) other:add('purse', 1)\n"
  "    if chance(10) then error('a trade that fails half way') end\n"
  "  end\n  if chance(20) then pc:step(pick{ 'east', 'west' }) end\n  pc:tell('Traded.')\nend\n";

/* Everything that anybody has or that lies about. */
static const char sum[] =
  "command {}\nlocal function deep(place, object)\n"
  "  local n = 0\n  for r in place:each{} do\n    if r.object == object then n = n + r.count end\n"
  "    if r.contents then n = n + deep(r.contents, object) end\n  end\n  return n\nend\n"
  "function cmd_sum(pc)\n  local coins, bags, purse = 0, 0, 0\n"
  "  for x = -1, 2 do coins = coins + deep(world.location(x, 0, 0), 'coin') bags = bags + deep(world.location(x, 0, 0), 'bag') end\n";
static const char sum_more[] =
  "  for _, one in ipairs(world.pcs()) do coins = coins + deep(one, 'coin') bags = bags + deep(one, 'bag') purse = purse + one:get('purse') end\n"
  "  pc:tell('All: ' .. coins .. ' coins, ' .. bags .. ' bags, ' .. purse .. ' in purses, ' .. #world.pcs() .. ' people.')\nend\n";

static void trade_until_killed(game *g, int out)
{
  client c[TRADERS];
  int i;
  if (game_open(g) != ERR_OK) _exit(3);
  for (i = 0; i < TRADERS; i++) { sign_in(g, &c[i], traders[i]); expect(g, &c[i], "1", "Here you are."); }
  if (write(out, "!", 1) != 1) _exit(4);
  for (;;) {
    for (i = 0; i < TRADERS; i++) {
      client_read(&c[i]);
      buf_clear(&c[i].in);
      SEND(&c[i], "trade\r\ntrade\r\n");
      server_round(g->v, 0);
    }
    time_test_advance_ms(test_below(400));
  }
}

static void check_sum(game *g)
{
  client c[TRADERS];
  int i;
  CHECK_OK(game_open(g));
  for (i = 0; i < TRADERS; i++) { sign_in(g, &c[i], traders[i]); expect(g, &c[i], "1", "Here you are."); }
  SEND(&c[0], "sum\r\n");
  if (!wait_for(g, &c[0], "All: 60 coins, 6 bags, 6 in purses, 6 people.")) {
    buffer b;
    buf_init(&b, MEM_GENERAL, 0);
    world_dump(server_world(g->v), 1, &b);
    fprintf(stderr, "  %.*s\n%.*s", (int)c[0].in.len, c[0].in.data, (int)b.len, b.data);
    CHECK(0);
  }
  CHECK(total_of(g, "coin") == 10 * TRADERS && total_of(g, "bag") == TRADERS);
  for (i = 0; i < TRADERS; i++) client_close(&c[i]);
  game_close(g);
}

/* Nothing is lost and nothing is there twice, whenever the server dies. */
static void t_trades(void)
{
  game g;
  client c;
  int i;
  char *code;
  bag_content(&g);
  code = malloc(4000);
  CHECK(code != NULL);
  (void)sprintf(code, "%s%s", trade, trade_more);
  write_file(&g, "commands/trade.lua", code);
  (void)sprintf(code, "%s%s", sum, sum_more);
  write_file(&g, "commands/sum.lua", code);
  free(code);
  CHECK_OK(game_open(&g));
  for (i = 0; i < TRADERS; i++) { sign_up(&g, &c, traders[i]); expect(&g, &c, "1", "Your name? "); expect(&g, &c, traders[i], "Here you are."); hang_up(&g, &c); }
  game_close(&g);
  for (i = 0; i < 3; i++) {
    int ends[2], status = 0;
    char one = 0;
    pid_t pid;
    CHECK(pipe(ends) == 0);
    (void)fflush(stderr);
    for (one = (char)test_below(50); one; one--) (void)test_random();      /* so that each does other things */
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) { (void)close(ends[0]); trade_until_killed(&g, ends[1]); }
    (void)close(ends[1]);
    CHECK(read(ends[0], &one, 1) == 1 && one == '!');
    time_sleep_ms((unsigned)test_below(150));
    CHECK(kill(pid, SIGKILL) == 0 && waitpid(pid, &status, 0) == pid);
    if (!WIFSIGNALED(status)) { fprintf(stderr, "  the server ended by itself: %d\n", WEXITSTATUS(status)); CHECK(0); }
    (void)close(ends[0]);
    check_sum(&g);
  }
}

/* A crowd ------------------------------------------------------------------ */

#define CROWD 24
typedef struct person { client c; int open, deaf, known; char name[8]; } person;

static void junk(client *c)
{
  static const char *const lines[] = { "new", "1", "2", "4", "yes", "no", PASS, PASS, PASS, "wrong password 123", "", "more", "count", "away", "look", "quit", "later", "@help", "@script reload all", "\377\373\001", "\377\372\030",
    "\377\360", "\377\364\377\375\006", "{red}", "\033[2J", "say \377\377", "'; DROP TABLE accounts;--", "4294967296", "-1", "\001\002\003", "\377", "quit\r\nquit\r\nquit", "1\r\n1\r\n1" };
  buffer b;
  unsigned n = 1 + (unsigned)test_below(3);
  buf_init(&b, MEM_GENERAL, 0);
  switch (test_below(12)) {
    case 0: while (b.len < 3000) buf_add_c(&b, (char)test_below(256)); break;
    case 1: buf_add_repeat(&b, 'x', 9000); break;                              /* no line at all */
    case 2: for (n = 0; n < 300; n++) buf_add_z(&b, "look\r\n"); break;
    case 3: buf_add_z(&b, lines[test_below(ARRAY_LEN(lines))]); break;         /* half a line */
    default: while (n--) { buf_add_z(&b, lines[test_below(ARRAY_LEN(lines))]); buf_add_z(&b, "\r\n"); } break;
  }
  client_send(c, b.data, b.len);
  buf_free(&b);
}

/* What somebody who wants to play would type now, or NULL for no idea. */
static const char *sensible(const person *p)
{
  static const char *const play[] = { "count", "more", "look", "away", "later", "quit", "Eve", "look" };
  static const char *const asked[][2] = { { "Account name, or new: ", NULL }, { "Name for your account", NULL }, { "assword", PASS }, { "again: ", PASS }, { "Choose 1-", "1" }, { "Your name? ", NULL }, { "> ", "" } };
  char tail[121];
  size_t n = p->c.in.len < 120 ? p->c.in.len : 120, i;
  if (n == 0 || p->deaf) return NULL;
  memcpy(tail, p->c.in.data + p->c.in.len - n, n);
  for (i = 0; i < n; i++) if (tail[i] == 0) tail[i] = ' ';
  tail[n] = 0;
  for (i = 0; i < ARRAY_LEN(asked); i++) {
    if (!strstr(tail, asked[i][0])) continue;
    if (i == 0) return p->known ? p->name : "new";
    if (!asked[i][1]) return p->name;
    return asked[i][1][0] ? asked[i][1] : play[test_below(ARRAY_LEN(play))];
  }
  return NULL;
}

static void act_up(game *g, person *p)
{
  const char *z;
  if (!p->open) {
    if (client_open(&p->c, server_port(g->v)) != ERR_OK) return;
    p->open = 1;
    p->deaf = test_below(8) == 0;
    p->c.plain = 1;
    if (test_below(2)) SETTLE(&p->c);
    return;
  }
  if (!p->deaf) { client_read(&p->c); if (p->c.in.len > 200000) buf_clear(&p->c.in); }
  if (p->c.eof || test_below(25) == 0) { client_close(&p->c); p->open = 0; return; }
  z = sensible(p);
  if (!z || test_below(10) == 0) { junk(&p->c); return; }
  if (client_saw(&p->c, "Your account is ready.")) p->known = 1;
  buf_clear(&p->c.in);
  client_send(&p->c, z, strlen(z));
  SEND(&p->c, "\r\n");
}

static const char *const staff_lines[] = {
  "@session list", "@script reload all", "@script reload all", "@script check all", "@script errors", "@script list", "@backup now", "@backup list", "@db check", "@config list", "@config reload", "@config set rate.cmd_burst 5",
  "@config set rate.cmd_burst 1000", "@config set net.output_max 65536", "@log server 50", "@log script 50", "@stats", "@status", "@save", "@account list", "@char list", "@char give Bob none 1", "@char move Alice 1 0 0",
  "@char move Alice 0 0 0", "@map check m", "@map list", "@motd set {red}Storm!", "@motd clear", "@object list", "@object find coin", "@chunk list", "@chunk show", "@ban list", "@ban add 10.1.2.3 1h rain", "@ban remove 10.1.2.3",
  "@help", "@help account", "count", "more", "look", "yes", "no", "", "@maintenance on", "@maintenance off" };

static void staff_does(game *g, client *c, const person *crowd)
{
  char line[120];
  const char *who = crowd[test_below(CROWD)].name;
  switch (test_below(4)) {
    case 0:
      switch (test_below(7)) {
        case 0: (void)sprintf(line, "@session kick %lu", UL(1 + test_below(200))); break;
        case 1: (void)sprintf(line, "@account lock %s 1m storm", who); break;
        case 2: (void)sprintf(line, "@account unlock %s", who); break;
        case 3: (void)sprintf(line, "@char give %s coin 5", who); break;
        case 4: (void)sprintf(line, "@char move %s 1 0 0", who); break;
        case 5: (void)sprintf(line, "@char delete %s", who); break;
        default: (void)sprintf(line, "@account show %s", who); break;
      }
      /* Not the two who have to stay. */
      if (strstr(line, "kick") && (server_net(g->v)->count < 3 || atoi(line + 14) <= 3)) return;
      break;
    default: (void)sprintf(line, "%s", staff_lines[test_below(ARRAY_LEN(staff_lines))]); break;
  }
  client_send(c, line, strlen(line));
  SEND(c, "\r\n");
}

/* The files change under the server, often into something that cannot work. */
static void edit_content(const game *g)
{
  static const char *const files[] = { "objects/coin.lua", "commands/more.lua", "commands/away.lua", "lib/new.lua" };
  static const char *const texts[][4] = {
    { "object { id = 'coin' }", "object { id = 'coin', name = 'gold coin', value = 2 }", "object { id = 'coin', nothing = 1 ", "object { id = 'bag' }" },
    { "command {} function cmd_more(pc) pc:create('coin', {}, 5) pc:tell('Now ' .. pc:add('purse', 1)) end", "command {} function cmd_more(pc) error('no more') end", "while true do end",
      "command {} function cmd_more(pc) while true do pc:create('coin') end end" },
    { "command {} function cmd_away(pc) pc:move_to(world.location(1, 0, 0)) pc:tell('Moved.') end", "command {} function cmd_away(pc) wait(1) pc:leave_game() end", "", "command { nonsense = 1 }" },
    { "return {}", "return use('lib/new')", "error('at load')", "return ('x'):rep(1 << 40)" }
  };
  size_t f = (size_t)test_below(ARRAY_LEN(files));
  write_file(g, files[f], texts[f][test_below(4)]);
}

static int seen_soon(game *g, client *c, const char *z)
{
  int i;
  for (i = 0; i < 200 && !c->eof; i++) {
    client_read(c);
    if (client_saw(c, z)) return 1;
    server_round(g->v, 1);
  }
  client_read(c);
  return client_saw(c, z);
}

/* Signs in again, however often it takes: the crowd uses up the places and the
 * patience of the server. */
static void come_back(game *g, client *c, const char *name)
{
  static const char *talk[][2] = { { "or new: ", NULL }, { "assword: ", PASS }, { "Choose 1-", "1" } };
  int tries;
  talk[0][1] = name;
  for (tries = 0; tries < 40; tries++) {
    size_t i;
    limits *l = &server_net(g->v)->lim;                    /* the crowd shares the address, and guesses passwords */
    for (i = 0; i < ARRAY_LEN(l->slots); i++) if (l->slots[i]) l->slots[i]->failures = 0;
    client_close(c);
    if (client_open(c, server_port(g->v)) == ERR_OK) {
      c->plain = 1;
      SETTLE(c);
      time_test_advance_ms(100);
      for (i = 0; i < 3 && seen_soon(g, c, talk[i][0]); i++) {
        time_test_advance_ms(1000);
        buf_clear(&c->in);
        client_send(c, talk[i][1], strlen(talk[i][1]));
        SEND(c, "\r\n");
      }
      if (i == 3 && seen_soon(g, c, "> ")) return;
      if (i > 0 && client_saw(c, "> ")) return;               /* still in the world */
    }
    seconds(g, 30);
  }
  fprintf(stderr, "  %s cannot come back, end %d, %lu connections: %.*s\n", name, c->eof, UL(server_net(g->v)->count), (int)c->in.len, c->in.data);
  { buffer b; const session *s = newest(g); fprintf(stderr, "  state %d, hashing %lu\n", s ? (int)s->state : -1, UL(auth_waiting(server_admin(g->v)->hasher))); buf_init(&b, MEM_GENERAL, 0); log_recent(LOG_SERVER, 12, NULL, 0, &b); fprintf(stderr, "%.*s", (int)b.len, b.data); }
  CHECK(0);
}

/* Bob is only looked after between failures. He may have been cut off, but what
 * is his stays his. */
static void look_after(game *g, client *calm)
{
  int tries;
  for (tries = 0; tries < 4; tries++) {
    unsigned i;
    client_read(calm);
    buf_clear(&calm->in);
    SEND(calm, "\r\ncount\r\n");
    for (i = 0; i < 300 && !calm->eof && !client_saw(calm, "coins "); i++) { server_round(g->v, 1); client_read(calm); }
    if (client_saw(calm, "coins 3 purse 1 bag 7.")) return;
    if (client_saw(calm, "coins ")) break;
    come_back(g, calm, "Bob");
  }
  fprintf(stderr, "  %.*s\n", (int)calm->in.len, calm->in.data);
  CHECK(0);
}

/* faults: every round, some of the calls that need memory, files, the database
 * or the network fail. */
static void storm(int faults, unsigned steps)
{
  static const int kinds[] = { FAULT_ALLOC, FAULT_DB, FAULT_FILE, FAULT_SOCKET, FAULT_ALLOC | FAULT_DB, FAULT_ALL };
  static const unsigned long often[] = { 0, 1, 7, 50, 1000 };
  game g;
  client staff, calm;
  person *crowd = calloc(CROWD, sizeof *crowd);
  size_t i, before;
  unsigned step;
  unsigned long failed = 0;
  char why[200];
  CHECK(crowd != NULL);
  bag_content(&g);
  CHECK_OK(dir_make(test_path("content/lib")));
  g.cfg.v[CFG_NET_MAX_SESSIONS] = 20;                       /* so not all of them fit */
  CHECK_OK(game_open(&g));
  sign_up(&g, &staff, "Alice");
  enter_new(&g, &staff, "Alice");
  hang_up(&g, &staff);
  (void)ask_db(&g, "UPDATE accounts SET level = 100 WHERE name = 'Alice'");
  sign_in(&g, &staff, "Alice");
  expect(&g, &staff, "1", "> ");
  expect(&g, &staff, "@status", "Maintenance");
  sign_up(&g, &calm, "Bob");
  enter_new(&g, &calm, "Bob");
  before = mem_used(MEM_SESSION);
  for (i = 0; i < CROWD; i++) { strcpy(crowd[i].name, "Cxa"); crowd[i].name[1] = (char)('a' + i); }
  for (step = 0; step < steps; step++) {
    act_up(&g, &crowd[test_below(CROWD)]);
    act_up(&g, &crowd[test_below(CROWD)]);
    if (test_below(6) == 0) staff_does(&g, &staff, crowd);
    if (test_below(20) == 0) edit_content(&g);
    if (test_below(3) == 0) time_test_advance_ms(test_below(400));
    if (faults && test_below(3) != 0) {
      fault_arm(kinds[(size_t)test_below(ARRAY_LEN(kinds))], 1 + test_below(test_below(2) ? 10 : 400));
      fault_repeat(often[test_below(ARRAY_LEN(often))]);
    }
    server_round(g.v, 0);
    if (faults) { failed += fault_fired(); fault_arm(0, 0); }
    client_read(&staff);
    if (staff.in.len > 100000) buf_clear(&staff.in);
    if (faults && staff.eof) come_back(&g, &staff, "Alice");
    if (step % 100 == 99) {
      look_after(&g, &calm);
      if (!world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  step %u: %s\n", step, why); CHECK(0); }
    }
  }
  test_note("played, accounts", UL(count_rows(&g, "characters")), UL(count_rows(&g, "accounts")));
  test_note("calls that failed", failed, 0);
  for (i = 0; i < CROWD; i++) if (crowd[i].open) client_close(&crowd[i].c);
  free(crowd);
  for (step = 0; server_net(g.v)->count > 2 && step < 1500; step++) {
    server_round(g.v, 1);
    time_test_advance_ms(200);
    if (step > 100) time_sleep_ms(4);                       /* that somebody hung up may take real time to arrive */
    if (step % 50 == 0) look_after(&g, &calm);
  }
  if (server_net(g.v)->count != 2) {
    const network *n = server_net(g.v);
    fprintf(stderr, "  %lu connections are left; Alice %d, Bob %d\n", UL(n->count), staff.eof, calm.eof);
    for (i = 0; i < n->count; i++) {
      const session *s = n->sessions[i];
      fprintf(stderr, "  %lu of %s: state %d for %lu ms, dead %d, busy %d, %u lines, %lu bytes to send, %.0f bytes may come\n", UL(s->id), s->account[0] ? s->account : "nobody", (int)s->state,
              UL(time_mono_ms() - s->state_ms), s->dead, s->busy, s->pending_lines, UL(s->out.len), s->byte_rate.tokens);
    }
    CHECK(0);
  }
  client_read(&staff);
  if (mem_used(MEM_SESSION) > before + 300000) { fprintf(stderr, "  sessions had %lu bytes and have %lu\n", UL(before), UL(mem_used(MEM_SESSION))); CHECK(0); }
  look_after(&g, &calm);
  client_close(&staff);
  client_close(&calm);
  game_close(&g);
}

static void t_crowd(void) { storm(0, 1200); }
static void t_starving(void) { storm(1, 600); }

const test_case suite_storm[] = {
  { "trades", t_trades, T_ROWS(40) },
  { "crowd", t_crowd, T_ROWS(60) },
  { "starving", t_starving, T_ROWS(40) },
  { NULL, NULL, 0 }
};
