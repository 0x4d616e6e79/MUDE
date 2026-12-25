/* SPDX-License-Identifier: GPL-2.0-only */
#define _DARWIN_C_SOURCE   /* macOS hides pthread_cond_timedwait_relative_np from strict POSIX */
#include "platform_thread.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <time.h>

#include "fault.h"

typedef struct start_args { thread_fn fn; void *arg; } start_args;

static void *trampoline(void *p)
{
  start_args a = *(start_args *)p;
  free(p);
  a.fn(a.arg);
  return NULL;
}

err thread_start(thread *t, thread_fn fn, void *arg)
{
  start_args *a;
  sigset_t all, old;
  int rc;
  t->started = 0;
  if (fault_hit(FAULT_THREAD)) return ERR_IO;
  a = malloc(sizeof *a);
  if (!a) return ERR_NOMEM;
  a->fn = fn;
  a->arg = arg;
  /* Signals are handled on the main thread only. */
  sigfillset(&all);
  if (pthread_sigmask(SIG_SETMASK, &all, &old) != 0) { free(a); return ERR_IO; }
  rc = pthread_create(&t->id, NULL, trampoline, a);
  (void)pthread_sigmask(SIG_SETMASK, &old, NULL);
  if (rc != 0) { free(a); return ERR_IO; }
  t->started = 1;
  return ERR_OK;
}

void thread_join(thread *t)
{
  if (!t->started) return;
  (void)pthread_join(t->id, NULL);
  t->started = 0;
}

err mutex_init(mutex *m)
{
  if (fault_hit(FAULT_THREAD)) return ERR_IO;
  return pthread_mutex_init(&m->m, NULL) == 0 ? ERR_OK : ERR_IO;
}
void mutex_free(mutex *m) { (void)pthread_mutex_destroy(&m->m); }
void mutex_lock(mutex *m) { (void)pthread_mutex_lock(&m->m); }
void mutex_unlock(mutex *m) { (void)pthread_mutex_unlock(&m->m); }

/* Waits go by the monotonic clock, or setting the time would end or prolong
 * them. macOS cannot be told to use it, but has a wait without any clock. */
err cond_init(cond *c)
{
#ifdef __APPLE__
  if (fault_hit(FAULT_THREAD)) return ERR_IO;
  return pthread_cond_init(&c->c, NULL) == 0 ? ERR_OK : ERR_IO;
#else
  pthread_condattr_t a;
  int rc;
  if (fault_hit(FAULT_THREAD) || pthread_condattr_init(&a) != 0) return ERR_IO;
  rc = pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
  if (rc == 0) rc = pthread_cond_init(&c->c, &a);
  (void)pthread_condattr_destroy(&a);
  return rc == 0 ? ERR_OK : ERR_IO;
#endif
}
void cond_free(cond *c) { (void)pthread_cond_destroy(&c->c); }
void cond_wait(cond *c, mutex *m) { (void)pthread_cond_wait(&c->c, &m->m); }

int cond_wait_ms(cond *c, mutex *m, unsigned ms)
{
  struct timespec ts;
#ifdef __APPLE__
  ts.tv_sec = (time_t)(ms / 1000u);
  ts.tv_nsec = (long)(ms % 1000u) * 1000000l;
  return pthread_cond_timedwait_relative_np(&c->c, &m->m, &ts) != ETIMEDOUT;
#else
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  ts.tv_sec += (time_t)(ms / 1000u);
  ts.tv_nsec += (long)(ms % 1000u) * 1000000l;
  if (ts.tv_nsec >= 1000000000l) { ts.tv_nsec -= 1000000000l; ts.tv_sec++; }
  return pthread_cond_timedwait(&c->c, &m->m, &ts) != ETIMEDOUT;
#endif
}

void cond_signal(cond *c) { (void)pthread_cond_signal(&c->c); }
void cond_broadcast(cond *c) { (void)pthread_cond_broadcast(&c->c); }

uint64_t atomic_add(volatile uint64_t *p, uint64_t n) { return __sync_add_and_fetch(p, n); }
uint64_t atomic_sub(volatile uint64_t *p, uint64_t n) { return __sync_sub_and_fetch(p, n); }
uint64_t atomic_get(volatile uint64_t *p) { return __sync_add_and_fetch(p, (uint64_t)0); }

void atomic_raise(volatile uint64_t *p, uint64_t n)
{
  uint64_t old = atomic_get(p);
  while (old < n) {
    uint64_t seen = __sync_val_compare_and_swap(p, old, n);
    if (seen == old) return;
    old = seen;
  }
}
