/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * A fixed-size queue between threads. Messages are pointers to blocks that
 * the receiver then owns; they hold bytes and IDs, never pointers to the world.
 */
#ifndef MUD_QUEUE_H
#define MUD_QUEUE_H

#include <stddef.h>

#include "error.h"
#include "platform_thread.h"

typedef struct queue {
  mutex lock;
  cond ready;
  void **items;
  size_t cap, head, count;
  int closed;
} queue;

err queue_init(queue *q, size_t cap);
void queue_free(queue *q);                    /* must be empty of owned messages */
err queue_push(queue *q, void *item);         /* never blocks: ERR_FULL, ERR_CLOSED */
void *queue_try_pop(queue *q);                /* NULL when empty */
/* Waits. NULL means closed and empty, or that ms passed (0 waits forever). */
void *queue_pop(queue *q, unsigned ms);
void queue_close(queue *q);                   /* wakes every waiter */
size_t queue_count(queue *q);
int queue_closed(queue *q);

#endif
