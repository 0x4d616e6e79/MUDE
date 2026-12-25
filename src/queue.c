/* SPDX-License-Identifier: GPL-2.0-only */
#include "queue.h"

#include <string.h>

#include "memory.h"
#include "platform_time.h"

err queue_init(queue *q, size_t cap)
{
  err e;
  memset(q, 0, sizeof *q);
  q->items = mem_alloc(MEM_GENERAL, cap * sizeof *q->items);
  if (!q->items) return ERR_NOMEM;
  if ((e = mutex_init(&q->lock)) != ERR_OK) { mem_free(q->items); q->items = NULL; return e; }
  if ((e = cond_init(&q->ready)) != ERR_OK) {
    mutex_free(&q->lock);
    mem_free(q->items);
    q->items = NULL;
    return e;
  }
  q->cap = cap;
  return ERR_OK;
}

void queue_free(queue *q)
{
  if (!q->items) return;
  cond_free(&q->ready);
  mutex_free(&q->lock);
  mem_free(q->items);
  q->items = NULL;
}

err queue_push(queue *q, void *item)
{
  err e = ERR_OK;
  mutex_lock(&q->lock);
  if (q->closed) e = ERR_CLOSED;
  else if (q->count == q->cap) e = ERR_FULL;
  else {
    q->items[(q->head + q->count) % q->cap] = item;
    q->count++;
    cond_signal(&q->ready);
  }
  mutex_unlock(&q->lock);
  return e;
}

static void *take(queue *q)
{
  void *item;
  if (q->count == 0) return NULL;
  item = q->items[q->head];
  q->head = (q->head + 1) % q->cap;
  q->count--;
  return item;
}

void *queue_try_pop(queue *q)
{
  void *item;
  mutex_lock(&q->lock);
  item = take(q);
  mutex_unlock(&q->lock);
  return item;
}

void *queue_pop(queue *q, unsigned ms)
{
  void *item;
  uint64_t end = ms ? time_mono_ms() + ms : 0, now;
  mutex_lock(&q->lock);
  while (q->count == 0 && !q->closed) {
    if (ms == 0) { cond_wait(&q->ready, &q->lock); continue; }
    now = time_mono_ms();
    if (now >= end) break;
    (void)cond_wait_ms(&q->ready, &q->lock, (unsigned)(end - now));
  }
  item = take(q);
  mutex_unlock(&q->lock);
  return item;
}

void queue_close(queue *q)
{
  mutex_lock(&q->lock);
  q->closed = 1;
  cond_broadcast(&q->ready);
  mutex_unlock(&q->lock);
}

size_t queue_count(queue *q)
{
  size_t n;
  mutex_lock(&q->lock);
  n = q->count;
  mutex_unlock(&q->lock);
  return n;
}

int queue_closed(queue *q)
{
  int c;
  mutex_lock(&q->lock);
  c = q->closed;
  mutex_unlock(&q->lock);
  return c;
}
