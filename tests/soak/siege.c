/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Attacks a real server the way hostile users would, for as long as it is told.
 * A few hundred clients play, flood, lie about telnet, never read, break off in
 * the middle, come through the proxy port, and type every admin command with
 * wrong words. Everybody may start the scripts in tests/soak/siege, which try to
 * use up time, memory, tasks and events. Meanwhile files of the game and the
 * configuration are damaged and loaded again, and the server is stopped in the
 * middle of its work.
 *
 * After each round the damage to the files is repaired. Then a person who took no
 * part must be able to play, the server must end when asked or be killed, and its
 * database must be good. Anything else is a failure:
 *
 * With --liar the system lies as well: see liar.c.
 *
 *   siege [--server path] [--clients n] [--rounds n] [--seconds n] [--seed n] [--liar library]
 */
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "buffer.h"
#include "platform_file.h"
#include "platform_net.h"
#include "platform_time.h"

#define CLIENTS_MAX 2000
#define PASSWORD "seven green teapots sing"
#define DIR "build/siege"
#define CONFIG DIR "/mud.conf.lua"
#define ANSWER_MS 90000u               /* the longest that anybody has to wait after the storm */
#define STAFF 4u                       /* accounts made admins before the start; the first is the judge */

typedef enum manner { PLAYS, STAFFS, NOISE, FLOODS, DEAF, SLAMS, DRIPS, PROXIED, LIES, MANNERS } manner;

typedef struct client {
  int fd, in_code, proxied;
  manner how;
  buffer in;
  uint64_t next_ms, until_ms;
  char name[16];
} client;

static client who[CLIENTS_MAX + 1];
static client *const judge = &who[CLIENTS_MAX];
static net_poll_item items[CLIENTS_MAX + 1];
static unsigned port, proxy_port;
static uint64_t dice;
static unsigned long clients = 200;
static const char *path = "build/release/mud", *liar;
static pid_t server;
static unsigned long tally_lines, tally_bytes, tally_connections, tally_reads, tally_stops, tally_files;

/* The same as in liar.c. */
typedef struct orders { volatile int64_t clock_sec; volatile uint32_t often, kinds, told; } orders;
static orders truth, *lies = &truth;

static uint64_t below(uint64_t n)
{
  dice ^= dice << 13;
  dice ^= dice >> 7;
  dice ^= dice << 17;
  return dice % n;
}

#define PICK(list) ((list)[below(ARRAY_LEN(list))])

static void let_it_lie(int yes)
{
  static const uint32_t often[] = { 0, 10, 100, 1000, 5000, 20000 };
  static const int32_t clocks[] = { 0, 0, 1, -1, 3600, -3600, 86400, -86400, 400000000, -400000000, 2147483647, -1798000000 };       /* the last goes back to 1970 */
  if (!liar) return;
  lies->often = yes ? PICK(often) : 0;
  lies->kinds = (uint32_t)below(32);
  lies->clock_sec = !yes ? 0 : below(12) == 0 ? (int64_t)2147483647 * 3 + 1000000000 : PICK(clocks);       /* 2262 is the last year Linux knows */
}

/* Lines -------------------------------------------------------------------- */

static const char *const play_lines[] = {
  "look", "n", "s", "e", "w", "ne", "north", "south", "map", "map off", "search", "inventory", "get all", "drop all", "wield sword", "attack goblin", "kill man", "open door", "close door", "who", "score",
  "buy", "buy", "sell %t", "sell bread", "eat bread", "drink potion", "use %t", "give %t to %a", "give all coins to %a", "give %n coins to innkeeper", "tell %a %t", "emote %t", "say goblin key chest", "open chest", "open %t", "close chest",
  "put %t in %t", "put bag in bag", "put all coins in bag", "put %n coins in bag", "get all from bag", "get all from chest", "get %n coins from chest", "look in %t", "down", "up", "nw", "get %n %t",
  "help", "quit", "say %t", "help %t", "look %t", "get %t", "drop %t", "wield %t", "attack %t", "search %t", "screen %t", "%t", "%t %t %t",
  "bomb", "spin", "paint", "quiz", "shove", "mess", "later", "bomb", "spin", "paint", "quiz", "shove", "mess", "later", "mess", "shove", "shove", "quit" };

static const char *const words[] = {
  "", "yes", "no", "1", "2", "3", "0", "-1", "99999999999999999999", "4294967296", "all", "{red}", "{{", "\"half", "\\", "'; DROP TABLE accounts;--", "%s%s%s%n", "../../../etc/passwd", "\t\t", "north", "a goblin", "new",
  "more", ".", "end", "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", "seven green teapots sing", "me", "here" };

/* %a an account or character, %n a number, %o an object, %r a reference, %p a place, %f a file, %k a setting, %d a time, %t anything */
static const char *const staff_lines[] = {
  "@status", "@stats", "@stats memory", "@stats time", "@stats db", "@stats scripts", "@save", "@backup now", "@backup list", "@db check", "@config list", "@config get %k", "@config set %k %n", "@config set %k %n", "@config reload", "@config reload",
  "@maintenance on %t", "@maintenance off", "@motd show", "@motd set %t", "@motd clear", "@shutdown 9 %t", "@shutdown cancel", "@restart 9 %t", "@restart cancel", "@account list", "@account list %a", "@account list admin locked unseen %d",
  "@account show %a", "@account create %a", "@account lock %a %d %t", "@account unlock %a", "@account mute %a %d %t", "@account unmute %a", "@account password %a", "@account level %a admin", "@account level %a player", "@account rename %a %a",
  "@account delete %a", "@account note %a %t", "@char list", "@char show %a", "@char rename %a %a", "@char transfer %a %a", "@char move %a %p", "@char move %a %p", "@char give %a %o %n", "@char give %a %o 1", "@char take %a %r", "@char delete %a",
  "@who", "@session show %n", "@session kick %a %t", "@session kick %n", "@session hold %a %d", "@session release %a", "@session watch %a", "@session watch stop", "@ban add 10.%n.0.0/16 %d %t", "@ban list", "@ban remove 10.%n.0.0/16", "@say %t",
  "@tell %a %t", "@look", "@look %p", "@goto %a", "@goto %p", "@summon %a", "@ref show %r", "@ref set %r %t %t", "@ref set %r value %n", "@ref unset %r value", "@ref move %r %p", "@ref move %r %a", "@ref delete %r", "@spawn %o %n %p", "@spawn %o %n here",
  "@spawn %o 1000 here", "@object list", "@object list %t", "@object show %o", "@object find %o", "@object delete %o", "@object clear %o", "@object clear %o %p", "@terrain set %o %p", "@region set %o %p", "@map list", "@map check %f", "@map import %f", "@map import harbor", "@map import docks", "@map check all", "@map import all",
  "@chunk list", "@chunk show %p", "@script list", "@script check all", "@script check %f", "@script reload all", "@script reload all", "@script reload %f", "@script errors", "@script disable %f", "@script enable %f", "@script trace %a 5", "@script trace %r 5",
  "@log server %n %t", "@log script %n", "@audit", "@audit %a %t %d", "@help", "@help %t", "look", "yes", "yes", "bomb", "mess", "shove", "quit" };

static const char *const things[] = { "dagger", "sack", "echo", "ticker", "goblin", "goblin_spawner", "wooden_door", "locked_door", "poison", "hit_points", "mortal", "manny_sword", "rat", "sea_chest", "leather_bag", "coin", "recovery", "innkeeper", "healing_potion", "bread", "water", "plank_floor", "the_docks", "no_such_thing" };
static const char *const files[] = { "all", "harbor", "docks", "cellar", "inn", "commands/buy.lua", "commands/give.lua", "objects/sea_chest.lua", "commands/look.lua", "commands/mess.lua", "objects/goblin.lua", "objects/ticker.lua", "lib/things.lua", "prompt.lua", "chargen.lua", "maps/harbor.lua", "nothing.lua", "../x" };
static const char *const settings[] = {
  "rate.cmd_burst", "rate.cmd_per_sec", "rate.cmd_queue", "rate.bytes_per_sec", "rate.sessions_per_ip", "budget.window_ms", "budget.cpu_ms", "hold.base_sec", "hold.max_strikes", "act.distance_max", "act.depth_max", "act.queue_max", "obj.mods_max", "obj.refs_max", "obj.chunk_max",
  "obj.nest_max", "value.bytes_max", "value.depth_max", "script.handler_instr", "script.command_instr", "script.command_ms", "script.pattern_steps", "script.tasks_max", "script.tasks_per_pc", "world.tick_ms", "world.command_ms", "world.timer_ms", "world.unload_sec",
  "db.save_ms", "db.backup_keep", "log.bytes_max", "log.keep", "session.login_sec", "session.idle_sec", "session.linkdead_sec", "account.characters_max", "input.dropped_per_min", "net.output_max", "net.port", "script.memory_mb", "nothing.at_all" };

static void add_somebody(buffer *b)
{
  char name[16];
  (void)snprintf(name, sizeof name, "Pl%c%c", (char)('a' + below(4)), (char)('a' + below(26)));
  buf_add_z(b, name);
}

static void add_number(buffer *b)
{
  static const char *const odd[] = { "0", "1", "-1", "4294967295", "18446744073709551616", "1000000", "", "x", "1.5" };
  if (below(5) == 0) buf_add_z(b, PICK(odd)); else buf_addf(b, "%lu", UL(below(below(2) ? 20 : 3000)));
}

static void add_line(buffer *b, const char *z)
{
  static const char *const spans[] = { "1s", "5s", "10m", "2h", "0s", "9999999d", "-1s", "x" };
  static const char *const far[] = { "100 40 0", "104 42 0", "2147483647 -2147483648 0", "1 2", "0 0 99999", "-500 900 3" };
  for (; *z; z++) {
    if (*z != '%') { buf_add_c(b, *z); continue; }
    switch (*++z) {
      case 'a': add_somebody(b); break;
      case 'n': add_number(b); break;
      case 'o': buf_add_z(b, PICK(things)); break;
      case 'r': buf_addf(b, "%lu", UL(1000 + below(5000))); break;
      case 'p': if (below(3) == 0) buf_add_z(b, PICK(far)); else buf_addf(b, "%lu %lu 0", UL(90 + below(30)), UL(30 + below(20))); break;
      case 'f': buf_add_z(b, PICK(files)); break;
      case 'k': buf_add_z(b, PICK(settings)); break;
      case 'd': buf_add_z(b, PICK(spans)); break;
      default: buf_add_z(b, PICK(words)); break;
    }
  }
  buf_add_z(b, "\r\n");
  tally_lines++;
}

/* Clients ------------------------------------------------------------------- */

static void hang_up(client *c, uint64_t wait_ms)
{
  if (c->fd >= 0) {
    struct linger now;
    now.l_onoff = 1;
    now.l_linger = 0;
    if (below(2)) (void)setsockopt(c->fd, SOL_SOCKET, SO_LINGER, &now, sizeof now);      /* a reset, and no farewell */
    net_close(c->fd);
  }
  c->fd = -1;
  c->next_ms = time_mono_ms() + wait_ms;
}

static void put(client *c, const char *p, size_t n)
{
  long sent = net_write(c->fd, p, n);
  if (sent > 0) tally_bytes += (unsigned long)sent;
}

static void put_line(client *c, const char *z)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  add_line(&b, z);
  put(c, b.data, b.len);
  buf_free(&b);
}

static void put_proxy_line(client *c)
{
  static const char *const wrong[] = { "PROXY\r\n", "PROXY UNKNOWN\r\n", "PROXY TCP4 1.2.3.4 1.2.3.4 1\r\n", "PROXY TCP4 256.1.1.1 1.1.1.1 1 1\r\n", "GET / HTTP/1.1\r\n\r\n", "\r\n", "PROXY TCP6 ::1 ::1 1 2 3\r\n", "\r\nPROXY TCP4 1.1.1.1 1.1.1.1 1 1\r\n", "" };
  char line[120];
  /* The judge has an address of its own: that of the others is soon known for wrong passwords. */
  if (c == judge) { static const char mine[] = "PROXY TCP4 192.0.2.7 127.0.0.1 1 4001\r\n"; put(c, mine, sizeof mine - 1); return; }
  if (below(4) == 0) { const char *z = PICK(wrong); put(c, z, strlen(z)); return; }
  if (below(2)) (void)snprintf(line, sizeof line, "PROXY TCP4 10.%lu.%lu.%lu 127.0.0.1 %lu 4001\r\n", UL(below(256)), UL(below(4)), UL(below(256)), UL(1 + below(65535)));
  else (void)snprintf(line, sizeof line, "PROXY TCP6 2001:db8:%lx::%lx ::1 %lu 4001\r\n", UL(below(16)), UL(below(65536)), UL(1 + below(65535)));
  put(c, line, strlen(line));
}

/* Never waits: while the server is stopped, the queue of new connections fills up. */
static err reach(unsigned to, int *fd)
{
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons((unsigned short)to);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  *fd = socket(AF_INET, SOCK_STREAM, 0);
  if (*fd < 0) return ERR_IO;
  (void)fcntl(*fd, F_SETFD, FD_CLOEXEC);                   /* the server does not inherit it */
  if (fcntl(*fd, F_SETFL, O_NONBLOCK) == 0 && (connect(*fd, (struct sockaddr *)&a, sizeof a) == 0 || errno == EINPROGRESS)) return ERR_OK;
  (void)close(*fd);
  return ERR_IO;
}

static void arrive(client *c, manner how, const char *name)
{
  c->proxied = c == judge || how == PROXIED || (how != STAFFS && below(8) == 0);
  c->how = how;
  c->in_code = 0;
  buf_clear(&c->in);
  if (reach(c->proxied ? proxy_port : port, &c->fd) != ERR_OK) { c->fd = -1; c->next_ms = time_mono_ms() + 200 + below(1000); return; }
  tally_connections++;
  if (name) strcpy(c->name, name);
  else if (how == STAFFS) (void)snprintf(c->name, sizeof c->name, "Staff%c", (char)('a' + 1 + below(STAFF - 1)));
  else { buffer b; buf_init(&b, MEM_GENERAL, 0); add_somebody(&b); memcpy(c->name, b.data, b.len); c->name[b.len] = 0; buf_free(&b); }
  c->until_ms = time_mono_ms() + 200 + below(below(4) ? 20000 : 1000);
  if (c->proxied) put_proxy_line(c);
  if (below(3)) put(c, "\377\374\037\377\374\030", 6);
  c->next_ms = time_mono_ms();
}

/* Random bytes, or nothing but telnet commands. */
static void make_noise(client *c)
{
  char b[2000];
  size_t n = 1 + below(sizeof b), i;
  uint64_t kind = below(3);
  for (i = 0; i < n; i++) {
    if (kind == 0) b[i] = (char)below(256);
    else if (kind == 1) b[i] = (char)(below(2) ? 255 : 230 + below(26));
    else b[i] = "\377\372\030\037\001\360\r\n\0a\033[;0"[below(14)];
  }
  put(c, b, n);
}

static void flood(client *c)
{
  static char b[65536];
  static const char *const again[] = { "look\r\n", "x", "say hello\r\n", "\r\n", "\377\373\001", "new\r\n", "bomb\r\n", "\377\372\037" };
  const char *z = PICK(again);
  size_t n = strlen(z), i;
  for (i = 0; i < sizeof b; i++) b[i] = z[i % n];
  for (i = 0; i < 8; i++) put(c, b, sizeof b);
}

static int ends_with_any(const client *c, const char *z)
{
  size_t n = strlen(z), i, from = c->in.len > 160 ? c->in.len - 160 : 0;
  for (i = from; i + n <= c->in.len; i++) if (memcmp(c->in.data + i, z, n) == 0) return 1;
  return 0;
}

static int saw(const client *c, const char *z)
{
  size_t n = strlen(z), i;
  for (i = 0; i + n <= c->in.len; i++) if (memcmp(c->in.data + i, z, n) == 0) return 1;
  return 0;
}

/* What is asked, and what to type. NULL is the name of the client. */
static const char *const talk[][2] = {
  { "or new: ", NULL }, { "ame for your", NULL }, { "again: ", PASSWORD }, { "assword: ", PASSWORD }, { "Type yes", "yes" }, { "Choose 1-", "1" }, { "your name? ", NULL }, { "Press Enter", "" } };

static int unknown;                    /* the judge has no account yet */

/* Returns 0 when there is no question to be seen. */
static int answer(client *c)
{
  size_t i;
  for (i = 0; i < ARRAY_LEN(talk); i++) {
    const char *z = talk[i][1] ? talk[i][1] : c->name;
    if (!ends_with_any(c, talk[i][0])) continue;
    if (i == 0 && (c == judge ? unknown : below(3) == 0)) z = "new";
    if (c != judge && below(12) == 0) z = PICK(words);
    buf_clear(&c->in);
    put_line(c, z);
    return 1;
  }
  return 0;
}

static void act(client *c)
{
  c->next_ms = time_mono_ms() + below(300);
  if (c->fd < 0) { arrive(c, below(3) == 0 ? PLAYS : (manner)below(MANNERS), NULL); return; }
  if (time_mono_ms() > c->until_ms) { hang_up(c, below(500)); return; }
  switch (c->how) {
    case NOISE: make_noise(c); return;
    case FLOODS: if (!answer(c)) flood(c); return;
    case SLAMS: if (below(2)) make_noise(c); hang_up(c, below(100)); return;
    case DRIPS: { static const char slow[] = "new\r\nPlaa\r\n\377\373\037\377\372\037\0\120\0\030\377\360look\r\n"; put(c, slow + below(sizeof slow - 1), 1); c->next_ms = time_mono_ms() + 20; return; }
    case LIES: put_line(c, PICK(words)); return;
    default: break;
  }
  if (answer(c)) return;
  if (c->how == DEAF) { put_line(c, below(2) ? "paint" : PICK(play_lines)); return; }
  if (c->how == STAFFS) { put_line(c, PICK(staff_lines)); return; }
  put_line(c, PICK(play_lines));
}

static void read_from(client *c)
{
  char b[8192];
  long n, i;
  int rounds = 0;
  while ((n = net_read(c->fd, b, sizeof b)) > 0) {
    tally_reads += (unsigned long)n;
    for (i = 0; i < n; i++) {
      if (c->in_code) c->in_code = !((b[i] >= 'a' && b[i] <= 'z') || (b[i] >= 'A' && b[i] <= 'Z'));
      else if (b[i] == 27) c->in_code = 1;
      else buf_add_c(&c->in, b[i]);
    }
    if (c->in.len > 100000 && c != judge) buf_clear(&c->in);
    if (++rounds > 20) return;
  }
  if (n == NET_EOF || n == NET_ERROR) hang_up(c, below(1000));
}

/* Lets the time pass and reads what comes. */
static void turn(int storm)
{
  size_t i, n = 0;
  static size_t index[CLIENTS_MAX + 1];
  uint64_t now = time_mono_ms();
  if (storm) for (i = 0; i < clients; i++) if (now >= who[i].next_ms) act(&who[i]);
  for (i = 0; i <= CLIENTS_MAX; i++) {
    if (who[i].fd < 0 || (who[i].how == DEAF && now + 100 < who[i].until_ms && who[i].in.len > 3000)) continue;
    items[n].fd = who[i].fd;
    items[n].want = NET_IN;
    items[n].got = 0;
    index[n++] = i;
  }
  if (net_poll(items, n, 5) > 0) for (i = 0; i < n; i++) if (items[i].got) read_from(&who[index[i]]);
}

/* The server ---------------------------------------------------------------- */

static pid_t start(const char *option, const char *word)
{
  pid_t pid = fork();
  if (pid == 0) {
    if (!freopen(option ? DIR "/check.txt" : DIR "/server.txt", option ? "w" : "a", stderr) || dup2(fileno(stderr), 1) < 0) _exit(126);
    if (liar && !option && (setenv("LIAR", DIR "/liar", 1) != 0 || setenv("LD_PRELOAD", liar, 1) != 0)) _exit(126);
    if (word) (void)execl(path, path, "--config", CONFIG, option, word, (char *)NULL);
    else if (option) (void)execl(path, path, "--config", CONFIG, option, (char *)NULL);
    else (void)execl(path, path, "--config", CONFIG, (char *)NULL);
    _exit(127);
  }
  return pid;
}

static void fail(const char *what)
{
  fprintf(stderr, "FAILED: %s; see " DIR "\n", what);
  if (server > 0) (void)kill(server, SIGABRT);
  exit(1);
}

/* The exit code, or minus the signal. */
static int ending(pid_t pid, unsigned wait_ms)
{
  int status;
  uint64_t from = time_mono_ms();
  while (waitpid(pid, &status, WNOHANG) != pid) {
    if (time_since(time_mono_ms(), from) > wait_ms) fail("a program that does not end");
    turn(0);
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
}

static void must_live(void)
{
  int status;
  if (waitpid(server, &status, WNOHANG) != server) return;
  server = 0;
  fprintf(stderr, "the server ended with %s %d\n", WIFEXITED(status) ? "code" : "signal", WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
  fail("the server is gone");
}

static void must_end(const char *option, const char *word)
{
  int code = ending(start(option, word), 600000);
  if (code != 0) { fprintf(stderr, "%s ended with %d\n", option, code); fail("the server's own check; see check.txt"); }
}

/* Whether the server says that it had no memory for a script, a moment ago. */
static int short_of_memory(void)
{
  char last[4096];
  size_t n = 0;
  FILE *f = fopen(DIR "/server.txt", "rb");
  if (!f) return 0;
  if (fseek(f, -(long)sizeof last + 1, SEEK_END) == 0) n = fread(last, 1, sizeof last - 1, f);
  (void)fclose(f);
  last[n] = 0;
  return strstr(last, "out of memory") != NULL;
}

/* Too much lies where the judge is, or would enter. That can be put right, from
 * the menu as well, and here it is done as an admin would do it. */
static void clear_the_way(void)
{
  static const char *const things[] = { "goblin", "dagger", "ticker", "sack", "echo", "goblin_spawner", "manny_sword" };
  static const char *const places[] = { "100 40 0", "0 0 0" };
  uint64_t from = time_mono_ms(), again;
  size_t i, k;
  printf("  the world is too full; the admin clears it\n");
  for (i = 0; i < ARRAY_LEN(places); i++) for (k = 0; k < ARRAY_LEN(things); k++) {
    char line[80];
    (void)sprintf(line, "@object clear %s %s", things[k], places[i]);
    while (!saw(judge, "There is no ")) {
      if (time_since(time_mono_ms(), from) > ANSWER_MS || judge->fd < 0) return;
      buf_clear(&judge->in);
      put_line(judge, line);
      again = time_mono_ms() + 3000;
      while (judge->fd >= 0 && time_mono_ms() < again && !saw(judge, "There is no ") && !saw(judge, " are deleted") && !saw(judge, "Nothing was changed")) {
        if (ends_with_any(judge, "Type yes") || ends_with_any(judge, "assword: ")) (void)answer(judge);
        must_live();
        turn(0);
      }
    }
    buf_clear(&judge->in);
  }
  put_line(judge, "");
}

/* Types a line as the judge and waits for the answer. Right after the storm the
 * server may say that it cannot store anything, so the line is typed again. */
static void judge_types(const char *line, const char *want)
{
  uint64_t from = time_mono_ms(), again = from + 3000;
  int cleared = 0;
  buf_clear(&judge->in);
  put_line(judge, line);
  while (!saw(judge, want)) {
    if (!cleared && saw(judge, "Something went wrong") && short_of_memory()) {
      cleared = 1;
      clear_the_way();
      from = time_mono_ms();
      again = 0;
    }
    if (time_mono_ms() > again && judge->fd >= 0) { put_line(judge, line); again = time_mono_ms() + 3000; }
    if (judge->fd < 0) { fprintf(stderr, "cut off after \"%s\": %.*s\n", line, (int)judge->in.len, judge->in.data); fail("the judge was thrown out"); }
    if (time_since(time_mono_ms(), from) > ANSWER_MS) { fprintf(stderr, "\"%s\" wants \"%s\" and has: %.*s\n", line, want, (int)judge->in.len, judge->in.data ? judge->in.data : ""); fail("no answer, or a wrong one"); }
    must_live();
    if (ends_with_any(judge, "Type yes") || ends_with_any(judge, "assword: ")) (void)answer(judge);
    turn(0);
  }
}

/* Signs in or up as one of the staff; ends in the game. */
static void judge_enters(const char *name)
{
  uint64_t from = time_mono_ms();
  hang_up(judge, 0);
  for (;;) {
    if (time_since(time_mono_ms(), from) > ANSWER_MS) { fprintf(stderr, "%.*s\n", (int)judge->in.len, judge->in.data ? judge->in.data : ""); fail("nobody can sign in"); }
    must_live();
    if (judge->fd < 0 && time_mono_ms() >= judge->next_ms) arrive(judge, STAFFS, name);
    turn(0);
    if (judge->fd >= 0 && saw(judge, "The world is too full")) { clear_the_way(); from = time_mono_ms(); }
    if (judge->fd < 0 || answer(judge)) continue;
    if (judge->in.len > 2 && memcmp(judge->in.data + judge->in.len - 2, "> ", 2) == 0) return;
  }
}

/* The files ------------------------------------------------------------------ */

static const char *const game_files[] = {
  "chargen.lua", "prompt.lua", "commands/look.lua", "commands/get.lua", "commands/map.lua", "commands/attack.lua", "commands/mess.lua", "commands/shove.lua", "commands/later.lua", "lib/things.lua", "maps/harbor.lua", "maps/docks.lua",
  "objects/goblin.lua", "objects/goblin_spawner.lua", "objects/wooden_door.lua", "objects/mortal.lua", "objects/hit_points.lua", "objects/ticker.lua", "objects/echo.lua", "objects/sack.lua", "objects/dagger.lua", "objects/water.lua" };

typedef struct copying { const char *from, *to, *sub; } copying;

static err copy_file(void *ctx, const char *name)
{
  const copying *k = ctx;
  char a[PATH_TEXT_MAX], b[PATH_TEXT_MAX];
  char *data;
  size_t n;
  err e;
  (void)snprintf(a, sizeof a, "%s/%s/%s", k->from, k->sub, name);
  (void)snprintf(b, sizeof b, "%s/%s/%s", k->to, k->sub, name);
  e = file_read_all(a, 1000000, &data, &n);
  if (e != ERR_OK) return e;
  e = file_write_all(b, data, n);
  free(data);
  return e;
}

static void copy_dir(const char *from, const char *to, const char *sub)
{
  copying k;
  char b[PATH_TEXT_MAX];
  k.from = from;
  k.to = to;
  k.sub = sub;
  (void)snprintf(b, sizeof b, "%s/%s", to, sub);
  if (dir_make(b) != ERR_OK) fail("cannot make a directory");
  (void)snprintf(b, sizeof b, "%s/%s", from, sub);
  if (dir_each(b, ".lua", copy_file, &k) != ERR_OK) fail("cannot copy the game");
}

static void repair_files(void)
{
  static const char *const subs[] = { ".", "commands", "lib", "maps", "objects" };
  size_t i;
  for (i = 0; i < ARRAY_LEN(subs); i++) copy_dir("content", DIR "/content", subs[i]);
  copy_dir("tests/soak/siege", DIR "/content", "commands");
  copy_dir("tests/soak/siege", DIR "/content", "objects");
}

/* A file cut short, with wrong bytes, with another text, or gone. */
static void damage_file(void)
{
  static const char *const texts[] = { "", "while true do end", "return", "error('no')", "object { id = 'dagger' }", "command {} function cmd_look() end", "\033Lua", "local a <close> = setmetatable({}, { __close = function() while true do end end })" };
  char name[PATH_TEXT_MAX];
  char *data = NULL;
  size_t n, i;
  (void)snprintf(name, sizeof name, DIR "/content/%s", PICK(game_files));
  tally_files++;
  if (below(4) == 0) { const char *z = PICK(texts); (void)file_write_all(name, z, strlen(z)); return; }
  if (below(6) == 0) { (void)file_remove(name); return; }
  if (file_read_all(name, 1000000, &data, &n) != ERR_OK || n == 0) { free(data); repair_files(); return; }
  if (below(3) == 0) n = below(n);
  else for (i = 0; i <= below(4); i++) data[below(n)] = (char)(below(2) ? below(256) : 32 + below(95));
  (void)file_write_all(name, data, n);
  free(data);
}

static char cwd[400];

static void write_config(int broken)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "return { ['dir.content'] = '%s/" DIR "/content', ['dir.var'] = '%s/" DIR "/var', ['net.port'] = %u, ['net.proxy_port'] = %u,\n", cwd, cwd, port, proxy_port);
  buf_add_z(&b, " ['rate.conn_per_ip_min'] = 100000, ['rate.sessions_per_ip'] = 4000, ['rate.signups_per_ip_hour'] = 100000, ['auth.memory_kb'] = 64, ['auth.passes'] = 1,\n");
  buf_addf(&b, " ['net.max_sessions'] = %lu, ['net.memory_mb'] = %lu, ['world.memory_mb'] = %lu, ['script.memory_mb'] = %lu, ['world.unload_sec'] = %lu, ['db.save_ms'] = %lu,\n",
           UL(clients / 2 + below(clients)), UL(8 + below(64)), UL(8 + below(200)), UL(16 + below(112)), UL(1 + below(10)), UL(50 + below(3000)));
  buf_addf(&b, " ['world.tick_ms'] = %lu, ['log.bytes_max'] = 100000, ['log.keep'] = 2, ['db.backup_keep'] = 2, ['session.linkdead_sec'] = %lu, ['session.login_sec'] = %lu, ['script.tasks_max'] = %lu,\n",
           UL(10 + below(200)), UL(below(5)), UL(5 + below(20)), UL(10 + below(3000)));
  buf_addf(&b, " ['rate.cmd_per_sec'] = %lu, ['budget.cpu_ms'] = %lu, ['hold.base_sec'] = 1, ['hold.max_strikes'] = %lu, ['net.output_max'] = %lu }\n", UL(4 + below(100)), UL(100 + below(5000)), UL(3 + below(50)), UL(4096 + below(100000)));
  if (broken) { if (below(2)) b.len = below(b.len); else b.data[below(b.len)] = (char)below(256); }
  if (file_write_all(CONFIG, b.data, b.len) != ERR_OK) fail("cannot write the configuration");
  buf_free(&b);
}

/* A round ------------------------------------------------------------------- */

static void begin(void)
{
  int code;
  /* Beginning on a bad day: it runs, or it says why not. */
  if (liar) {
    let_it_lie(1);
    server = start(NULL, NULL);
    time_sleep_ms((unsigned)below(1500));
    let_it_lie(0);
    (void)kill(server, SIGTERM);
    code = ending(server, 60000);
    if (code < 0 && code != -SIGTERM) { fprintf(stderr, "signal %d\n", -code); fail("a wrong end at the beginning"); }      /* SIGTERM may come before the server listens to it */
    must_end("--check-db", NULL);
  }
  server = start(NULL, NULL);
  judge_enters("Staffa");
}

static void storm(uint64_t length_ms)
{
  uint64_t from = time_mono_ms(), next = from + 1000, stopped = 0;
  while (time_since(time_mono_ms(), from) < length_ms) {
    uint64_t now = time_mono_ms();
    turn(1);
    if (!stopped) must_live();
    if (now < next) continue;
    next = now + below(400);
    if (stopped) { (void)kill(server, SIGCONT); stopped = 0; continue; }
    if (below(3) == 0) let_it_lie(1);
    switch (below(12)) {
      case 0: (void)kill(server, SIGSTOP); stopped = 1; next = now + below(1500); tally_stops++; break;
      case 1: write_config(1); break;
      case 2: write_config(0); break;
      case 3: repair_files(); break;
      case 4: (void)file_remove(DIR "/var/log/server.log"); break;
      default: damage_file(); break;
    }
  }
  (void)kill(server, SIGCONT);
  let_it_lie(0);
}

/* The storm is over: everything has to be as before. */
static void calm(void)
{
  size_t i;
  uint64_t from = time_mono_ms();
  for (i = 0; i < clients; i++) hang_up(&who[i], 0);
  repair_files();
  write_config(0);
  judge_enters("Staffa");
  judge_types("@maintenance off", "Done.");
  judge_types("@shutdown cancel", "> ");
  judge_types("@restart cancel", "> ");
  judge_types("@config reload", "> ");
  judge_types("@script reload all", "The new version is running");
  judge_types("@db check", "The database is good.");
  judge_types("say All is well.", "All is well.");
  judge_types("@save", "Everything is saved.");
  judge_types("look", "> ");
  printf("  calm after %.1f s\n", (double)time_since(time_mono_ms(), from) / 1000.0);
}

static void end(void)
{
  static const char *const names[] = { "killed at once", "killed while it saves", "SIGTERM", "SIGTERM and killed", "@shutdown", "@restart" };
  size_t how = below(ARRAY_LEN(names)), i;
  int code, want = 0;
  siginfo_t gone;
  /* A little more trouble, so that there is something to save. */
  if (below(2)) let_it_lie(1);
  for (i = 0; i < 300; i++) turn(1);
  must_live();
  switch (how) {
    case 0: (void)kill(server, SIGKILL); want = -SIGKILL; break;
    case 1: put_line(judge, "@save"); for (i = below(20); i; i--) turn(1); (void)kill(server, SIGKILL); want = -SIGKILL; break;
    case 2: (void)kill(server, SIGTERM); break;
    case 3: (void)kill(server, SIGTERM); time_sleep_ms((unsigned)below(100)); (void)kill(server, SIGKILL); break;
    default:
      put_line(judge, how == 4 ? "@shutdown 0" : "@restart 0");
      want = how == 4 ? 0 : 75;
      for (i = 0; i < 200; i++) { turn(0); if (ends_with_any(judge, "Type yes") || ends_with_any(judge, "assword: ")) (void)answer(judge); }
      /* With such a system the order may be lost on its way. Then the admin does it by hand. */
      if (liar) {
        memset(&gone, 0, sizeof gone);
        for (i = 0; i < 400 && kill(server, 0) == 0 && waitid(P_PID, (id_t)server, &gone, WEXITED | WNOHANG | WNOWAIT) == 0 && !gone.si_pid; i++) { turn(0); time_sleep_ms(20); }
        if (i == 400) { printf("  by hand; the admin saw: %.*s\n", (int)judge->in.len, judge->in.data ? judge->in.data : ""); let_it_lie(0); (void)kill(server, SIGTERM); want = 0; }
      }
      break;
  }
  code = ending(server, 60000);
  server = 0;
  if (how == 3 && code == -SIGKILL) want = code;
  if (liar && code > 0) want = code;                       /* it may say that not all was stored */
  let_it_lie(0);
  if (code != want) { fprintf(stderr, "%s: ended with %d instead of %d\n", names[how], code, want); fail("a wrong end"); }
  must_end("--check-db", NULL);
  printf("  %s: the database is good\n", names[how]);
}

int main(int argc, char **argv)
{
  unsigned long rounds = 10, seconds = 20, i;
  char text[PATH_TEXT_MAX];
  int spare[2];
  dice = 88172645463325252ul;
  for (i = 1; i + 1 < (unsigned long)argc; i += 2) {
    unsigned long v = strtoul(argv[i + 1], NULL, 10);
    if (strcmp(argv[i], "--server") == 0) path = argv[i + 1];
    else if (strcmp(argv[i], "--liar") == 0) liar = argv[i + 1];
    else if (strcmp(argv[i], "--clients") == 0) clients = v;
    else if (strcmp(argv[i], "--rounds") == 0) rounds = v;
    else if (strcmp(argv[i], "--seconds") == 0) seconds = v;
    else if (strcmp(argv[i], "--seed") == 0) dice ^= v * 0x9e3779b97f4a7c15ul;
    else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
  }
  if (clients == 0 || clients > CLIENTS_MAX) { fprintf(stderr, "1 to %d clients\n", CLIENTS_MAX); return 2; }
  (void)net_raise_fd_limit(CLIENTS_MAX + 64);
  (void)process_init();
  (void)setvbuf(stdout, NULL, _IOLBF, 0);
  for (i = 0; i <= CLIENTS_MAX; i++) { buf_init(&who[i].in, MEM_GENERAL, 0); who[i].fd = -1; }
  if (net_listen(&port, 1, &spare[0]) != ERR_OK || net_listen(&proxy_port, 1, &spare[1]) != ERR_OK || !getcwd(cwd, sizeof cwd)) return 2;
  net_close(spare[0]);
  net_close(spare[1]);
  if (dir_make(DIR "/var") != ERR_OK) { fprintf(stderr, "cannot make " DIR "\n"); return 2; }
  (void)file_remove(DIR "/server.txt");
  { static const char *const old[] = { "/var/mud.db", "/var/mud.db-wal", "/var/mud.db-shm" };
    for (i = 0; i < ARRAY_LEN(old); i++) { (void)snprintf(text, sizeof text, DIR "%s", old[i]); (void)file_remove(text); } }
  repair_files();
  write_config(0);
  if (liar) {
    int fd = open(DIR "/liar", O_RDWR | O_CREAT | O_TRUNC, 0600);
    void *p = fd >= 0 && ftruncate(fd, sizeof *lies) == 0 ? mmap(NULL, sizeof *lies, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (p == MAP_FAILED) { fprintf(stderr, "cannot give orders to the liar\n"); return 2; }
    lies = p;
  }
  server = start(NULL, NULL);
  unknown = 1;
  for (i = 0; i < STAFF; i++) { (void)snprintf(text, sizeof text, "Staff%c", (char)('a' + i)); judge_enters(text); }
  unknown = 0;
  (void)kill(server, SIGTERM);
  if (ending(server, 60000) != 0) fail("a wrong end");
  for (i = 0; i < STAFF; i++) { (void)snprintf(text, sizeof text, "Staff%c", (char)('a' + i)); must_end("--make-admin", text); }
  for (i = 1; i <= rounds; i++) {
    printf("Round %lu\n", i);
    write_config(0);
    begin();
    storm(seconds * 1000u);
    calm();
    end();
    printf("  so far: %lu connections, %lu lines, %lu MB sent, %lu MB read, %lu files damaged, stopped %lu times, %lu lies\n", tally_connections, tally_lines, tally_bytes >> 20, tally_reads >> 20, tally_files, tally_stops, UL(lies->told));
  }
  puts("good");
  return 0;
}
