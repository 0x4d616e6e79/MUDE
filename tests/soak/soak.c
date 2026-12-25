/*
 * Starts a server, plays on it as many people would, and measures how long a
 * line takes to be answered. Fails when the server stops, forgets somebody,
 * answers too late or leaves a damaged database behind.
 *
 *   soak [--server path] [--players n] [--idle n] [--minutes n] [--pause ms] [--seed n]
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
#define RAMP_MS 150u                   /* between two who arrive; hashing a password takes about that long */
#define LOST_MS 15000u                 /* no answer for so long is a failure */
#define GOAL_MS 50.0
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
  uint64_t next_ms, sent_us;           /* sent_us is 0 when nothing is awaited */
  char name[20];
} person;

static person who[PLAYERS_MAX];
static net_poll_item items[PLAYERS_MAX];
static unsigned long bins[BINS + 1], answers, dropped, late, signed_in, hung_up;
static double slowest;
static unsigned port;
static uint64_t dice;

static uint64_t below(uint64_t n)
{
  dice ^= dice << 13;
  dice ^= dice >> 7;
  dice ^= dice << 17;
  return dice % n;
}

static const char *something(void)
{
  static const char *const often[] = { "look", "n", "s", "e", "w", "north", "south", "east", "west", "map", "search", "inventory" };
  static const char *const things[] = {
    "get all", "drop sword", "get sword", "wield sword", "say Has anybody seen my hat?", "say {red}No.{/}", "attack rat", "attack goblin", "kill man",
    "open door", "close door", "open north", "look sword", "who", "score", "help", "help look", "search north", "drop all", "get 2 coins", "dance", "get", "look at the \"old man\""
  };
  return below(100) < 70 ? often[below(ARRAY_LEN(often))] : things[below(ARRAY_LEN(things))];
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

static int ends_with(const buffer *b, const char *z)
{
  size_t n = strlen(z), i;
  if (b->len < n) return 0;
  /* The question about a new account's name goes on after what is looked for. */
  if (strcmp(z, "your account") == 0) { for (i = 0; i + n <= b->len; i++) if (memcmp(b->data + i, z, n) == 0) return 1; return 0; }
  return memcmp(b->data + b->len - n, z, n) == 0;
}

static uint64_t pause_of(const person *p, uint64_t usual) { uint64_t ms = p->idle ? 300000 : usual; return ms / 2 + below(ms); }

static void on_text(person *p, uint64_t usual)
{
  if (p->step) {
    const step *t = p->step;
    if (!ends_with(&p->in, t->seen)) return;
    if (t->typed) { p->step++; type(p, t->typed[0] ? t->typed : p->name); return; }
    p->step = NULL;
    p->known = 1;
    p->sent_us = 0;
    signed_in++;
    p->next_ms = time_mono_ms() + pause_of(p, usual);
    return;
  }
  if (!p->sent_us || !ends_with(&p->in, "> ")) return;
  { double ms = (double)time_since(time_mono_us(), p->sent_us) / 1000.0;
    size_t bin = (size_t)(ms * 10.0);
    bins[bin < BINS ? bin : BINS]++;
    answers++;
    if (ms > slowest) slowest = ms; }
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
  uint64_t d = below(1000);
  if (p->fd < 0) { arrive(p); return; }
  if (d < 3) { hung_up++; hang_up(p, below(90000)); return; }   /* the line breaks; some come back while the character still stands there */
  if (d < 8) { p->step = from_menu; type(p, "quit"); return; }
  type(p, something());
}

static double quantile(double q)
{
  unsigned long want = (unsigned long)((double)answers * q), sum = 0;
  size_t i;
  for (i = 0; i <= BINS; i++) { sum += bins[i]; if (sum > want) break; }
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

static void report(uint64_t from_ms, pid_t pid)
{
  printf("%6lu s: %lu answers, half within %.1f ms, 99%% %.1f, 99.9%% %.1f, slowest %.1f; %lu signed in, %lu hung up, %lu dropped, %lu late; server %ld MB\n",
         UL(time_since(time_mono_ms(), from_ms) / 1000u), answers, quantile(0.5), quantile(0.99), quantile(0.999), slowest, signed_in, hung_up, dropped, late, memory_of(pid) / 1024);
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
    else if (strcmp(argv[i], "--seed") == 0) dice ^= v * 0x9e3779b97f4a7c15ul;
    else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
  }
  if (players + idle > PLAYERS_MAX || usual == 0) { fprintf(stderr, "at most %d players, and a pause\n", PLAYERS_MAX); return 2; }
  (void)net_raise_fd_limit(PLAYERS_MAX + 64);
  (void)signals_install(NULL);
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
  until = from + (players + idle) * RAMP_MS + minutes * 60000u;
  for (i = 0; i < players + idle; i++) {
    person *p = &who[i];
    (void)snprintf(p->name, sizeof p->name, "Soak%c%c%c", (char)('a' + i / 676 % 26), (char)('a' + i / 26 % 26), (char)('a' + i % 26));
    buf_init(&p->in, MEM_GENERAL, 0);
    p->fd = -1;
    p->idle = i >= players;
    p->next_ms = from + i * RAMP_MS;
  }
  while ((now = time_mono_ms()) < until) {
    if (waitpid(pid, &status, WNOHANG) == pid) { fprintf(stderr, "the server is gone; see build/soak/server.txt\n"); return 1; }
    for (i = 0; i < players + idle; i++) {
      person *p = &who[i];
      if (p->sent_us && time_since(time_mono_us(), p->sent_us) > LOST_MS * (p->step ? 4000u : 1000u)) {
        fprintf(stderr, "%s got no answer: %.*s\n", p->name, (int)(p->in.len > 300 ? 300 : p->in.len), p->in.data ? p->in.data : "");
        late++;
        hang_up(p, 2000);
      } else if (!p->sent_us && now >= p->next_ms) act(p);
      items[i].fd = p->fd;
      items[i].want = NET_IN;
      items[i].got = 0;
    }
    if (net_poll(items, players + idle, 5) > 0) for (i = 0; i < players + idle; i++) if (who[i].fd >= 0 && items[i].got) read_from(&who[i], usual);
    if (now - told >= 30000) { report(from, pid); told = now; }
  }
  report(from, pid);
  (void)kill(pid, SIGTERM);
  good = ended(pid, "the server");
  good &= ended(start(path, config, "--check-db"), "the check of the database");
  good &= dropped == 0 && late == 0 && answers > 0 && quantile(0.99) <= GOAL_MS;
  puts(good ? "good" : "NOT GOOD");
  return good ? 0 : 1;
}
