/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The test runner. Every test runs in its own process with a timeout, so a
 * crash or a hang is a reported failure and nothing leaks into the next test.
 *
 *   mudtest [--filter text] [--seed n] [--sweep] [--fault n] [--jobs n] [--list] [--repeat n]
 */
#define _DARWIN_C_SOURCE   /* macOS hides _SC_NPROCESSORS_ONLN from strict POSIX */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "test.h"

#include "fault.h"
#include "memory.h"
#include "platform_time.h"
#include "random.h"

#define SUITE(name) extern const test_case suite_##name[];
#include "suites.h"
#undef SUITE

typedef struct suite { const char *name; const test_case *cases; } suite;
static const suite suites[] = {
#define SUITE(name) { #name, suite_##name },
#include "suites.h"
#undef SUITE
  { NULL, NULL }
};

/* Exit codes of a test process. */
enum { X_PASS = 0, X_CHECK = 41, X_LEAK = 42, X_FAULT_UNUSED = 43 };

static uint64_t rng;
static unsigned long seed;
static int sweeping;
static char test_dir[512];
static pid_t runner_pid;
static size_t row;

void test_failed(const char *file, int line, const char *what)
{
  fprintf(stderr, "  %s:%d: failed: %s\n", file, line, what);
  if (sweeping) fprintf(stderr, "  (fault at call %lu)\n", fault_calls());
  fflush(stderr);
  _exit(X_CHECK);
}

void test_note(const char *what, unsigned long a, unsigned long b)
{
  fprintf(stderr, "  %s: %lu (%ld) and %lu (%ld)\n", what, a, (long)a, b, (long)b);
}

int test_sweeping(void) { return sweeping; }
size_t test_row(void) { return row; }

uint64_t test_random(void)
{
  uint64_t z = (rng += (uint64_t)0x9e3779b97f4a7c15ul);
  z = (z ^ (z >> 30)) * (uint64_t)0xbf58476d1ce4e5b9ul;
  z = (z ^ (z >> 27)) * (uint64_t)0x94d049bb133111ebul;
  return z ^ (z >> 31);
}

uint64_t test_below(uint64_t n) { return n ? test_random() % n : 0; }

/* From folder to folder, because some tests make paths that are too long to be
 * written out. */
static void empty_folder(int fd)
{
  DIR *d = fd >= 0 ? fdopendir(fd) : NULL;
  struct dirent *ent;
  if (!d) { if (fd >= 0) (void)close(fd); return; }
  while ((ent = readdir(d)) != NULL) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
    if (unlinkat(fd, ent->d_name, 0) == 0) continue;
    empty_folder(openat(fd, ent->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW));
    (void)unlinkat(fd, ent->d_name, AT_REMOVEDIR);
  }
  (void)closedir(d);
}

static void remove_tree(const char *path)
{
  empty_folder(open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW));
  (void)rmdir(path);
}

static void dir_name(char *out, size_t n, pid_t pid)
{
  const char *base = getenv("TMPDIR");
  (void)snprintf(out, n, "%s/mudtest-%ld-%ld", base && *base ? base : "/tmp",
                 (long)runner_pid, (long)pid);
}

const char *test_path(const char *name)
{
  static char out[8][1024];
  static int next;
  char *p = out[next];
  next = (next + 1) % 8;
  if (!test_dir[0]) {
    dir_name(test_dir, sizeof test_dir, getpid());
    (void)mkdir(test_dir, 0700);
  }
  (void)snprintf(p, sizeof out[0], "%s/%s", test_dir, name);
  return p;
}

static char program[1024];
const char *test_program(void) { return program; }

typedef struct job {
  pid_t pid;
  const char *suite;
  const test_case *t;
  size_t row;
  unsigned long fault_at;
  unsigned long seed;                /* each repeat has its own */
  uint64_t started, deadline;
  int timed_out;
  int err_fd;
} job;

typedef struct result { int ok; int fault_unused; char why[128]; } result;

static void child(const job *j)
{
  uint64_t before;
  size_t i;
  /* The same test gets the same numbers whichever others are run. */
  seed = j->seed;
  rng = hash_u64(seed);
  for (i = 0; j->t->name[i]; i++) rng = rng * 31u + (unsigned char)j->t->name[i];
  row = j->row;
  rng += (uint64_t)row << 32;
  before = mem_blocks();
  sweeping = j->fault_at != 0;
  fault_arm(sweeping ? FAULT_ALL : 0, j->fault_at);
  j->t->fn();
  if (sweeping && fault_fired() == 0) _exit(X_FAULT_UNUSED);
  fault_arm(0, 0);
  if (mem_blocks() != before) {
    unsigned a;
    fprintf(stderr, "  leaked %lu blocks:", UL(mem_blocks() - before));
    for (a = 0; a < MEM_AREAS; a++)
      if (mem_used((mem_area)a))
        fprintf(stderr, " %s %lu bytes", mem_area_name((mem_area)a), UL(mem_used((mem_area)a)));
    fprintf(stderr, "\n");
    if (sweeping) fprintf(stderr, "  (fault at call %lu)\n", j->fault_at);
    _exit(X_LEAK);
  }
  /* exit, not _exit: LeakSanitizer looks for what the counters cannot see. */
  exit(X_PASS);
}

static int start(job *j, unsigned long timeout_ms)
{
  int fds[2], fd;
  char tmpl[] = "/tmp/mudtest-out-XXXXXX";
  fflush(stdout);
  fflush(stderr);
  fds[0] = mkstemp(tmpl);
  if (fds[0] < 0) { perror("mkstemp"); return 0; }
  (void)unlink(tmpl);
  j->pid = fork();
  if (j->pid < 0) { perror("fork"); (void)close(fds[0]); return 0; }
  if (j->pid == 0) {
    (void)dup2(fds[0], 1);
    (void)dup2(fds[0], 2);
    for (fd = 3; fd < 1024; fd++) (void)close(fd);         /* what belongs to the other tests, too */
    (void)setpgid(0, 0);
    child(j);
  }
  (void)setpgid(j->pid, j->pid);
  j->err_fd = fds[0];
  j->timed_out = 0;
  j->started = time_mono_ms();
  j->deadline = j->started + timeout_ms;
  return 1;
}

static void show_output(int fd)
{
  char buf[4096];
  ssize_t n;
  (void)lseek(fd, 0, SEEK_SET);
  while ((n = read(fd, buf, sizeof buf)) > 0) (void)fwrite(buf, 1, (size_t)n, stdout);
}

static result judge(const job *j, int status)
{
  result r;
  int flags = j->t->flags;
  int crashed = WIFSIGNALED(status) ||
                (WIFEXITED(status) && WEXITSTATUS(status) != X_PASS && WEXITSTATUS(status) < X_CHECK) ||
                (WIFEXITED(status) && WEXITSTATUS(status) > X_FAULT_UNUSED);
  int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  memset(&r, 0, sizeof r);
  if (j->timed_out) {
    r.ok = (flags & T_HANGS) != 0;
    strcpy(r.why, "timed out");
  } else if (crashed) {
    r.ok = (flags & T_CRASHES) != 0;
    if (WIFSIGNALED(status)) (void)snprintf(r.why, sizeof r.why, "killed by signal %d", WTERMSIG(status));
    else (void)snprintf(r.why, sizeof r.why, "exited with code %d (sanitizer report?)", code);
  } else if (code == X_LEAK) {
    r.ok = (flags & T_LEAKS) != 0;
    strcpy(r.why, "leaked memory");
  } else if (code == X_CHECK) {
    r.ok = (flags & T_FAILS) != 0;
    strcpy(r.why, "a check failed");
  } else {
    r.ok = (flags & (T_HANGS | T_CRASHES | T_LEAKS | T_FAILS)) == 0;
    strcpy(r.why, "passed, but was meant to be caught");
  }
  r.fault_unused = code == X_FAULT_UNUSED;
  return r;
}

/* One line for a whole table, and one for each row that failed. */
typedef struct tally { const test_case *t; size_t done, bad; } tally;

static size_t rows_of(const test_case *t) { return t->flags >= 256 ? (size_t)t->flags / 256 : 0; }

static void full_name(const char *suite, const test_case *t, size_t r, char *out, size_t n)
{
  if (rows_of(t)) (void)snprintf(out, n, "%s.%s.%lu", suite, t->name, UL(r));
  else (void)snprintf(out, n, "%s.%s", suite, t->name);
}

static void count_row(const job *j, int ok)
{
  static tally all[32];
  size_t i, free_one = 0;
  for (i = 0; i < ARRAY_LEN(all) && all[i].t != j->t; i++) if (!all[i].t) free_one = i;
  if (i == ARRAY_LEN(all)) { i = free_one; all[i].t = j->t; all[i].done = all[i].bad = 0; }
  all[i].done++;
  all[i].bad += !ok;
  if (all[i].done < rows_of(j->t)) return;
  printf("%s  %s.%s: %lu rows\n", all[i].bad ? "FAIL" : "ok  ", j->suite, j->t->name, UL(all[i].done));
  all[i].t = NULL;
}

static void cleanup_dir(pid_t pid)
{
  char path[512];
  struct stat st;
  dir_name(path, sizeof path, pid);
  if (stat(path, &st) == 0) remove_tree(path);
}

/* How much of the machine a test takes, in quarters of a job. */
static size_t quarters(const test_case *t, unsigned long jobs) { return (t->flags & T_WAITS) && jobs > 1 ? 1 : 4; }

int main(int argc, char **argv)
{
  const char *filters[16];
  size_t nfilters = 0;
  unsigned long jobs_max = 0, repeat = 1;
  int sweep = 0, list = 0, i;
  job *running;
  size_t nrunning = 0, passed = 0, failed = 0, runs = 0, taken = 0;
  size_t si = 0, ci = 0, ri = 0;
  unsigned long next_fault = 1, rep = 0, only_fault = 0;
  int sweep_done = 0;
  uint64_t t0 = time_mono_ms();

  runner_pid = getpid();
  {
    const char *slash = strrchr(argv[0], '/');
    char here[700];
    if (!getcwd(here, sizeof here)) return 2;                 /* the program runs in other directories */
    (void)snprintf(program, sizeof program, "%s%s%.*smud", argv[0][0] == '/' ? "" : here, argv[0][0] == '/' ? "" : "/", slash ? (int)(slash - argv[0]) + 1 : 0, argv[0]);
  }
  /* Room for repeats to count up from it, and different in runs side by side. */
  seed = ((unsigned long)time_wall_sec() % 1000000u * 100000u + (unsigned long)getpid() % 100000u) * 1000u;
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--filter") == 0 && i + 1 < argc && nfilters < 16) filters[nfilters++] = argv[++i];
    else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) seed = strtoul(argv[++i], NULL, 10);
    else if (strcmp(argv[i], "--jobs") == 0 && i + 1 < argc) jobs_max = strtoul(argv[++i], NULL, 10);
    else if (strcmp(argv[i], "--repeat") == 0 && i + 1 < argc) repeat = strtoul(argv[++i], NULL, 10);
    else if (strcmp(argv[i], "--fault") == 0 && i + 1 < argc) only_fault = strtoul(argv[++i], NULL, 10);   /* one run of a sweep */
    else if (strcmp(argv[i], "--sweep") == 0) sweep = 1;
    else if (strcmp(argv[i], "--list") == 0) list = 1;
    else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
  }
  if (jobs_max == 0) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    jobs_max = n > 0 ? (unsigned long)n + (unsigned long)n / 2 : 1;       /* many tests wait for something */
  }
  running = calloc(jobs_max * 4, sizeof *running);
  if (!running) return 2;
  if (!list) printf("seed %lu%s\n", seed, sweep ? ", fault sweep" : "");

  for (;;) {
    size_t k;
    int status;
    pid_t pid;
    /* Start as many as fit. In a sweep each run is one test with one fault. */
    while (taken < jobs_max * 4 && suites[si].name) {
      const test_case *t = &suites[si].cases[ci];
      size_t f;
      int wanted = nfilters == 0;
      char full[256];
      if (!t->name) { si++; ci = ri = 0; continue; }
      full_name(suites[si].name, t, ri, full, sizeof full);
      for (f = 0; f < nfilters; f++) if (strstr(full, filters[f])) wanted = 1;
      if ((sweep || only_fault) && !(t->flags & T_SWEEP)) wanted = 0;
      if (list && wanted) printf("%s\n", full);
      if (!wanted || list) { if (++ri >= rows_of(t)) { ri = 0; ci++; } continue; }
      if (sweep && sweep_done) {
        /* Runs of the last test may still be going; that is fine. */
        printf("ok    %s: %lu faults\n", full, next_fault - 1);
        if (++ri >= rows_of(t)) { ri = 0; ci++; }
        next_fault = 1;
        sweep_done = 0;
        continue;
      }
      if (taken + quarters(t, jobs_max) > jobs_max * 4) break;
      taken += quarters(t, jobs_max);
      running[nrunning].suite = suites[si].name;
      running[nrunning].t = t;
      running[nrunning].row = ri;
      running[nrunning].fault_at = sweep ? next_fault++ : only_fault;
      running[nrunning].seed = seed + rep;
      if (!start(&running[nrunning], (t->flags & T_HANGS) ? 1000u : (t->flags & T_LONG) ? 600000u : 60000u))
        return 2;
      nrunning++;
      runs++;
      if (!sweep) {
        if (++rep >= repeat) { rep = 0; if (++ri >= rows_of(t)) { ri = 0; ci++; } }
      }
    }
    if (nrunning == 0) break;
    pid = waitpid(-1, &status, WNOHANG);
    if (pid <= 0) {
      uint64_t now = time_mono_ms();
      for (k = 0; k < nrunning; k++) {
        if (!running[k].timed_out && now > running[k].deadline) {
          running[k].timed_out = 1;
          (void)kill(-running[k].pid, SIGKILL);
        }
      }
      time_sleep_ms(1);
      continue;
    }
    for (k = 0; k < nrunning; k++) {
      result r;
      if (running[k].pid != pid) continue;
      (void)kill(-pid, SIGKILL);   /* anything the test left running */
      r = judge(&running[k], status);
      if (r.fault_unused) {
        const test_case *t = suites[si].name ? &suites[si].cases[ci] : NULL;
        if (t == running[k].t && ri == running[k].row && !sweep_done) {
          sweep_done = 1;
          next_fault = running[k].fault_at;
        }
        r.ok = 1;
      }
      if (r.ok) {
        passed++;
        if (!sweep && repeat == 1 && nfilters == 0 && rows_of(running[k].t)) count_row(&running[k], 1);
        else if (!sweep && repeat == 1) {
          char full[256];
          unsigned long ms = UL(time_mono_ms() - running[k].started);
          full_name(running[k].suite, running[k].t, running[k].row, full, sizeof full);
          if (ms < 1000) printf("ok    %s\n", full); else printf("ok    %s, %lu ms\n", full, ms);
        }
      } else {
        char full[256];
        failed++;
        full_name(running[k].suite, running[k].t, running[k].row, full, sizeof full);
        printf("FAIL  %s: %s\n", full, r.why);
        if (!sweep && repeat == 1 && nfilters == 0 && rows_of(running[k].t)) count_row(&running[k], 0);
        printf("  replay with --seed %lu", running[k].seed);
        if (running[k].fault_at) printf(" --fault %lu", running[k].fault_at);
        printf("\n");
        show_output(running[k].err_fd);
      }
      fflush(stdout);
      (void)close(running[k].err_fd);
      cleanup_dir(pid);
      taken -= quarters(running[k].t, jobs_max);
      running[k] = running[--nrunning];
      break;
    }
  }
  free(running);
  if (list) return 0;
  printf("%lu runs, %lu passed, %lu failed, %lu ms, seed %lu\n",
         UL(runs), UL(passed), UL(failed), UL(time_mono_ms() - t0), seed);
  return failed ? 1 : 0;
}

/* The runner checks itself: each of these must be caught. */

static volatile int *volatile nowhere;
static void t_segfault(void) { *nowhere = 1; }
static void t_hang(void) { for (;;) time_sleep_ms(1000); }
static void t_leak(void) { CHECK(mem_alloc(MEM_GENERAL, 100) != NULL); }
static void t_check(void) { CHECK(1 + 1 == 3); }
static void t_abort(void) { abort(); }
static void t_seed(void)
{
  uint64_t a = test_random(), b = test_random();
  CHECK(a != b);
  CHECK(test_below(10) < 10);
}
static void t_sweep(void)
{
  void *p = mem_alloc(MEM_GENERAL, 10), *q;
  if (!p) return;
  q = mem_alloc(MEM_GENERAL, 10);
  mem_free(p);
  mem_free(q);
}

const test_case suite_runner[] = {
  { "reports_segfault", t_segfault, T_CRASHES },
  { "reports_hang", t_hang, T_HANGS },
  { "reports_leak", t_leak, T_LEAKS },
  { "reports_failed_check", t_check, T_FAILS },
  { "reports_abort", t_abort, T_CRASHES },
  { "random_is_seeded", t_seed, T_PLAIN },
  { "sweep_finds_every_call", t_sweep, T_SWEEP },
  { NULL, NULL, 0 }
};
