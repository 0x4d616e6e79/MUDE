/* SPDX-License-Identifier: GPL-2.0-only */
#include "idmap.h"

#include <string.h>

#include "random.h"

err idmap_init(idmap *m, mem_area area)
{
  m->area = area;
  m->count = 0;
  m->cap = 64;
  m->slots = mem_zalloc(area, m->cap * sizeof *m->slots);
  return m->slots ? ERR_OK : ERR_NOMEM;
}

void idmap_free(idmap *m) { mem_free(m->slots); m->slots = NULL; m->cap = m->count = 0; }

static size_t slot(const idmap *m, uint64_t id) { return (size_t)(hash_u64(id) & (m->cap - 1)); }

/* A table that cannot grow still works; it is only slower. */
static void grow(idmap *m)
{
  idmap bigger = *m;
  size_t i;
  bigger.cap = m->cap * 2;
  bigger.slots = mem_zalloc(m->area, bigger.cap * sizeof *bigger.slots);
  if (!bigger.slots) return;
  for (i = 0; i < m->cap; i++) {
    idnode *n = m->slots[i];
    while (n) {
      idnode *next = n->next;
      size_t s = slot(&bigger, n->id);
      n->next = bigger.slots[s];
      bigger.slots[s] = n;
      n = next;
    }
  }
  mem_free(m->slots);
  *m = bigger;
}

void idmap_add(idmap *m, idnode *n)
{
  size_t s;
  if (m->count >= m->cap) grow(m);
  s = slot(m, n->id);
  n->next = m->slots[s];
  m->slots[s] = n;
  m->count++;
}

void idmap_remove(idmap *m, idnode *n)
{
  idnode **at = &m->slots[slot(m, n->id)];
  while (*at && *at != n) at = &(*at)->next;
  ASSERT(*at == n);
  if (*at) { *at = n->next; n->next = NULL; m->count--; }
}

idnode *idmap_find(const idmap *m, uint64_t id)
{
  idnode *n;
  if (!m->slots) return NULL;
  for (n = m->slots[slot(m, id)]; n; n = n->next) if (n->id == id) return n;
  return NULL;
}

idnode *idmap_next(const idmap *m, const idnode *after)
{
  size_t s = 0;
  if (!m->slots) return NULL;
  if (after) {
    if (after->next) return after->next;
    s = slot(m, after->id) + 1;
  }
  for (; s < m->cap; s++) if (m->slots[s]) return m->slots[s];
  return NULL;
}

void link_init(link *head) { head->prev = head->next = head; }

void link_add(link *head, link *l)
{
  if (l->next) return;
  l->prev = head->prev;
  l->next = head;
  head->prev->next = l;
  head->prev = l;
}

void link_remove(link *l)
{
  if (!l->next) return;
  l->prev->next = l->next;
  l->next->prev = l->prev;
  l->prev = l->next = NULL;
}

int link_empty(const link *head) { return head->next == head; }
