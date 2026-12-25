/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The undo log. Every change to the world first pushes a record of how to
 * reverse it; if that fails, the change must not happen. Rolling back needs
 * no memory and cannot fail. Work that must wait until a command is final,
 * such as sending text or freeing a deleted copy, goes in the commit half.
 */
#ifndef MUD_UNDO_H
#define MUD_UNDO_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"

/* Neither function may push to the log. Either may be NULL. */
typedef struct undo_ops {
  void (*rollback)(void *ctx, void *payload);
  void (*commit)(void *ctx, void *payload);
} undo_ops;

typedef struct undo_entry undo_entry;
typedef struct undo_block undo_block;

typedef struct undo {
  void *ctx;
  undo_block *first, *last;
  undo_entry *top;
  size_t count;
  unsigned depth;        /* open marks */
  int busy;              /* rolling back or committing */
} undo;

typedef struct undo_mark {
  undo_block *block;
  size_t used;
  undo_entry *top;
  size_t count;
  unsigned depth;
} undo_mark;

#define UNDO_PAYLOAD_MAX 4096

err undo_init(undo *u, void *ctx);
void undo_free(undo *u);
undo_mark undo_begin(undo *u);
/* Returns room for the payload, zeroed, or NULL when there is no memory. */
void *undo_push(undo *u, const undo_ops *ops, size_t size);
/* Reverses everything after the mark and closes it. */
void undo_rollback(undo *u, undo_mark m);
/* Closes the mark. The outermost one makes everything final. */
void undo_commit(undo *u, undo_mark m);

#endif
