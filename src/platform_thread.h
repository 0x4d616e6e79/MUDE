/* SPDX-License-Identifier: GPL-2.0-only */
/* Threads, locks and atomic counters. */
#ifndef MUD_PLATFORM_THREAD_H
#define MUD_PLATFORM_THREAD_H

#include <pthread.h>
#include <stdint.h>

#include "error.h"

typedef struct thread { pthread_t id; int started; } thread;
typedef struct mutex { pthread_mutex_t m; } mutex;
typedef struct cond { pthread_cond_t c; } cond;

typedef void (*thread_fn)(void *arg);

err thread_start(thread *t, thread_fn fn, void *arg);
void thread_join(thread *t);   /* does nothing if it never started */

err mutex_init(mutex *m);
void mutex_free(mutex *m);
void mutex_lock(mutex *m);
void mutex_unlock(mutex *m);

err cond_init(cond *c);
void cond_free(cond *c);
void cond_wait(cond *c, mutex *m);
/* Returns 0 when it timed out. */
int cond_wait_ms(cond *c, mutex *m, unsigned ms);
void cond_signal(cond *c);
void cond_broadcast(cond *c);

uint64_t atomic_add(volatile uint64_t *p, uint64_t n);   /* returns the new value */
uint64_t atomic_sub(volatile uint64_t *p, uint64_t n);
uint64_t atomic_get(volatile uint64_t *p);
void atomic_raise(volatile uint64_t *p, uint64_t n);       /* to n, unless it is higher */

#endif
