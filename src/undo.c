/* SPDX-License-Identifier: GPL-2.0-only */
#include "undo.h"

#include <string.h>

#include "memory.h"

#define BLOCK_BYTES 65536u

struct undo_entry {
  const undo_ops *ops;
  undo_entry *prev;
  size_t size;           /* of header and payload together */
  size_t pad;
};

struct undo_block {
  undo_block *prev, *next;
  size_t used;
  size_t pad;
  char data[1];
};

#define BLOCK_HEAD offsetof(undo_block, data)
#define BLOCK_CAP (BLOCK_BYTES - BLOCK_HEAD)

static undo_block *new_block(void)
{
  undo_block *b = mem_alloc(MEM_UNDO, BLOCK_BYTES);
  if (b) { b->prev = b->next = NULL; b->used = 0; }
  return b;
}

err undo_init(undo *u, void *ctx)
{
  memset(u, 0, sizeof *u);
  u->ctx = ctx;
  u->first = u->last = new_block();
  return u->first ? ERR_OK : ERR_NOMEM;
}

void undo_free(undo *u)
{
  undo_block *b = u->first;
  ASSERT(u->depth == 0 && u->top == NULL);
  while (b) {
    undo_block *next = b->next;
    mem_free(b);
    b = next;
  }
  u->first = u->last = NULL;
}

undo_mark undo_begin(undo *u)
{
  undo_mark m;
  ASSERT(!u->busy);
  m.block = u->last;
  m.used = u->last->used;
  m.top = u->top;
  m.count = u->count;
  m.depth = u->depth++;
  return m;
}

void *undo_push(undo *u, const undo_ops *ops, size_t size)
{
  undo_entry *e;
  size_t need = sizeof *e + ((size + 15u) & ~(size_t)15u);
  ASSERT(u->depth > 0 && !u->busy);
  ASSERT(size <= UNDO_PAYLOAD_MAX);
  if (u->last->used + need > BLOCK_CAP) {
    undo_block *b = u->last->next;   /* a spare kept from before */
    if (!b) {
      b = new_block();
      if (!b) return NULL;
      b->prev = u->last;
      u->last->next = b;
    }
    b->used = 0;
    u->last = b;
  }
  e = (undo_entry *)(void *)(u->last->data + u->last->used);
  u->last->used += need;
  e->ops = ops;
  e->prev = u->top;
  e->size = need;
  u->top = e;
  u->count++;
  memset(e + 1, 0, size);
  return e + 1;
}

/* Keeps one spare block, so that work near a boundary does not thrash. */
static void trim(undo *u)
{
  undo_block *spare = u->last->next, *b;
  if (!spare) return;
  b = spare->next;
  spare->next = NULL;
  while (b) {
    undo_block *next = b->next;
    mem_free(b);
    b = next;
  }
}

void undo_rollback(undo *u, undo_mark m)
{
  ASSERT(u->depth == m.depth + 1 && !u->busy);
  u->busy = 1;
  while (u->top != m.top) {
    undo_entry *e = u->top;
    u->top = e->prev;
    u->count--;
    if (e->ops->rollback) e->ops->rollback(u->ctx, e + 1);
  }
  ASSERT(u->count == m.count);
  u->last = m.block;
  u->last->used = m.used;
  trim(u);
  u->busy = 0;
  u->depth = m.depth;
}

void undo_commit(undo *u, undo_mark m)
{
  undo_block *b;
  ASSERT(u->depth == m.depth + 1 && !u->busy);
  if (m.depth > 0) { u->depth = m.depth; return; }
  u->busy = 1;
  for (b = u->first; b; b = b == u->last ? NULL : b->next) {
    size_t at = 0;
    while (at < b->used) {
      undo_entry *e = (undo_entry *)(void *)(b->data + at);
      at += e->size;
      if (e->ops->commit) e->ops->commit(u->ctx, e + 1);
    }
  }
  u->top = NULL;
  u->count = 0;
  u->last = u->first;
  u->last->used = 0;
  trim(u);
  u->busy = 0;
  u->depth = 0;
}
