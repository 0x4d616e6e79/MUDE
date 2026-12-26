/* SPDX-License-Identifier: GPL-2.0-only */
#include "platform_file.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fault.h"

err file_read_all(const char *path, size_t max, char **data, size_t *len)
{
  struct stat st;
  char *buf;
  size_t size, got = 0;
  int fd;
  *data = NULL;
  *len = 0;
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);      /* or a pipe in its place would hold up everybody */
  if (fd < 0) return errno == ENOENT ? ERR_NOT_FOUND : ERR_IO;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { (void)close(fd); return ERR_IO; }
  if (st.st_size < 0 || (uint64_t)st.st_size > max) { (void)close(fd); return ERR_LIMIT; }
  size = (size_t)st.st_size;
  buf = fault_hit(FAULT_ALLOC) ? NULL : malloc(size + 1);
  if (!buf) { (void)close(fd); return ERR_NOMEM; }
  while (got < size) {
    ssize_t r = read(fd, buf + got, size - got);
    if (r < 0 && errno == EINTR) continue;
    if (r < 0) { free(buf); (void)close(fd); return ERR_IO; }
    if (r == 0) break;
    got += (size_t)r;
  }
  (void)close(fd);
  buf[got] = 0;
  *data = buf;
  *len = got;
  return ERR_OK;
}

err file_open_append(const char *path, int *fd)
{
  *fd = -1;
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  *fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NONBLOCK, 0640);
  return *fd < 0 ? ERR_IO : ERR_OK;
}

err file_append(int fd, const char *data, size_t len)
{
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  while (len > 0) {
    ssize_t r = write(fd, data, len);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return ERR_IO;
    data += r;
    len -= (size_t)r;
  }
  return ERR_OK;
}

void file_close(int fd) { if (fd >= 0) (void)close(fd); }

err file_write_all(const char *path, const char *data, size_t len)
{
  err e;
  int fd;
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NONBLOCK, 0640);
  if (fd < 0) return ERR_IO;
  e = file_append(fd, data, len);
  if (close(fd) != 0 && e == ERR_OK) e = ERR_IO;
  return e;
}

int file_exists(const char *path)
{
  struct stat st;
  return stat(path, &st) == 0;
}

int64_t file_size(const char *path)
{
  struct stat st;
  if (stat(path, &st) != 0) return -1;
  return (int64_t)st.st_size;
}

err file_remove(const char *path)
{
  if (unlink(path) == 0) return ERR_OK;
  return errno == ENOENT ? ERR_NOT_FOUND : ERR_IO;
}

err file_rename(const char *from, const char *to)
{
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  return rename(from, to) == 0 ? ERR_OK : ERR_IO;
}

err dir_make(const char *path)
{
  char part[PATH_TEXT_MAX];
  size_t n = strlen(path), i;
  struct stat st;
  if (n == 0 || n >= sizeof part) return ERR_ARG;
  memcpy(part, path, n + 1);
  for (i = 1; i <= n; i++) {
    if (part[i] != '/' && part[i] != 0) continue;
    part[i] = 0;
    if (mkdir(part, 0750) != 0 && errno != EEXIST) return ERR_IO;
    if (i < n) part[i] = '/';
  }
  if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return ERR_IO;
  return ERR_OK;
}

static int by_name(const void *a, const void *b)
{
  return strcmp(*(char *const *)a, *(char *const *)b);
}

typedef struct names { char **v; size_t count, cap; } names;

static err keep_name(names *l, const char *name)
{
  size_t n = strlen(name) + 1;
  char *copy;
  if (l->count == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 32;
    char **grown = realloc(l->v, cap * sizeof *grown);
    if (!grown) return ERR_NOMEM;
    l->v = grown;
    l->cap = cap;
  }
  copy = malloc(n);
  if (!copy) return ERR_NOMEM;
  memcpy(copy, name, n);
  l->v[l->count++] = copy;
  return ERR_OK;
}

enum { NO_FOLDERS = -1, ONLY_FOLDERS = -2 };

/* below is the way from path to this directory, or empty. levels: how many may
 * still follow, or one of the two above. */
static err gather(names *l, const char *path, const char *below, const char *suffix, int levels)
{
  char full[PATH_TEXT_MAX], name[PATH_TEXT_MAX];
  const char *slash = below[0] ? "/" : "";
  struct dirent *ent;
  size_t slen = strlen(suffix);
  DIR *d;
  err e = ERR_OK;
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  if ((size_t)snprintf(full, sizeof full, "%s%s%s", path, slash, below) >= sizeof full) return ERR_LIMIT;
  d = opendir(full);
  if (!d) return errno == ENOENT ? ERR_NOT_FOUND : ERR_IO;
  while (e == ERR_OK && (ent = readdir(d)) != NULL) {
    size_t n = strlen(ent->d_name);
    struct stat st;
    if (ent->d_name[0] == '.') continue;
    if ((size_t)snprintf(name, sizeof name, "%s%s%s", below, slash, ent->d_name) >= sizeof name ||
        (size_t)snprintf(full, sizeof full, "%s/%s", path, name) >= sizeof full) {
      if (levels >= 0) e = ERR_LIMIT;
      continue;
    }
    if (stat(full, &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      if (levels == ONLY_FOLDERS) e = keep_name(l, name);
      if (levels >= 0) e = levels == 0 ? ERR_LIMIT : gather(l, path, name, suffix, levels - 1);
      if (e == ERR_NOT_FOUND) e = ERR_OK;                 /* gone in this moment */
    } else if (levels != ONLY_FOLDERS && S_ISREG(st.st_mode) && n > slen && strcmp(ent->d_name + n - slen, suffix) == 0) e = keep_name(l, name);
  }
  (void)closedir(d);
  return e;
}

static err each_name(const char *path, const char *suffix, int levels, dir_fn fn, void *ctx)
{
  names l;
  size_t i;
  err e;
  memset(&l, 0, sizeof l);
  e = gather(&l, path, "", suffix, levels);
  if (l.count > 1) qsort(l.v, l.count, sizeof *l.v, by_name);
  for (i = 0; i < l.count; i++) {
    if (e == ERR_OK) e = fn(ctx, l.v[i]);
    free(l.v[i]);
  }
  free(l.v);
  return e;
}

err dir_each(const char *path, const char *suffix, dir_fn fn, void *ctx) { return each_name(path, suffix, NO_FOLDERS, fn, ctx); }
err dir_tree(const char *path, const char *suffix, dir_fn fn, void *ctx) { return each_name(path, suffix, DIR_LEVELS, fn, ctx); }
err dir_folders(const char *path, dir_fn fn, void *ctx) { return each_name(path, "", ONLY_FOLDERS, fn, ctx); }

err file_lock(const char *path, int *fd)
{
  struct flock lk;
  *fd = -1;
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  *fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0640);
  if (*fd < 0) return ERR_IO;
  memset(&lk, 0, sizeof lk);
  lk.l_type = F_WRLCK;
  lk.l_whence = SEEK_SET;
  if (fcntl(*fd, F_SETLK, &lk) != 0) {
    int held = errno == EACCES || errno == EAGAIN;
    (void)close(*fd);
    *fd = -1;
    return held ? ERR_BUSY : ERR_IO;
  }
  return ERR_OK;
}

void file_unlock(int fd) { file_close(fd); }

err sys_random(void *out, size_t n)
{
  char *p = out;
  int fd;
  if (fault_hit(FAULT_FILE)) return ERR_IO;
  fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return ERR_IO;
  while (n > 0) {
    ssize_t r = read(fd, p, n);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) { (void)close(fd); return ERR_IO; }
    p += r;
    n -= (size_t)r;
  }
  (void)close(fd);
  return ERR_OK;
}

void sys_wipe(void *p, size_t n)
{
  volatile char *v = p;
  while (n--) *v++ = 0;
}

static volatile sig_atomic_t stop_requested;
static wake_pipe *volatile signal_wake;

static void on_stop(int sig)
{
  (void)sig;
  stop_requested = 1;
  if (signal_wake) wake_signal(signal_wake);
}

static int terminal = 2;

/* A terminal, which somebody may stop with Ctrl-S, is opened once more so that it
 * never waits: to change the descriptor 2 would change it for the shell, too. In
 * all else, what poll allows never waits when it is as short as this (POSIX:
 * _POSIX_PIPE_BUF). macOS cannot poll every device and says POLLNVAL. */
#define OFFER_BYTES 512u

err stderr_offer(const char *data, size_t len)
{
  while (len > 0) {
    struct pollfd p;
    ssize_t r;
    p.fd = terminal;
    p.events = POLLOUT;
    p.revents = 0;
    if (terminal == 2 && (poll(&p, 1, 0) != 1 || !(p.revents & (POLLOUT | POLLNVAL)))) return ERR_BUSY;
    r = write(terminal, data, len < OFFER_BYTES ? len : OFFER_BYTES);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return ERR_IO;
    data += r;
    len -= (size_t)r;
  }
  return ERR_OK;
}

err process_init(void)
{
  struct sigaction sa;
  int fd;
  /* A socket or a log file in the place of a closed stderr would receive what
   * is meant for the terminal. */
  do fd = open("/dev/null", O_RDWR); while (fd >= 0 && fd < 3);
  if (fd < 0) return ERR_IO;
  (void)close(fd);
  if (isatty(2) && ttyname(2)) {
    fd = open(ttyname(2), O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) terminal = fd;
  }
  (void)umask(umask(0) | 027);                             /* SQLite would let everybody read the database */
  memset(&sa, 0, sizeof sa);
  sigemptyset(&sa.sa_mask);
  sa.sa_handler = SIG_IGN;                                 /* the call that failed says so */
  if (sigaction(SIGPIPE, &sa, NULL) != 0 || sigaction(SIGXFSZ, &sa, NULL) != 0) return ERR_IO;
  return sigaction(SIGTTOU, &sa, NULL) == 0 ? ERR_OK : ERR_IO;      /* or "stty tostop" stops a server in the background */
}

err signals_install(wake_pipe *w)
{
  struct sigaction sa, before;
  signal_wake = w;
  memset(&sa, 0, sizeof sa);
  sigemptyset(&sa.sa_mask);
  sa.sa_handler = w ? on_stop : SIG_DFL;
  if (sigaction(SIGTERM, &sa, NULL) != 0 || sigaction(SIGINT, &sa, NULL) != 0) return ERR_IO;
  /* The terminal was closed, unless nohup asked to go on then. */
  if (sigaction(SIGHUP, NULL, &before) != 0) return ERR_IO;
  if (before.sa_handler != SIG_IGN && sigaction(SIGHUP, &sa, NULL) != 0) return ERR_IO;
  return ERR_OK;
}

/* The handler runs on the main thread only, so it is not in the middle of it. */
void signals_quiet(void) { signal_wake = NULL; }

int signals_stop_requested(void) { return stop_requested != 0; }
