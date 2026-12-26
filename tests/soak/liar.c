/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * An operating system that lies. Loaded under the real program with LD_PRELOAD,
 * it lets system calls and allocations fail now and then, do half of the work, or
 * come back early. Linux only. How many of 100,000 calls fail is read from a file
 * that siege writes, so that the storm can begin and end while the server runs.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { L_MEMORY = 1, L_FILES = 2, L_SOCKETS = 4, L_THREADS = 8, L_CLOCK = 16 };

typedef struct orders { volatile uint32_t often, kinds; volatile int32_t clock_sec; volatile uint32_t told; } orders;
static orders none, *now = &none;

extern void *__libc_malloc(size_t n);
extern void *__libc_calloc(size_t n, size_t size);
extern void *__libc_realloc(void *p, size_t n);

/* Every thread has its own dice; the first throw takes the address of a local. */
static int lie(unsigned kind)
{
  static __thread uint64_t dice;
  uint32_t often = now->often;
  if (!often || !(now->kinds & kind)) return 0;
  if (!dice) dice = (uint64_t)(uintptr_t)&dice * 0x9e3779b97f4a7c15ul ^ (uint64_t)getpid();
  dice ^= dice << 13;
  dice ^= dice >> 7;
  dice ^= dice << 17;
  if (dice % 100000u >= often) return 0;
  __atomic_fetch_add(&now->told, 1, __ATOMIC_RELAXED);
  return 1 + (int)((dice >> 32) % 1000u);
}

static void *next(const char *name)
{
  void *p = dlsym(RTLD_NEXT, name);
  if (!p) abort();
  return p;
}

#define REAL(result, name, args) static result (*real) args; if (!real) *(void **)&real = next(name)

__attribute__((constructor)) static void begin(void)
{
  const char *path = getenv("LIAR");
  int fd = path ? open(path, O_RDWR) : -1;
  void *p = fd >= 0 ? mmap(NULL, sizeof *now, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
  if (p != MAP_FAILED) now = p;
}

/* Memory --------------------------------------------------------------------- */

void *malloc(size_t n) { if (lie(L_MEMORY)) { errno = ENOMEM; return NULL; } return __libc_malloc(n); }
void *calloc(size_t n, size_t size) { if (lie(L_MEMORY)) { errno = ENOMEM; return NULL; } return __libc_calloc(n, size); }
void *realloc(void *p, size_t n) { if (lie(L_MEMORY)) { errno = ENOMEM; return NULL; } return __libc_realloc(p, n); }

/* Files ------------------------------------------------------------------------ */

static int is_socket(int fd)
{
  int type;
  socklen_t n = sizeof type;
  int before = errno, yes = getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &n) == 0;
  errno = before;
  return yes;
}

static int pick_error(int how, const int *list, int count) { errno = list[how % count]; return -1; }
static const int disk[] = { EIO, ENOSPC, EDQUOT, EINTR, EIO };
static const int opening[] = { EMFILE, ENFILE, EACCES, EIO, ENOSPC, EINTR, ENOENT };
static const int lines[] = { EINTR, EAGAIN, ECONNRESET, EPIPE, ETIMEDOUT, ENOBUFS, ENOMEM, EHOSTUNREACH };

int open(const char *path, int flags, ...)
{
  mode_t mode = 0;
  int how = lie(L_FILES);
  REAL(int, "open", (const char *, int, ...));
  if (flags & O_CREAT) { va_list a; va_start(a, flags); mode = va_arg(a, mode_t); va_end(a); }
  if (how) return pick_error(how, opening, 7);
  return real(path, flags, mode);
}

int open64(const char *path, int flags, ...)
{
  mode_t mode = 0;
  int how = lie(L_FILES);
  REAL(int, "open64", (const char *, int, ...));
  if (flags & O_CREAT) { va_list a; va_start(a, flags); mode = va_arg(a, mode_t); va_end(a); }
  if (how) return pick_error(how, opening, 7);
  return real(path, flags, mode);
}

ssize_t read(int fd, void *p, size_t n)
{
  int how = lie(L_FILES | L_SOCKETS);
  REAL(ssize_t, "read", (int, void *, size_t));
  if (how && is_socket(fd)) return how % 2 ? real(fd, p, n ? 1 : 0) : pick_error(how / 2, lines, 8);
  if (how) return how % 2 ? real(fd, p, n / 2 + (n & 1)) : pick_error(how / 2, disk, 5);
  return real(fd, p, n);
}

ssize_t write(int fd, const void *p, size_t n)
{
  int how = fd == 2 ? 0 : lie(L_FILES | L_SOCKETS);
  REAL(ssize_t, "write", (int, const void *, size_t));
  if (how && is_socket(fd)) return how % 2 ? real(fd, p, n ? 1 : 0) : pick_error(how / 2, lines, 8);
  if (how) return how % 2 ? real(fd, p, n / 2) : pick_error(how / 2, disk, 5);
  return real(fd, p, n);
}

ssize_t recv(int fd, void *p, size_t n, int flags)
{
  int how = lie(L_SOCKETS);
  REAL(ssize_t, "recv", (int, void *, size_t, int));
  if (how) return how % 2 ? real(fd, p, n ? 1 : 0, flags) : pick_error(how / 2, lines, 8);
  return real(fd, p, n, flags);
}

ssize_t send(int fd, const void *p, size_t n, int flags)
{
  int how = lie(L_SOCKETS);
  REAL(ssize_t, "send", (int, const void *, size_t, int));
  if (how) return how % 2 ? real(fd, p, n ? 1 : 0, flags) : pick_error(how / 2, lines, 8);
  return real(fd, p, n, flags);
}

ssize_t pread64(int fd, void *p, size_t n, off64_t at)
{
  int how = lie(L_FILES);
  REAL(ssize_t, "pread64", (int, void *, size_t, off64_t));
  if (how) return how % 2 ? real(fd, p, n / 2, at) : pick_error(how / 2, disk, 5);
  return real(fd, p, n, at);
}

ssize_t pwrite64(int fd, const void *p, size_t n, off64_t at)
{
  int how = lie(L_FILES);
  REAL(ssize_t, "pwrite64", (int, const void *, size_t, off64_t));
  if (how) return how % 2 ? real(fd, p, n / 2, at) : pick_error(how / 2, disk, 5);
  return real(fd, p, n, at);
}

ssize_t pread(int fd, void *p, size_t n, off_t at) { return pread64(fd, p, n, at); }
ssize_t pwrite(int fd, const void *p, size_t n, off_t at) { return pwrite64(fd, p, n, at); }

#define SIMPLE(name, parameters, names, kind, list, count) \
  int name parameters { int how = lie(kind); REAL(int, #name, parameters); return how ? pick_error(how, list, count) : real names; }

SIMPLE(fsync, (int fd), (fd), L_FILES, disk, 5)
SIMPLE(fdatasync, (int fd), (fd), L_FILES, disk, 5)
SIMPLE(ftruncate, (int fd, off_t n), (fd, n), L_FILES, disk, 5)
SIMPLE(ftruncate64, (int fd, off64_t n), (fd, n), L_FILES, disk, 5)
SIMPLE(unlink, (const char *a), (a), L_FILES, opening, 7)
SIMPLE(rename, (const char *a, const char *b), (a, b), L_FILES, opening, 7)
SIMPLE(mkdir, (const char *a, mode_t m), (a, m), L_FILES, opening, 7)
SIMPLE(stat, (const char *a, struct stat *b), (a, b), L_FILES, opening, 7)
SIMPLE(fstat, (int a, struct stat *b), (a, b), L_FILES, disk, 5)
SIMPLE(stat64, (const char *a, struct stat64 *b), (a, b), L_FILES, opening, 7)
SIMPLE(fstat64, (int a, struct stat64 *b), (a, b), L_FILES, disk, 5)
SIMPLE(access, (const char *a, int m), (a, m), L_FILES, opening, 7)
SIMPLE(getentropy, (void *p, size_t n), (p, n), L_FILES, disk, 5)

void *mmap64(void *a, size_t n, int prot, int flags, int fd, off64_t at)
{
  REAL(void *, "mmap64", (void *, size_t, int, int, int, off64_t));
  if (fd >= 0 && lie(L_FILES)) { errno = ENOMEM; return MAP_FAILED; }
  return real(a, n, prot, flags, fd, at);
}

/* Sockets ------------------------------------------------------------------------ */

int accept(int fd, struct sockaddr *a, socklen_t *n)
{
  static const int why[] = { EMFILE, ENFILE, ECONNABORTED, EINTR, ENOBUFS, ENOMEM, EPERM, EAGAIN };
  int how = lie(L_SOCKETS);
  REAL(int, "accept", (int, struct sockaddr *, socklen_t *));
  return how ? pick_error(how, why, 8) : real(fd, a, n);
}

int poll(struct pollfd *p, nfds_t n, int ms)
{
  int how = lie(L_SOCKETS);
  REAL(int, "poll", (struct pollfd *, nfds_t, int));
  if (how % 3 == 1) { errno = EINTR; return -1; }
  if (how % 3 == 2 && n) { nfds_t i; int r = real(p, n, ms); for (i = 0; r >= 0 && i < n; i++) if (p[i].fd >= 0 && !p[i].revents) { p[i].revents = p[i].events; r++; } return r; }
  return real(p, n, how ? 0 : ms);
}

SIMPLE(setsockopt, (int a, int b, int c, const void *d, socklen_t e), (a, b, c, d, e), L_SOCKETS, lines, 8)

/* Threads and time ----------------------------------------------------------------- */

int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
  REAL(int, "pthread_create", (pthread_t *, const pthread_attr_t *, void *(*)(void *), void *));
  return lie(L_THREADS) ? EAGAIN : real(t, a, fn, arg);
}

/* Waking without a reason is allowed. */
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
  static int (*real)(pthread_cond_t *, pthread_mutex_t *);
  if (!real) *(void **)&real = dlvsym(RTLD_NEXT, "pthread_cond_wait", "GLIBC_2.3.2");      /* dlsym finds an older one that does not fit */
  if (!real) *(void **)&real = next("pthread_cond_wait");
  if (lie(L_THREADS)) { (void)pthread_mutex_unlock(m); (void)sched_yield(); (void)pthread_mutex_lock(m); return 0; }
  return real(c, m);
}

/* The clock on the wall is set, forwards and backwards. The other one is not: POSIX promises that. */
int clock_gettime(clockid_t id, struct timespec *t)
{
  int r;
  REAL(int, "clock_gettime", (clockid_t, struct timespec *));
  r = real(id, t);
  if (r == 0 && id == CLOCK_REALTIME && (now->kinds & L_CLOCK)) t->tv_sec += now->clock_sec;
  return r;
}

time_t time(time_t *out)
{
  struct timespec t;
  (void)clock_gettime(CLOCK_REALTIME, &t);
  if (out) *out = t.tv_sec;
  return t.tv_sec;
}
