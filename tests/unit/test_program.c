/* SPDX-License-Identifier: GPL-2.0-only */
/* The program itself: its command line, what it says and with which code it
 * ends, signals, and a second one that wants the same files. */
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#define link link_in_unistd                    /* the world has a link of its own */
#include <unistd.h>
#undef link

#include "game.h"

#include "platform_file.h"
#include "platform_time.h"

typedef struct run { pid_t pid; int from; char out[600]; buffer said; int ended, code; } run;

/* PIPED: no limit for files applies to what it says. LOST_STDOUT: whoever read
 * stdout has gone, as with "| head -0". */
enum { CLOSED_FDS = 1, NO_HANGUP = 2, PIPED = 4, LOST_STDOUT = 8 };
static int stderr_as = -1;                     /* this descriptor in the place of stderr */
static unsigned long most_files, most_bytes;           /* for the next one, 0 for no limit */

/* Words are separated by spaces. The process starts in the test's directory. */
static void launch(run *r, const char *words, int how)
{
  static int serial;
  char *argv[20], copy[8000];
  int n = 1;
  memset(r, 0, sizeof *r);
  buf_init(&r->said, MEM_GENERAL, 0);
  (void)snprintf(r->out, sizeof r->out, "%s%d", test_path("said"), ++serial);
  CHECK(strlen(words) < sizeof copy);
  strcpy(copy, words);
  argv[0] = (char *)(size_t)test_program();
  for (argv[n] = strtok(copy, " "); argv[n]; argv[n] = strtok(NULL, " ")) { n++; CHECK(n < 20); }
  (void)fflush(stderr);
  if (how & PIPED) {
    int p[2];
    CHECK(pipe(p) == 0 && fcntl(p[0], F_SETFL, O_NONBLOCK) == 0);
    r->from = p[0];
    stderr_as = p[1];
  }
  r->pid = fork();
  CHECK(r->pid >= 0);
  if (r->pid == 0) {
    struct rlimit l;
    int fd = open(r->out, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0 || chdir(test_path(".")) != 0) _exit(120);
    if (how & CLOSED_FDS) { (void)close(0); (void)close(1); (void)close(2); }
    else { (void)dup2(fd, 1); (void)dup2(stderr_as >= 0 ? stderr_as : fd, 2); }
    if (how & LOST_STDOUT) {
      int p[2];
      if (pipe(p) != 0 || dup2(p[1], 1) != 1) _exit(120);
    }
    for (fd = 3; fd < 1024; fd++) (void)close(fd);         /* those of the tests that run beside this one, too */
    if (most_files) { l.rlim_cur = l.rlim_max = most_files; (void)setrlimit(RLIMIT_NOFILE, &l); }
    if (most_bytes) { l.rlim_cur = l.rlim_max = most_bytes; (void)setrlimit(RLIMIT_FSIZE, &l); }
    (void)signal(SIGHUP, how & NO_HANGUP ? SIG_IGN : SIG_DFL);      /* the tests may run under nohup themselves */
    (void)execv(argv[0], argv);
    _exit(121);
  }
  if (how & PIPED) { (void)close(stderr_as); stderr_as = -1; }
}

static int says(run *r, const char *z)
{
  char *text;
  size_t n;
  if (r->from) {
    char some[4096];
    ssize_t got;
    if (r->said.len) r->said.len--;                        /* the zero */
    while ((got = read(r->from, some, sizeof some)) > 0) buf_add(&r->said, some, (size_t)got);
    buf_add_c(&r->said, 0);
    CHECK_OK(buf_err(&r->said));
    return strstr(r->said.data, z) != NULL;
  }
  if (file_read_all(r->out, 10000000, &text, &n) != ERR_OK) return 0;
  buf_clear(&r->said);
  buf_add(&r->said, text, n);
  buf_add_c(&r->said, 0);
  free(text);
  CHECK_OK(buf_err(&r->said));
  return strstr(r->said.data, z) != NULL;
}

/* What was read before the end may lack the last words, so it is read again. */
static int has_ended(run *r)
{
  int status = 0;
  if (r->ended) return 1;
  if (waitpid(r->pid, &status, WNOHANG) != r->pid) return 0;
  r->ended = 1;
  r->code = WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + WTERMSIG(status);
  (void)says(r, "");
  return 1;
}

static void wrong(run *r, const char *what, const char *want)
{
  (void)says(r, "");
  fprintf(stderr, "  %s: %s\n  code %d, it said: %s\n", what, want, r->ended ? r->code : -1, r->said.data ? r->said.data : "");
  CHECK(0);
}

static void ends(run *r, int code)
{
  uint64_t start = time_mono_ms();
  char want[20];
  while (!has_ended(r)) { if (time_since(time_mono_ms(), start) > 40000) wrong(r, "it does not end", ""); time_sleep_ms(2); }
  (void)sprintf(want, "%d", code);
  if (r->code != code) wrong(r, "it should end with code", want);
}

static void told(run *r, const char *z)
{
  uint64_t start = time_mono_ms();
  while (!says(r, z)) {
    if (has_ended(r) && !says(r, z)) wrong(r, "it ended without saying", z);
    if (time_since(time_mono_ms(), start) > 40000) wrong(r, "it never says", z);
    time_sleep_ms(2);
  }
}

static uint16_t listens(run *r)
{
  static const char line[] = "listening on port ";
  told(r, line);
  told(r, "\n");
  return (uint16_t)atoi(strstr(r->said.data, line) + sizeof line - 1);
}

/* The program is another process, so its clock is the real one. */
static int either(client *c, const char *line, const char *z, const char *other)
{
  uint64_t start = time_mono_ms();
  if (line) { buf_clear(&c->in); client_send(c, line, strlen(line)); SEND(c, "\r\n"); }
  for (;;) {
    client_read(c);
    if (other && client_saw(c, other)) return 1;
    if (client_saw(c, z)) return 0;
    if (c->eof || time_since(time_mono_ms(), start) > 40000) break;
    time_sleep_ms(1);
  }
  fprintf(stderr, "  typed: %s\n  seen: %.*s\n  not seen: %s\n", line ? line : "", (int)c->in.len, c->in.data ? c->in.data : "", z);
  CHECK(0);
  return 0;
}

static void answer(client *c, const char *line, const char *z) { (void)either(c, line, z, NULL); }

static void visit(client *c, uint16_t port, const char *who, int first)
{
  int i, k;
  /* A server out of files loses the connections that wait on macOS, and keeps them on Linux. */
  for (i = 0; ; i++) {
    CHECK_OK(client_open(c, port));
    c->plain = 1;
    SETTLE(c);
    for (k = 0; k < 4000 && !c->eof && !client_saw(c, "or new: "); k++) { time_sleep_ms(1); client_read(c); }
    if (!c->eof || i == 10) break;
    client_close(c);
    time_sleep_ms(500);
  }
  answer(c, NULL, "or new: ");
  if (first) {
    answer(c, "new", "Name for your account");
    answer(c, who, "New password: ");
    answer(c, PASS, "again: ");
    answer(c, PASS, "Choose 1-");
    answer(c, "1", "Your name? ");
    answer(c, who, "Here you are.");
  } else {
    answer(c, who, "Password: ");
    answer(c, PASS, "Choose 1-");
    answer(c, "1", "Here you are.");
  }
}

static void content(void)
{
  static const char conf[] = "return { net = { port = 0, proxy_port = 0 }, auth = { memory_kb = 64, passes = 1 }, dir = { var = 'var' }, rate = { signups_per_ip_hour = 1000, conn_per_ip_min = 1000, sessions_per_ip = 1000 } }";
  game g;
  bag_content(&g);
  CHECK_OK(file_write_all(test_path("mud.conf.lua"), conf, sizeof conf - 1));
}

static void put(const char *name, const char *text) { CHECK_OK(file_write_all(test_path(name), text, strlen(text))); }

/* The command line ---------------------------------------------------------- */

enum { NOTHING, NO_CONTENT, NO_CONFIG, BAD_SCRIPT, VAR_IS_FILE, LOG_IS_FILE, DB_IS_DIR, DB_IS_JUNK, DB_IS_EMPTY, LOCK_IS_DIR, MAPS_IS_FILE, CONTENT_IS_FILE, USED_BEFORE, BIG_CONFIG, BAD_MAP, TWO_MAPS, LARGE_MAP, GOOD_FOLDERS, CONFIG_IS_PIPE, SCRIPT_IS_PIPE, LOG_IS_PIPE, DB_IS_PIPE };

/* CONF stands for a file with this text. */
typedef struct line { const char *words, *conf; int setup, code; const char *says; } line;

#define CONF "--config other.lua --check-config"
static const line lines[] = {
  { "--version", NULL, NOTHING, 0, "mud " }, { "--version", NULL, NOTHING, 0, "GNU General Public License, version 2" }, { "--version", NULL, NOTHING, 0, "Lua 5.4" }, { "--version --nonsense", NULL, NOTHING, 0, "mud " },
  { "--nonsense", NULL, NOTHING, 2, "--check-config" }, { "nonsense", NULL, NOTHING, 2, "--make-admin <name>" }, { "--config", NULL, NOTHING, 2, "--config file" }, { "--make-admin", NULL, NOTHING, 2, "--make-admin" },
  { "-h", NULL, NOTHING, 2, "--version" }, { "--help", NULL, NOTHING, 2, "--version" }, { "--check-config --config", NULL, NOTHING, 2, "--config file" }, { "--Version", NULL, NOTHING, 2, "--version" }, { "--version=1", NULL, NOTHING, 2, "--version" },
  { "--check-config", NULL, NOTHING, 0, "the configuration is good" }, { "--check-config", NULL, NO_CONFIG, 0, "the configuration is good" },
  { "--config mud.conf.lua --check-config", NULL, NOTHING, 0, "good" }, { "--config ./mud.conf.lua --check-config", NULL, NOTHING, 0, "good" }, { "--check-config --config nowhere.lua", NULL, NOTHING, 1, "cannot read nowhere.lua" },
  { "--config . --check-config", NULL, NOTHING, 1, "cannot read" }, { "--config /dev/null --check-config", NULL, NOTHING, 1, "the configuration has problems" }, { "--config content --check-config", NULL, NOTHING, 1, "cannot read" },
  { "--config /dev/zero --check-config", NULL, NOTHING, 1, "the configuration has problems" }, { "--config nowhere/mud.conf.lua", NULL, NOTHING, 1, "cannot read" }, { CONF, NULL, BIG_CONFIG, 1, "cannot read" }, { CONF, NULL, CONFIG_IS_PIPE, 1, "cannot read" }, { "--config other.lua", NULL, CONFIG_IS_PIPE, 1, "cannot read" },
  { CONF, "return {}", NOTHING, 0, "good" }, { CONF, "", NOTHING, 1, "problems" }, { CONF, "return 5", NOTHING, 1, "problems" }, { CONF, "return { net = { port = 70000 } }", NOTHING, 1, "net.port" }, { CONF, "return { net = { port = -1 } }", NOTHING, 1, "net.port" },
  { CONF, "return { nonsense = 1 }", NOTHING, 1, "nonsense" }, { CONF, "return { net = { port = 'x' }, rate = 5, nonsense = {} }", NOTHING, 1, "rate" }, { CONF, "while true do end", NOTHING, 1, "problems" }, { CONF, "return setmetatable({}, { __index = 1 })", NOTHING, 1, "problems" },
  { CONF, "local t = {} t.net = t return t", NOTHING, 1, "problems" }, { CONF, "return { net = { port = 0/0 } }", NOTHING, 1, "net.port" }, { CONF, "os.exit(0)", NOTHING, 1, "problems" }, { CONF, "return { [('x'):rep(100000)] = 1 }", NOTHING, 1, "problems" },
  { CONF, "\033Lua", NOTHING, 1, "problems" }, { CONF, "return { dir = { var = '' } }", NOTHING, 1, "dir.var" }, { CONF, "syntax error here", NOTHING, 1, "problems" }, { CONF, "return ('x'):rep(1 << 40)", NOTHING, 1, "problems" },
  { "--check-content", NULL, NOTHING, 0, "the content is good" }, { "--check-content", NULL, NO_CONTENT, 1, "the content has problems" }, { "--check-content", NULL, BAD_SCRIPT, 1, "coin.lua" }, { "--check-content", NULL, CONTENT_IS_FILE, 1, "the content has problems" },
  { "--check-content --config nowhere.lua", NULL, NOTHING, 1, "cannot read" }, { "--check-content", NULL, USED_BEFORE, 0, "good" },
  { "--check-db", NULL, NOTHING, 0, "the database is good" }, { "--check-db", NULL, USED_BEFORE, 0, "the database is good" }, { "--check-db", NULL, VAR_IS_FILE, 1, "the database cannot be opened" }, { "--check-db", NULL, DB_IS_DIR, 1, "the database cannot be opened" },
  { "--check-db", NULL, DB_IS_JUNK, 1, "the database cannot be opened" }, { "--check-db", NULL, DB_IS_EMPTY, 0, "good" }, { "--check-db", NULL, LOCK_IS_DIR, 1, "cannot lock" }, { "--check-db", NULL, NO_CONTENT, 0, "good" },
  /* Several at once: one after the other, up to the first that is not good. */
  { "--check-config --check-content", NULL, NOTHING, 0, "the content is good" }, { "--check-config --check-db", NULL, NOTHING, 0, "the database is good" }, { "--check-db --check-config", NULL, NOTHING, 0, "the configuration is good" },
  { "--check-config --check-content --check-db", NULL, BAD_SCRIPT, 1, "coin.lua" }, { "--check-content --check-db", NULL, DB_IS_JUNK, 1, "the database cannot be opened" }, { "--check-config --check-db", NULL, VAR_IS_FILE, 1, "the database cannot be opened" },
  { "--check-config --check-content --check-db --config other.lua", "return { nonsense = 1 }", NOTHING, 1, "nonsense" }, { "--check-content --make-admin Anna", NULL, BAD_SCRIPT, 1, "coin.lua" }, { "--check-db --make-admin Anna", NULL, DB_IS_JUNK, 1, "the database cannot be opened" },
  { "--check-config --check-content --check-db --make-admin Anna", NULL, NOTHING, 0, "Its password, for one use: " },
  { "--make-admin Anna", NULL, NOTHING, 0, "It is an admin account now." }, { "--make-admin Anna", NULL, NOTHING, 0, "Its password, for one use: " }, { "--make-admin anna", NULL, USED_BEFORE, 0, "It is an admin account now." },
  { "--make-admin An", NULL, NOTHING, 1, "3 to 16 letters" }, { "--make-admin Abcdefghijklmnopq", NULL, NOTHING, 1, "3 to 16 letters" }, { "--make-admin Anna1", NULL, NOTHING, 1, "3 to 16 letters" }, { "--make-admin --version", NULL, NOTHING, 1, "3 to 16 letters" },
  { "--make-admin An';--", NULL, NOTHING, 1, "3 to 16 letters" }, { "--make-admin \303\204nna", NULL, NOTHING, 1, "3 to 16 letters" }, { "--make-admin Anna", NULL, VAR_IS_FILE, 1, "the database cannot be opened" }, { "--make-admin Anna", NULL, DB_IS_JUNK, 1, "cannot be opened" },
  /* Without a word it starts, or says why not. */
  { "", NULL, NO_CONTENT, 1, "the server cannot start" }, { "", NULL, BAD_SCRIPT, 1, "coin.lua" }, { "", NULL, VAR_IS_FILE, 1, "cannot write logs" }, { "", NULL, LOG_IS_FILE, 1, "cannot write logs" }, { "", NULL, DB_IS_DIR, 1, "the server cannot start" },
  { "--check-content", NULL, BAD_MAP, 1, "maps/far/docks.lua: row 1, column 2: there is no object 'watr'" }, { "", NULL, BAD_MAP, 1, "maps/far/docks.lua: row 1, column 2: there is no object 'watr'" },
  { "--check-content", NULL, TWO_MAPS, 1, "maps/m.lua: maps/far/m.lua is called 'm' too" }, { "", NULL, TWO_MAPS, 1, "maps/m.lua: maps/far/m.lua is called 'm' too" },
  { "--check-content", NULL, LARGE_MAP, 1, "too large to import at once" }, { "", NULL, LARGE_MAP, 1, "too large to import at once" }, { "--check-content", NULL, GOOD_FOLDERS, 0, "the content is good" }, { "--check-content", NULL, MAPS_IS_FILE, 1, "the content has problems" },
  { "--check-content", NULL, SCRIPT_IS_PIPE, 0, "the content is good" }, { "", NULL, LOG_IS_PIPE, 1, "cannot write logs" }, { "", NULL, DB_IS_PIPE, 1, "the server cannot start" }, { "--check-db", NULL, DB_IS_PIPE, 1, "the database cannot be opened" },
  { "", NULL, DB_IS_JUNK, 1, "put a backup in the place of" }, { "", NULL, LOCK_IS_DIR, 1, "cannot lock" }, { "", NULL, MAPS_IS_FILE, 1, "the server cannot start" }, { "", NULL, CONTENT_IS_FILE, 1, "the server cannot start" }
};

static void prepare(int setup)
{
  if (setup == BAD_MAP || setup == TWO_MAPS || setup == LARGE_MAP || setup == GOOD_FOLDERS) CHECK_OK(dir_make(test_path("content/maps/far")));
  switch (setup) {
    case BAD_MAP: put("content/maps/far/docks.lua", "map { origin = { x = 9, y = 9 }, legend = { ['.'] = 'floor', ['~'] = 'watr' }, rows = { '.~~' } }"); break;
    case TWO_MAPS: put("content/maps/far/m.lua", "map { origin = { x = 9, y = 9 }, legend = { ['.'] = 'floor' }, rows = { '.' } }"); break;
    case LARGE_MAP: put("content/maps/far/sea.lua", "local r = ('.'):rep(900) local t = {} for i = 1, 900 do t[i] = r end map { origin = { x = 9, y = 9 }, legend = { ['.'] = 'floor' }, rows = t }"); break;
    case GOOD_FOLDERS:
      put("content/maps/far/docks.lua", "map { origin = { x = 9, y = 9 }, legend = { ['.'] = { 'floor', 'crab' } }, rows = { '...' } }");
      CHECK_OK(dir_make(test_path("content/objects/sea/shore")));
      put("content/objects/sea/shore/crab.lua", "object { id = 'crab' }");
      break;
    case NO_CONTENT: CHECK(rename(test_path("content"), test_path("elsewhere")) == 0); break;
    case CONTENT_IS_FILE: CHECK(rename(test_path("content"), test_path("elsewhere")) == 0); put("content", "x"); break;
    case NO_CONFIG: CHECK_OK(file_remove(test_path("mud.conf.lua"))); break;
    case BAD_SCRIPT: put("content/objects/coin.lua", "object { id = 'coin' } this is not Lua"); break;
    case MAPS_IS_FILE: CHECK(rename(test_path("content/maps"), test_path("elsewhere")) == 0); put("content/maps", "x"); break;
    case VAR_IS_FILE: put("var", "x"); break;
    case LOG_IS_FILE: CHECK_OK(dir_make(test_path("var"))); put("var/log", "x"); break;
    case DB_IS_DIR: CHECK_OK(dir_make(test_path("var/mud.db"))); break;
    case DB_IS_JUNK: CHECK_OK(dir_make(test_path("var"))); put("var/mud.db", "This is not a database, although it has the name of one, and more than a hundred bytes of text, which is what a header needs."); break;
    case CONFIG_IS_PIPE: CHECK(mkfifo(test_path("other.lua"), 0600) == 0); break;
    case SCRIPT_IS_PIPE: CHECK(mkfifo(test_path("content/objects/pipe.lua"), 0600) == 0); break;
    case LOG_IS_PIPE: CHECK_OK(dir_make(test_path("var/log"))); CHECK(mkfifo(test_path("var/log/server.log"), 0600) == 0); break;
    case DB_IS_PIPE: CHECK_OK(dir_make(test_path("var"))); CHECK(mkfifo(test_path("var/mud.db"), 0600) == 0); break;
    case DB_IS_EMPTY: CHECK_OK(dir_make(test_path("var"))); put("var/mud.db", ""); break;
    case LOCK_IS_DIR: CHECK_OK(dir_make(test_path("var/mud.db.lock"))); break;
    case BIG_CONFIG: {
      buffer b;
      buf_init(&b, MEM_GENERAL, 0);
      buf_add_z(&b, "return {}");
      buf_add_repeat(&b, ' ', 3000000);
      CHECK_OK(buf_err(&b));
      CHECK_OK(file_write_all(test_path("other.lua"), b.data, b.len));
      buf_free(&b);
      break;
    }
    case USED_BEFORE: {
      run r;
      client c;
      launch(&r, "", 0);
      visit(&c, listens(&r), "Anna", 1);
      client_close(&c);
      CHECK(kill(r.pid, SIGTERM) == 0);
      ends(&r, 0);
      buf_free(&r.said);
      break;
    }
    default: break;
  }
}

static void t_lines(void)
{
  const line *l = &lines[test_row()];
  run r;
  content();
  if (l->conf) put("other.lua", l->conf);
  prepare(l->setup);
  launch(&r, l->words, 0);
  ends(&r, l->code);
  if (!says(&r, l->says)) wrong(&r, "it should say", l->says);
  if (l->code == 0 && strstr(r.said.data, "problem")) wrong(&r, "it should not say", "problem");
  if (r.said.len > 20000) wrong(&r, "it says", "too much");
  /* Whoever looks at a file leaves it as it was. */
  if (l->setup == DB_IS_JUNK) {
    char *text;
    size_t n;
    CHECK_OK(file_read_all(test_path("var/mud.db"), 1000, &text, &n));
    CHECK(n > 100 && memcmp(text, "This is not a database", 22) == 0);
    free(text);
  }
  buf_free(&r.said);
}

/* Who asks and cannot be answered is not told that all is well. The password of
 * a new admin, which nobody else knows, takes the other way out. */
static void t_lost_answer(void)
{
  static const char *const words[] = { "--version", "--check-config", "--check-content", "--check-db", "--make-admin anna", "--make-admin Bert" };
  const size_t row = test_row();
  run r;
  client c;
  char password[100];
  const char *p;
  content();
  prepare(USED_BEFORE);
  launch(&r, words[row], LOST_STDOUT);
  ends(&r, 1);
  if (!says(&r, "the answer cannot be written to the standard output")) wrong(&r, "it should say", "that nobody heard it");
  CHECK((strstr(r.said.data, "for one use") != NULL) == (row == 5));
  if (row == 5) {
    p = strstr(r.said.data, "for one use: ") + 13;
    CHECK(strcspn(p, "\n") < sizeof password);
    memcpy(password, p, strcspn(p, "\n"));
    password[strcspn(p, "\n")] = 0;
    buf_free(&r.said);
    launch(&r, "", 0);
    CHECK_OK(client_open(&c, listens(&r)));
    c.plain = 1;
    answer(&c, NULL, "or new: ");
    answer(&c, "Bert", "Password: ");
    answer(&c, password, "New password: ");
    client_close(&c);
    CHECK(kill(r.pid, SIGTERM) == 0);
    ends(&r, 0);
  }
  buf_free(&r.said);
}

/* Signals ------------------------------------------------------------------- */

/* What a player had is there after any end, and the next start needs no help. */
static void t_ends(void)
{
  static const int how[][2] = { { SIGTERM, 0 }, { SIGINT, 0 }, { SIGHUP, 0 }, { SIGKILL, 1000 + SIGKILL }, { SIGTERM, 0 }, { SIGINT, 0 }, { SIGHUP, 0 } };
  const int *h = how[test_row()];
  run r;
  client a, b;
  uint16_t port;
  content();
  launch(&r, "", 0);
  port = listens(&r);
  visit(&a, port, "Anna", 1);
  answer(&a, "more", "Now 2");
  answer(&a, "count", "coins 8 purse 2 bag 7.");
  CHECK_OK(client_open(&b, port));                         /* somebody who is not signed in */
  b.plain = 1;
  answer(&b, NULL, "or new: ");
  if (h[0] == SIGKILL) time_sleep_ms(1500);                /* longer than it may keep a change to itself */
  CHECK(kill(r.pid, h[0]) == 0);
  if (test_row() >= 4) { int i; for (i = 0; i < 30; i++) { (void)kill(r.pid, i % 3 == 0 ? SIGTERM : i % 3 == 1 ? SIGINT : SIGHUP); time_sleep_ms(1 + (unsigned)test_below(5)); } }
  ends(&r, h[1]);
  if (h[1] == 0 && !says(&r, "stopping")) wrong(&r, "it should say", "stopping");
  for (;;) { client_read(&a); if (a.eof) break; time_sleep_ms(1); }
  client_close(&a);
  client_close(&b);
  buf_free(&r.said);
  launch(&r, "--check-db", 0);
  ends(&r, 0);
  buf_free(&r.said);
  launch(&r, "", 0);
  visit(&a, listens(&r), "Anna", 0);
  answer(&a, "count", "coins 8 purse 2 bag 7.");
  client_close(&a);
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
}

static void t_nohup(void)
{
  run r;
  client a;
  content();
  launch(&r, "", NO_HANGUP);
  visit(&a, listens(&r), "Anna", 1);
  CHECK(kill(r.pid, SIGHUP) == 0);
  time_sleep_ms(300);
  answer(&a, "count", "coins 3 purse 1 bag 7.");
  client_close(&a);
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
}

/* While the server runs, something else takes the place of a log. It goes on
 * without that file, and with a new one as soon as there can be one. */
static void t_no_log(void)
{
  static const char *const places[] = { "var/log/server.log", "var/log/server.log.1", "var/log/script.log" };
  static const char conf[] = "return { net = { port = 0, proxy_port = 0 }, auth = { memory_kb = 64, passes = 1 }, dir = { var = 'var' }, log = { bytes_max = 4096, keep = 2 },"
                             " rate = { signups_per_ip_hour = 1000, conn_per_ip_min = 1000, sessions_per_ip = 1000 } }";
  char path[600];
  const size_t kind = test_row() / 3;
  uint16_t port;
  int i, k, end = -1;
  run r;
  client a, b;
  (void)snprintf(path, sizeof path, "%s", test_path(places[test_row() % 3]));
  content();
  CHECK_OK(file_write_all(test_path("mud.conf.lua"), conf, sizeof conf - 1));
  launch(&r, "", 0);
  port = listens(&r);
  visit(&a, port, "Bert", 1);
  client_close(&a);
  visit(&a, port, "Anna", 1);
  for (k = 0; k < 2; k++) {
    (void)remove(path);
    switch (kind) {
      case 0: CHECK(mkfifo(path, 0600) == 0); break;
      case 1: CHECK(mkfifo(path, 0600) == 0 && (end = open(path, O_RDONLY | O_NONBLOCK)) >= 0); break;       /* somebody opens it and never reads */
      case 2: CHECK(mkdir(path, 0700) == 0); break;
      case 3: CHECK(symlink(path, path) == 0); break;
      case 4: CHECK(symlink("/dev/zero", path) == 0); break;
      case 5: CHECK(symlink("/dev/null", path) == 0); break;
      default: CHECK(symlink("/dev/full", path) == 0); break;
    }
    for (i = 0; i < 40; i++) {                             /* enough lines for several files */
      CHECK_OK(client_open(&b, port));
      b.plain = 1;
      SETTLE(&b);
      answer(&b, NULL, "or new: ");
      answer(&b, "Bert", "Password: ");
      if (either(&b, PASS, "Choose 1-", "Here you are.")) answer(&b, "quit", "Choose 1-");
      client_close(&b);
    }
    answer(&a, "count", "coins 3 purse 1 bag 7.");
    (void)remove(path);
    if (end >= 0) { (void)close(end); end = -1; }
  }
  client_close(&a);
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
}

/* Somebody lays hands on the files of the database while the server runs. It
 * cannot save them from that, but it must not die of it: it goes on, ends when it
 * is told to, and afterwards it starts, or says why it does not. */
static void t_hands_on(void)
{
  static const char *const files[] = { "var/mud.db", "var/mud.db-wal", "var/mud.db.lock", "var" };
  static const char junk[] = "This is not what was here before. This is not what was here before. This is not what was here before.";
  const char *name = files[test_row() / 6];
  const size_t what = test_row() % 6;
  char path[600];
  int i, fd;
  run r;
  client a, b;
  uint16_t port;
  if (what > 1 && strcmp(name, "var") == 0) return;        /* a directory can only go away */
  (void)snprintf(path, sizeof path, "%s", test_path(name));
  content();
  launch(&r, "--make-admin Anna", 0);
  ends(&r, 0);
  buf_free(&r.said);
  launch(&r, "", 0);
  port = listens(&r);
  visit(&a, port, "Bert", 1);
  answer(&a, "more", "Now ");
  time_sleep_ms(300);
  /* It would be mapped into memory, and whoever cut it short would end the server. */
  CHECK(file_exists(test_path("var/mud.db-wal")) && !file_exists(test_path("var/mud.db-shm")));
  switch (what) {
    case 0: (void)rename(path, test_path("gone")); break;
    case 1: if (strcmp(name, "var") == 0) (void)chmod(path, 0); else (void)unlink(path); break;
    case 2: (void)truncate(path, 0); break;
    case 3: (void)truncate(path, 5000); break;
    case 4:                                                /* another file of the same name */
      (void)unlink(path);
      CHECK_OK(file_write_all(path, junk, sizeof junk - 1));
      break;
    default:                                               /* the same file with other bytes in the middle */
      CHECK((fd = open(path, O_WRONLY)) >= 0);
      for (i = 0; i < 40; i++) CHECK(pwrite(fd, junk, sizeof junk - 1, (off_t)(100 + 1024 * i)) == (ssize_t)(sizeof junk - 1));
      CHECK(close(fd) == 0);
  }
  for (i = 0; i < 10; i++) {
    answer(&a, "more", "Now ");
    answer(&a, "away", "> ");
    CHECK_OK(client_open(&b, port));
    b.plain = 1;
    SETTLE(&b);
    answer(&b, NULL, "or new: ");
    (void)either(&b, "Bert", ": ", NULL);
    client_close(&b);
    time_sleep_ms(50);
    if (has_ended(&r)) wrong(&r, "it ended after", name);
  }
  client_close(&a);
  CHECK(kill(r.pid, SIGTERM) == 0);
  for (i = 0; i < 40000 && !has_ended(&r); i++) time_sleep_ms(1);
  if (!r.ended || (r.code != 0 && r.code != 1)) wrong(&r, "it should end with 0 or 1", name);
  buf_free(&r.said);
  if (what == 1) (void)chmod(path, 0700);
  launch(&r, "", 0);
  for (i = 0; i < 40000 && !has_ended(&r) && !says(&r, "listening on port "); i++) time_sleep_ms(1);
  if (!has_ended(&r)) { CHECK(kill(r.pid, SIGTERM) == 0); ends(&r, 0); }
  else if (r.code != 1 || r.said.len < 20) wrong(&r, "it should say why it does not start", name);
  buf_free(&r.said);
}

/* Two at once --------------------------------------------------------------- */

static void t_twice(void)
{
  static const char *const second[][2] = { { "", "another server is using" }, { "--check-db", "another server is using" }, { "--make-admin Anna", "another server is using" }, { "--config other/mud.conf.lua", "port" } };
  const size_t row = test_row();
  run r, s;
  client a;
  uint16_t port;
  content();
  launch(&r, "", 0);
  port = listens(&r);
  visit(&a, port, "Anna", 1);
  if (row == 3) {                                          /* files of its own, and the same port */
    char conf[300];
    CHECK_OK(dir_make(test_path("other")));
    (void)sprintf(conf, "return { net = { port = %u, proxy_port = 0 }, dir = { content = '%.200s' } }", (unsigned)port, test_path("content"));
    put("other/mud.conf.lua", conf);
  }
  launch(&s, second[row][0], 0);
  ends(&s, 1);
  if (!says(&s, second[row][1])) wrong(&s, "it should say", second[row][1]);
  answer(&a, "count", "coins 3 purse 1 bag 7.");           /* the first notices nothing */
  client_close(&a);
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
  buf_free(&s.said);
}

/* A poor environment -------------------------------------------------------- */

static void t_closed(void)
{
  run r;
  client a;
  char *log;
  size_t n;
  int i;
  uint16_t port = 0;
  content();
  launch(&r, "", CLOSED_FDS);
  for (i = 0; i < 20000 && port == 0; i++) {
    if (file_read_all(test_path("var/log/server.log"), 1000000, &log, &n) == ERR_OK) {
      const char *at = strstr(log, "listening on port ");
      if (at && strchr(at, '\n')) port = (uint16_t)atoi(at + 18);
      free(log);
    }
    CHECK(!has_ended(&r));
    time_sleep_ms(2);
  }
  visit(&a, port, "Anna", 1);
  answer(&a, "count", "coins 3 purse 1 bag 7.");
  CHECK(!client_saw(&a, "INFO") && !client_saw(&a, "enters the world"));             /* the log is not told to players */
  client_close(&a);
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
  launch(&r, "--check-db", 0);
  ends(&r, 0);
  buf_free(&r.said);
}

/* Nobody reads what the server says: a pipe is full, a socket is, somebody
 * pressed Ctrl-S in the terminal. The log goes on, and so does the game. */
int posix_openpt(int flags);                   /* POSIX has them only for those who ask for more than POSIX */
int grantpt(int fd);
int unlockpt(int fd);
char *ptsname(int fd);

static void nobody_reads(int kind, int fd)
{
  static char fill[4096];
  int flags;
  if (kind == 2) { CHECK(tcflow(fd, TCOOFF) == 0); return; }
  memset(fill, '.', sizeof fill);
  flags = fcntl(fd, F_GETFL);
  CHECK(flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);
  while (write(fd, fill, sizeof fill) > 0) { }
  while (write(fd, fill, 1) > 0) { }
  CHECK(fcntl(fd, F_SETFL, flags) == 0);
}

static void t_nobody_reads(void)
{
  const int kind = (int)(test_row() % 3), later = (int)(test_row() / 3);
  char line[5000];
  run r;
  client a;
  char *log;
  size_t n, total;
  ssize_t got;
  int ends_of[2], i;
  uint16_t port = 0;
  content();
  if (kind == 0) CHECK(pipe(ends_of) == 0);
  else if (kind == 1) CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, ends_of) == 0);
  else {
    CHECK((ends_of[0] = posix_openpt(O_RDWR | O_NOCTTY)) >= 0 && grantpt(ends_of[0]) == 0 && unlockpt(ends_of[0]) == 0);
    CHECK((ends_of[1] = open(ptsname(ends_of[0]), O_RDWR | O_NOCTTY)) >= 0);
  }
  CHECK(fcntl(ends_of[0], F_SETFL, O_NONBLOCK) == 0);
  if (!later) nobody_reads(kind, ends_of[1]);              /* it was so before the start */
  stderr_as = ends_of[1];
  launch(&r, "", 0);
  for (i = 0; i < 20000 && port == 0; i++) {
    if (file_read_all(test_path("var/log/server.log"), 1000000, &log, &n) == ERR_OK) {
      const char *at = strstr(log, "listening on port ");
      if (at && strchr(at, '\n')) port = (uint16_t)atoi(at + 18);
      free(log);
    }
    CHECK(!has_ended(&r));
    time_sleep_ms(2);
  }
  if (later) nobody_reads(kind, ends_of[1]);
  visit(&a, port, "Bert", 1);
  answer(&a, "quit", "Choose 1-");
  client_close(&a);
  for (i = 0; i < 40; i++) {                             /* a line in the log for each */
    CHECK_OK(client_open(&a, port));
    a.plain = 1;
    SETTLE(&a);
    answer(&a, NULL, "or new: ");
    answer(&a, "Bert", "Password: ");
    answer(&a, PASS, "Choose 1-");
    client_close(&a);
  }
  visit(&a, port, "Anna", 1);
  answer(&a, "count", "coins 3 purse 1 bag 7.");
  /* Somebody reads again. The next line comes, and says what is missing. */
  if (kind == 2) CHECK(tcflow(ends_of[1], TCOON) == 0);
  for (i = 0, total = 0; i < 200 || (total == 0 && (kind != 2 || later)); i++) {      /* a stopped terminal took nothing */
    CHECK(i < 20000);
    while ((got = read(ends_of[0], line, sizeof line - 1)) > 0) total += (size_t)got;
    time_sleep_ms(1);
  }
  answer(&a, "quit", "Choose 1-");
  client_close(&a);
  for (i = 0; i < 5000 && (got = read(ends_of[0], line, sizeof line - 1)) <= 0; i++) time_sleep_ms(1);
  CHECK(got > 0);
  line[got] = 0;
  if (!strstr(line, "lines before this one are only in the log file)")) { fprintf(stderr, "  %s\n", line); CHECK(0); }
  time_sleep_ms(50);
  while (read(ends_of[0], line, sizeof line - 1) > 0) { }
  visit(&a, port, "Carl", 1);                              /* from now on nothing is missing */
  client_close(&a);
  for (i = 0; i < 5000 && (got = read(ends_of[0], line, sizeof line - 1)) <= 0; i++) time_sleep_ms(1);
  CHECK(got > 0);
  line[got] = 0;
  if (strstr(line, "lines before this one")) { fprintf(stderr, "  %s\n", line); CHECK(0); }
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
  (void)close(ends_of[0]);
  (void)close(ends_of[1]);
}

/* "stty tostop", and then "mud &": the system stops whoever writes to the
 * terminal from the background, unless they do not care. */
static void t_background(void)
{
  int master, up[2], fd, i, status = 0;
  pid_t between, it = 0;
  uint16_t port = 0;
  client a;
  char *log;
  size_t n;
  content();
  CHECK((master = posix_openpt(O_RDWR | O_NOCTTY)) >= 0 && grantpt(master) == 0 && unlockpt(master) == 0 && pipe(up) == 0);
  (void)fflush(stderr);
  between = fork();
  CHECK(between >= 0);
  if (between == 0) {                                      /* the shell */
    struct termios how;
    if (setsid() < 0 || (fd = open(ptsname(master), O_RDWR)) < 0 || tcgetattr(fd, &how) != 0) _exit(120);
    how.c_lflag |= TOSTOP;
    if (tcsetattr(fd, TCSANOW, &how) != 0) _exit(120);
    it = fork();
    if (it == 0) {
      if (setpgid(0, 0) != 0 || chdir(test_path(".")) != 0 || dup2(fd, 2) != 2) _exit(120);
      for (fd = 3; fd < 1024; fd++) (void)close(fd);
      (void)execl(test_program(), "mud", (char *)NULL);
      _exit(121);
    }
    if (write(up[1], &it, sizeof it) != (ssize_t)sizeof it) _exit(120);
    if (waitpid(it, &status, WUNTRACED) != it) _exit(120);
    if (WIFSTOPPED(status)) { (void)kill(it, SIGKILL); _exit(99); }
    _exit(WIFEXITED(status) ? WEXITSTATUS(status) : 98);
  }
  CHECK(read(up[0], &it, sizeof it) == (ssize_t)sizeof it);
  for (i = 0; i < 20000 && port == 0; i++) {
    CHECK(waitpid(between, &status, WNOHANG) == 0);        /* 99: it was stopped */
    if (file_read_all(test_path("var/log/server.log"), 1000000, &log, &n) == ERR_OK) {
      const char *at = strstr(log, "listening on port ");
      if (at && strchr(at, '\n')) port = (uint16_t)atoi(at + 18);
      free(log);
    }
    time_sleep_ms(2);
  }
  visit(&a, port, "Anna", 1);
  answer(&a, "count", "coins 3 purse 1 bag 7.");
  client_close(&a);
  CHECK(kill(it, SIGTERM) == 0);
  CHECK(waitpid(between, &status, 0) == between && WIFEXITED(status));
  CHECK(WEXITSTATUS(status) == 0);
  (void)close(master);
}

/* No file may grow past this, as on a full disk. It does not start, or it goes
 * on and says that it cannot save. */
static void t_full(void)
{
  static const unsigned long sizes[] = { 1, 100, 4096, 20000, 33000, 70000, 100000, 140000, 180000, 220000, 260000, 300000, 400000, 600000, 1000000, 4000000 };
  run r;
  client a;
  int i, good = 0;
  content();
  if (test_row() >= ARRAY_LEN(sizes)) {                    /* the second half has used the database before */
    launch(&r, "", 0);
    visit(&a, listens(&r), "Bob", 1);
    client_close(&a);
    CHECK(kill(r.pid, SIGTERM) == 0);
    ends(&r, 0);
    buf_free(&r.said);
  }
  most_bytes = sizes[test_row() % ARRAY_LEN(sizes)];
  launch(&r, "", PIPED);
  for (i = 0; !has_ended(&r) && !says(&r, "listening on port "); i++) { if (i > 20000) wrong(&r, "it says", "nothing"); time_sleep_ms(2); }
  if (!has_ended(&r)) {
    uint16_t port = listens(&r);
    CHECK_OK(client_open(&a, port));
    a.plain = 1;
    answer(&a, NULL, "or new: ");
    for (i = 0; i < 40 && !good; i++) {
      /* A slow machine: what the last round sent has let us in meanwhile. */
      if (either(&a, "new", i ? ": " : "Name for your account", "> ") || either(&a, "Anna", ": ", "> ")) { good = 1; break; }
      SEND(&a, PASS "\r\n");
      time_sleep_ms(20);
      SEND(&a, PASS "\r\n");
      time_sleep_ms(20);
      SEND(&a, "1\r\n");
      time_sleep_ms(20);
      SEND(&a, "Anna\r\n");
      time_sleep_ms(20);
      client_read(&a);
      good = client_saw(&a, "Here you are.");
      if (a.eof) { client_close(&a); CHECK_OK(client_open(&a, port)); a.plain = 1; answer(&a, NULL, "or new: "); }
    }
    for (i = 0; good && i < 40; i++) answer(&a, "more", "Now ");
    if (has_ended(&r)) wrong(&r, "it should go on", "");
    time_sleep_ms(500);
    client_close(&a);
    CHECK(kill(r.pid, SIGTERM) == 0);
    /* It tries for a while to save. That does not fill the log. */
    for (i = 0; i < 1000 && !has_ended(&r); i++) time_sleep_ms(3);
    CHECK(says(&r, "stopping"));
    if (!r.ended) {
      const char *p = strstr(r.said.data, "stopping");
      for (i = 0; (p = strchr(p, '\n')) != NULL; p++) i++;
      if (i > 25) wrong(&r, "it says", "too much");
      if (test_row() != 7) (void)kill(r.pid, SIGKILL);     /* one waits for the end */
    }
  }
  while (!has_ended(&r)) time_sleep_ms(2);
  if (r.code != 0 && r.code != 1 && (r.code != 1000 + SIGKILL || test_row() == 7)) wrong(&r, "it should end by itself", "0 or 1");
  test_note("bytes, played", most_bytes, (unsigned long)good);
  buf_free(&r.said);
  most_bytes = 0;                                          /* and with room again everything is well */
  launch(&r, "--check-db", 0);
  ends(&r, 0);
  buf_free(&r.said);
  launch(&r, "", 0);
  visit(&a, listens(&r), test_row() < ARRAY_LEN(sizes) ? "Carl" : "Bob", test_row() < ARRAY_LEN(sizes));
  answer(&a, "count", "coins 3 purse 1 bag 7.");
  client_close(&a);
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
}

static void t_few_files(void)
{
  run r;
  client c[30];
  int i, open_now = 0;
  uint16_t port;
  content();
  most_files = 4 + test_row();                             /* the first ones are not enough to start */
  launch(&r, "", 0);
  while (!has_ended(&r) && !says(&r, "listening on port ")) time_sleep_ms(2);
  test_note("files, started", most_files, r.ended == 0);
  if (r.ended) {
    if (r.code != 1 && most_files >= 10) wrong(&r, "it should end with", "1");        /* with fewer, not even its libraries may load */
    CHECK(says(&r, "\n") && r.said.len > 10 && most_files < 30);
    buf_free(&r.said);
    return;
  }
  port = listens(&r);
  for (i = 0; i < 30; i++) CHECK_OK(client_open(&c[i], port));
  time_sleep_ms(1500);
  for (i = 0; i < 30; i++) { client_read(&c[i]); if (!c[i].eof && c[i].in.len) open_now++; }
  CHECK(open_now < 25);
  for (i = 0; i < 30; i++) client_close(&c[i]);
  if (open_now > 1) {
    time_sleep_ms(1500);
    visit(&c[0], port, "Anna", 1);                         /* and then there is room again */
    answer(&c[0], "count", "coins 3 purse 1 bag 7.");
    client_close(&c[0]);
  }
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  buf_free(&r.said);
}

/* The first admin ----------------------------------------------------------- */

static void t_admin(void)
{
  run r;
  client a;
  char pass[80];
  const char *at;
  content();
  launch(&r, "--make-admin boss", 0);
  ends(&r, 0);
  CHECK(says(&r, "one use: "));
  at = strstr(r.said.data, "one use: ") + 9;
  (void)sprintf(pass, "%.*s", (int)(strcspn(at, "\n") > 70 ? 70 : strcspn(at, "\n")), at);
  buf_free(&r.said);
  launch(&r, "", 0);
  CHECK_OK(client_open(&a, listens(&r)));
  a.plain = 1;
  answer(&a, NULL, "or new: ");
  answer(&a, "Boss", "Password: ");
  answer(&a, pass, "New password: ");
  answer(&a, pass, "again: ");
  answer(&a, pass, "the password you have now");           /* not a new one */
  answer(&a, NULL, "New password: ");
  answer(&a, PASS, "again: ");
  answer(&a, PASS, "Choose 1-");
  answer(&a, "1", "Your name? ");
  answer(&a, "Boss", "Here you are.");
  answer(&a, "@status", "Running for");
  answer(&a, test_row() ? "@restart 0 new version" : "@shutdown 0", "Type yes to do it: ");
  buf_clear(&a.in);
  SEND(&a, "yes\r\n");
  ends(&r, test_row() ? 75 : 0);
  CHECK(!says(&r, pass) && !says(&r, PASS));
  client_close(&a);
  buf_free(&r.said);
}

/* Tests choose their own seed, so only the program shows that it takes one from
 * the system: else every start would roll the same dice. */
static void t_dice(void)
{
  static const char code[] = "function cmd_dice(pc) local t = {} for i = 1, 8 do t[i] = tostring(random(1000000)) end pc:tell('rolled ' .. table.concat(t, ' ') .. ' over') end\n";
  char rolled[4][200];
  int i, k;
  content();
  CHECK_OK(file_write_all(test_path("content/commands/dice.lua"), code, sizeof code - 1));
  for (i = 0; i < 4; i++) {
    run r;
    client a;
    const char *at;
    launch(&r, "", 0);
    visit(&a, listens(&r), "Anna", i == 0);
    buf_clear(&a.in);
    answer(&a, "dice", " over");
    buf_add_c(&a.in, 0);
    at = strstr(a.in.data, "rolled ");
    CHECK(at != NULL && strstr(at, " over") - at < (long)sizeof rolled[0]);
    (void)snprintf(rolled[i], sizeof rolled[i], "%.*s", (int)(strstr(at, " over") - at), at);
    for (k = 0; k < i; k++) if (strcmp(rolled[k], rolled[i]) == 0) { fprintf(stderr, "  start %d and start %d: %s\n", k + 1, i + 1, rolled[i]); CHECK(0); }
    client_close(&a);
    CHECK(kill(r.pid, SIGTERM) == 0);
    ends(&r, 0);
    buf_free(&r.said);
  }
}

/* The database has the hashes of the passwords, and logs have addresses. */
static unsigned look_at_modes(const char *dir, unsigned never)
{
  DIR *d = opendir(dir);
  struct dirent *e;
  unsigned n = 0;
  CHECK(d != NULL);
  while ((e = readdir(d)) != NULL) {
    char path[1200];
    struct stat st;
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    (void)snprintf(path, sizeof path, "%s/%.255s", dir, e->d_name);
    if (lstat(path, &st) != 0) continue;                   /* gone by now */
    if (st.st_mode & never) { fprintf(stderr, "  %s has mode %o\n", path, (unsigned)(st.st_mode & 07777u)); CHECK(0); }
    n++;
    if (S_ISDIR(st.st_mode)) n += look_at_modes(path, never);
  }
  (void)closedir(d);
  return n;
}

static void t_modes(void)
{
  static const unsigned masks[] = { 0, 02, 022, 027, 077 };
  run r;
  client a;
  unsigned before = (unsigned)test_row() / 2;
  content();
  (void)umask(0);
  if (test_row() % 2) CHECK(mkdir(test_path("var"), 0777) == 0);           /* somebody made it for the server */
  (void)umask((mode_t)masks[before]);
  launch(&r, "--make-admin boss", 0);
  ends(&r, 0);
  (void)look_at_modes(test_path("var"), 027u | masks[before]);
  buf_free(&r.said);
  launch(&r, "", 0);
  visit(&a, listens(&r), "Anna", 1);
  CHECK(look_at_modes(test_path("var"), 027u | masks[before]) >= 5);          /* the database, two files beside it, its lock, logs */
  CHECK(kill(r.pid, SIGTERM) == 0);
  ends(&r, 0);
  (void)look_at_modes(test_path("var"), 027u | masks[before]);
  client_close(&a);
  buf_free(&r.said);
}

const test_case suite_program[] = {
  { "lines", t_lines, T_ROWS(ARRAY_LEN(lines)) },
  { "lost_answer", t_lost_answer, T_ROWS(6) },
  { "ends", t_ends, T_WAITS | T_ROWS(7) },
  { "nohup", t_nohup, T_WAITS },
  { "hands_on", t_hands_on, T_WAITS | T_ROWS(24) },
  { "no_log", t_no_log, T_WAITS | T_ROWS(21) },
  { "twice", t_twice, T_ROWS(4) },
  { "closed", t_closed, T_PLAIN },
  { "background", t_background, T_WAITS },
  { "nobody_reads", t_nobody_reads, T_WAITS | T_ROWS(6) },
  { "full", t_full, T_LONG | T_WAITS | T_ROWS(32) },
  { "few_files", t_few_files, T_WAITS | T_ROWS(36) },
  { "admin", t_admin, T_WAITS | T_ROWS(2) },
  { "modes", t_modes, T_ROWS(10) },
  { "dice", t_dice, T_PLAIN },
  { NULL, NULL, 0 }
};
