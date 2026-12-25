/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * A table of records by 64-bit number. The records carry their own links, so
 * adding and removing never allocates and never fails.
 */
#ifndef MUD_IDMAP_H
#define MUD_IDMAP_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"
#include "memory.h"

typedef struct idnode { uint64_t id; struct idnode *next; } idnode;
typedef struct idmap { idnode **slots; size_t cap, count; mem_area area; } idmap;

err idmap_init(idmap *m, mem_area area);
void idmap_free(idmap *m);                 /* the records are the caller's */
void idmap_add(idmap *m, idnode *n);       /* n->id is set and not in the table */
void idmap_remove(idmap *m, idnode *n);
idnode *idmap_find(const idmap *m, uint64_t id);
/* Walking: start with NULL. Nothing may be added meanwhile; to remove a record,
 * step past it first. */
idnode *idmap_next(const idmap *m, const idnode *after);

/* Records in a two-way list, for things that wait to be saved or tidied. */
typedef struct link { struct link *prev, *next; } link;
void link_init(link *head);
void link_add(link *head, link *l);        /* at the end; nothing if already in a list */
void link_remove(link *l);                 /* fine if in none */
int link_empty(const link *head);
#define LINK_OWNER(type, field, l) ((type *)(void *)((char *)(l) - offsetof(type, field)))

#endif
