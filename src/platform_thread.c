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

err cond_init(cond *c)
{
  if (fault_hit(FAULT_THREAD)) return ERR_IO;
  return pthread_cond_init(&c->c, NULL) == 0 ? ERR_OK : ERR_IO;
}
void cond_free(cond *c) { (void)pthread_cond_destroy(&c->c); }
void cond_wait(cond *c, mutex *m) { (void)pthread_cond_wait(&c->c, &m->m); }

int cond_wait_ms(cond *c, mutex *m, unsigned ms)
{
  /* The wall clock is the only one macOS supports here. A clock change can
   * only make a wait shorter or longer, so callers loop on their condition. */
  struct timespec ts;
  if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
  ts.tv_sec += (time_t)(ms / 1000u);
  ts.tv_nsec += (long)(ms % 1000u) * 1000000l;
  if (ts.tv_nsec >= 1000000000l) { ts.tv_nsec -= 1000000000l; ts.tv_sec++; }
  return pthread_cond_timedwait(&c->c, &m->m, &ts) != ETIMEDOUT;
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
