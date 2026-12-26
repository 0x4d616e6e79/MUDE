/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Starts a server, plays on it as many people would, and measures how long a
 * line takes to be answered. Fails when the server stops, forgets somebody,
 * answers too late or leaves a damaged database behind.
 *
 *   soak [--server path] [--players n] [--idle n] [--minutes n] [--pause ms] [--ramp ms] [--seed n]
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "buffer.h"
#include "platform_file.h"
#include "platform_net.h"
#include "platform_time.h"

#define PLAYERS_MAX 2000
#define PASSWORD "seven green teapots sing"
#define LOST_MS 15000u                 /* no answer for so long is a failure */
#define SIGN_IN_MS 180000u             /* the same for a password, when everybody comes at once */
#define GOAL_MS 50.0
#define ANSWER "Unknown command."
#define BINS 100000u                   /* of 0.1 ms */

typedef struct step { const char *seen, *typed; } step;

/* NULL ends: in the world. "" is the name. */
static const step first_time[] = {
  { "or new: ", "new" }, { "your account", "" }, { "New password: ", PASSWORD }, { "again: ", PASSWORD }, { "Choose 1-4: ", "1" },
  { "Choose 1-3: ", "2" }, { "your name? ", "" }, { "> ", NULL }
};
static const step again[] = { { "or new: ", "" }, { "Password: ", PASSWORD }, { "Choose 1-5: ", "1" }, { "> ", NULL } };
static const step from_menu[] = { { "Choose 1-5: ", "1" }, { "> ", NULL } };

typedef struct person {
  int fd, known, idle, in_code;
  const step *step;                    /* NULL while playing */
  buffer in;
  size_t typed;                        /* which of the lines */
  uint64_t next_ms, sent_us;           /* sent_us is 0 when nothing is awaited */
  char name[20];
} person;

static person who[PLAYERS_MAX];
static net_poll_item items[PLAYERS_MAX];
typedef struct tally { unsigned long bins[BINS + 1], answers; double slowest; } tally;

static tally all, part;                /* since the start, and since the last report */
static unsigned long dropped, late, signed_in, hung_up, refused;
static unsigned port;
static uint64_t dice;

static void count(tally *y, double ms)
{
  size_t bin = (size_t)(ms * 10.0);
  y->bins[bin < BINS ? bin : BINS]++;
  y->answers++;
  if (ms > y->slowest) y->slowest = ms;
}

static uint64_t below(uint64_t n)
{
  dice ^= dice << 13;
  dice ^= dice >> 7;
  dice ^= dice << 17;
  return dice % n;
}

/* What people type; the first ones most of the time. */
static const char *const lines[] = {
  "look", "n", "s", "e", "w", "north", "south", "east", "west", "map", "search", "inventory",
  "get all", "drop sword", "get sword", "wield sword", "say Has anybody seen my hat?", "say {red}No.{/}", "attack rat", "attack goblin", "kill man",
  "open door", "close door", "open north", "look sword", "who", "score", "help", "help look", "search north", "drop all", "get 2 coins", "eat bread", "say Where is the goblin?", "emote waves.", "open chest", "put 2 coins in bag", "get all from chest", "sell dagger", "down", "up", "drink potion", "dance", "get", "look at the \"old man\""
};
#define OFTEN 12u

static struct { unsigned long times; double ms, most; } cost[ARRAY_LEN(lines)];

static size_t something(void) { return below(100) < 70 ? below(OFTEN) : OFTEN + below(ARRAY_LEN(lines) - OFTEN); }

static void report_lines(void)
{
  size_t i, k, best = 0;
  puts("The lines that take longest, on average and at most:");
  for (k = 0; k < 6; k++) {
    double most = 0;
    for (i = 0; i < ARRAY_LEN(lines); i++) if (cost[i].times && cost[i].ms / (double)cost[i].times > most) { best = i; most = cost[i].ms / (double)cost[i].times; }
    if (most <= 0) break;
    printf("  %-30s %6lu times, %5.1f ms, %5.1f ms\n", lines[best], cost[best].times, most, cost[best].most);
    cost[best].times = 0;
  }
}

static void type(person *p, const char *z)
{
  char line[200];
  int n = snprintf(line, sizeof line, "%s\r\n", z);
  buf_clear(&p->in);
  if (net_write(p->fd, line, (size_t)n) != n) return;     /* a closed connection is noticed when reading */
  p->sent_us = time_mono_us();
}

static void hang_up(person *p, uint64_t wait_ms)
{
  net_close(p->fd);
  p->fd = -1;
  p->sent_us = 0;
  p->next_ms = time_mono_ms() + wait_ms;
}

static void arrive(person *p)
{
  if (net_connect_loopback(port, &p->fd) != ERR_OK) { p->fd = -1; p->next_ms = time_mono_ms() + 1000; dropped++; return; }
  (void)net_write(p->fd, "\377\374\037\377\374\030", 6);  /* no window size, no terminal type */
  buf_clear(&p->in);
  p->step = p->known ? again : first_time;
  p->sent_us = time_mono_us();
}

static int has(const buffer *b, const char *z)
{
  size_t n = strlen(z), i;
  for (i = 0; i + n <= b->len; i++) if (memcmp(b->data + i, z, n) == 0) return 1;
  return 0;
}

static int ends_with(const buffer *b, const char *z)
{
  size_t n = strlen(z);
  /* The question about a new account's name goes on after what is looked for. */
  if (strcmp(z, "your account") == 0) return has(b, z);
  return b->len >= n && memcmp(b->data + b->len - n, z, n) == 0;
}

static void go_on(person *p) { const step *t = p->step++; type(p, t->typed[0] ? t->typed : p->name); }

static uint64_t pause_of(const person *p, uint64_t usual) { uint64_t ms = p->idle ? 300000 : usual; return ms / 2 + below(ms); }

static void on_text(person *p, uint64_t usual)
{
  if (p->step) {
    const step *t = p->step;
    /* Too many passwords at once: a person waits a little and begins again where the server does. */
    if (p->sent_us && has(&p->in, "server is busy") && ends_with(&p->in, ": ") && !ends_with(&p->in, t->seen)) {
      do p->step--; while (!ends_with(&p->in, p->step->seen));
      p->sent_us = 0;
      p->next_ms = time_mono_ms() + 1000 + below(4000);
      refused++;
      return;
    }
    /* The character still stands in the world, so there is no menu. After "quit" a
     * prompt means only that something else was seen before the menu came. */
    if (p->known && t != from_menu && ends_with(&p->in, "> ")) while (t->typed) t++;
    if (!ends_with(&p->in, t->seen)) return;
    if (t->typed) { go_on(p); return; }
    p->step = NULL;
    p->known = 1;
    p->sent_us = 0;
    signed_in++;
    p->next_ms = time_mono_ms() + pause_of(p, usual);
    return;
  }
  if (!p->sent_us || !has(&p->in, ANSWER) || !ends_with(&p->in, "> ")) return;
  { double ms = (double)time_since(time_mono_us(), p->sent_us) / 1000.0;
    count(&all, ms);
    count(&part, ms);
    cost[p->typed].times++;
    cost[p->typed].ms += ms;
    if (ms > cost[p->typed].most) cost[p->typed].most = ms; }
  p->sent_us = 0;
  p->next_ms = time_mono_ms() + pause_of(p, usual);
}

static void read_from(person *p, uint64_t usual)
{
  char b[8192];
  long n, i;
  while ((n = net_read(p->fd, b, sizeof b)) > 0) {
    for (i = 0; i < n; i++) {
      if (p->in_code) p->in_code = !((b[i] >= 'a' && b[i] <= 'z') || (b[i] >= 'A' && b[i] <= 'Z'));
      else if (b[i] == 27) p->in_code = 1;
      else buf_add_c(&p->in, b[i]);
    }
    if (p->in.len > 200000) buf_clear(&p->in);
  }
  if (n == NET_EOF || n == NET_ERROR) {
    fprintf(stderr, "%s was disconnected: %.*s\n", p->name, (int)(p->in.len > 300 ? 300 : p->in.len), p->in.data ? p->in.data + (p->in.len > 300 ? p->in.len - 300 : 0) : "");
    dropped++;
    hang_up(p, 2000);
    return;
  }
  on_text(p, usual);
}

static void act(person *p)
{
  char line[100];
  uint64_t d = below(1000);
  if (p->fd < 0) { arrive(p); return; }
  if (p->step) { go_on(p); return; }
  if (d < 3) { hung_up++; hang_up(p, below(90000)); return; }   /* the line breaks; some come back while the character still stands there */
  if (d < 8) { p->step = from_menu; type(p, "quit"); return; }
  /* Prompts follow what others do as well, but only the typist sees this answer. */
  (void)snprintf(line, sizeof line, "%s\r\nqqq", lines[p->typed = something()]);
  type(p, line);
}

static double quantile(const tally *y, double q)
{
  unsigned long want = (unsigned long)((double)y->answers * q), sum = 0;
  size_t i;
  for (i = 0; i <= BINS; i++) { sum += y->bins[i]; if (sum > want) break; }
  return (double)i / 10.0;
}

static long memory_of(pid_t pid)
{
  char line[64];
  long kb = 0;
  FILE *f;
  (void)snprintf(line, sizeof line, "ps -o rss= -p %ld", (long)pid);
  f = popen(line, "r");
  if (!f) return 0;
  if (fgets(line, sizeof line, f)) kb = strtol(line, NULL, 10);
  (void)pclose(f);
  return kb;
}

static void report(const tally *y, uint64_t from_ms, pid_t pid)
{
  printf("%s%6lu s: %lu answers, half within %.1f ms, 99%% %.1f, 99.9%% %.1f, slowest %.1f; %lu signed in, %lu hung up, %lu dropped, %lu late, %lu asked to wait; server %ld MB\n",
         y == &all ? "In all, " : "", UL(time_since(time_mono_ms(), from_ms) / 1000u), y->answers, quantile(y, 0.5), quantile(y, 0.99), quantile(y, 0.999), y->slowest, signed_in, hung_up, dropped, late, refused, memory_of(pid) / 1024);
  fflush(stdout);
}

static pid_t start(const char *path, const char *config, const char *option)
{
  pid_t pid = fork();
  if (pid == 0) {
    if (!freopen(option ? "build/soak/check.txt" : "build/soak/server.txt", "w", stderr) || dup2(fileno(stderr), 1) < 0) _exit(126);
    if (option) (void)execl(path, path, "--config", config, option, (char *)NULL); else (void)execl(path, path, "--config", config, (char *)NULL);
    _exit(127);
  }
  return pid;
}

static int ended(pid_t pid, const char *what)
{
  int status;
  if (waitpid(pid, &status, 0) != pid) return 0;
  if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 1;
  fprintf(stderr, "%s ended with %s %d; see build/soak\n", what, WIFEXITED(status) ? "code" : "signal", WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
  return 0;
}

int main(int argc, char **argv)
{
  static const char config[] = "build/soak/soak.conf.lua";
  const char *path = "build/release/mud";
  unsigned long players = 100, idle = 0, minutes = 1, usual = 2000, i;
  unsigned long ramp = 150;             /* ms between two who arrive; hashing a password takes about that long */
  uint64_t from, now, until, told;
  int spare, status, good;
  char text[600], cwd[400];
  pid_t pid;
  dice = 88172645463325252ul;
  for (i = 1; i + 1 < (unsigned long)argc; i += 2) {
    unsigned long v = strtoul(argv[i + 1], NULL, 10);
    if (strcmp(argv[i], "--server") == 0) path = argv[i + 1];
    else if (strcmp(argv[i], "--players") == 0) players = v;
    else if (strcmp(argv[i], "--idle") == 0) idle = v;
    else if (strcmp(argv[i], "--minutes") == 0) minutes = v;
    else if (strcmp(argv[i], "--pause") == 0) usual = v;
    else if (strcmp(argv[i], "--ramp") == 0) ramp = v;
    else if (strcmp(argv[i], "--seed") == 0) dice ^= v * 0x9e3779b97f4a7c15ul;
    else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
  }
  if (players + idle > PLAYERS_MAX || usual == 0) { fprintf(stderr, "at most %d players, and a pause\n", PLAYERS_MAX); return 2; }
  (void)net_raise_fd_limit(PLAYERS_MAX + 64);
  (void)process_init();
  /* A free port, a new directory, and limits that let everybody in from one address. */
  if (net_listen(&port, 1, &spare) != ERR_OK || !getcwd(cwd, sizeof cwd)) return 2;
  net_close(spare);
  (void)snprintf(text, sizeof text,
                 "return { ['dir.content'] = '%s/content', ['dir.var'] = 'var-%lu', ['net.port'] = %u, ['net.proxy_port'] = 0, ['net.max_sessions'] = %u,\n"
                 "  ['rate.conn_per_ip_min'] = 100000, ['rate.sessions_per_ip'] = 4000, ['rate.signups_per_ip_hour'] = 100000 }\n", cwd, UL(time_wall_sec()), port, PLAYERS_MAX);
  if (dir_make("build/soak") != ERR_OK || file_write_all(config, text, strlen(text)) != ERR_OK) { fprintf(stderr, "cannot write build/soak\n"); return 2; }
  pid = start(path, config, NULL);
  time_sleep_ms(1500);
  from = told = time_mono_ms();
  until = from + (players + idle) * ramp + minutes * 60000u;
  for (i = 0; i < players + idle; i++) {
    person *p = &who[i];
    (void)snprintf(p->name, sizeof p->name, "Soak%c%c%c", (char)('a' + i / 676 % 26), (char)('a' + i / 26 % 26), (char)('a' + i % 26));
    buf_init(&p->in, MEM_GENERAL, 0);
    p->fd = -1;
    p->idle = i >= players;
    p->next_ms = from + i * ramp;
  }
  while ((now = time_mono_ms()) < until) {
    if (waitpid(pid, &status, WNOHANG) == pid) { fprintf(stderr, "the server is gone; see build/soak/server.txt\n"); return 1; }
    for (i = 0; i < players + idle; i++) {
      person *p = &who[i];
      if (p->sent_us && time_since(time_mono_us(), p->sent_us) > (p->step ? SIGN_IN_MS : LOST_MS) * 1000u) {
        fprintf(stderr, "%s got no answer: %.*s\n", p->name, (int)(p->in.len > 300 ? 300 : p->in.len), p->in.data ? p->in.data : "");
        late++;
        hang_up(p, 2000);
      } else if (!p->sent_us && now >= p->next_ms) act(p);
      items[i].fd = p->fd;
      items[i].want = NET_IN;
      items[i].got = 0;
    }
    if (net_poll(items, players + idle, 5) > 0) for (i = 0; i < players + idle; i++) if (who[i].fd >= 0 && items[i].got) read_from(&who[i], usual);
    if (now - told >= 30000) { report(&part, from, pid); memset(&part, 0, sizeof part); told = now; }
  }
  report(&all, from, pid);
  report_lines();
  (void)kill(pid, SIGTERM);
  good = ended(pid, "the server");
  good &= ended(start(path, config, "--check-db"), "the check of the database");
  good &= dropped == 0 && late == 0 && all.answers > 0 && quantile(&all, 0.99) <= GOAL_MS;
  puts(good ? "good" : "NOT GOOD");
  return good ? 0 : 1;
}
