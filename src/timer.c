/* SPDX-License-Identifier: GPL-2.0-only */
/* Timers wait in a pairing heap whose links are inside the references, so
 * setting one, and undoing that, needs no memory. */
#include "world.h"

static int sooner(const ref *a, const ref *b)
{
  return a->due_ms != b->due_ms ? a->due_ms < b->due_ms : a->by_id.id < b->by_id.id;
}

static ref *meld(ref *a, ref *b)
{
  if (!a) return b;
  if (!b) return a;
  if (sooner(b, a)) { ref *t = a; a = b; b = t; }
  b->heap_prev = a;
  b->heap_next = a->heap_child;
  if (a->heap_child) a->heap_child->heap_prev = b;
  a->heap_child = b;
  return a;
}

/* Joins a list of siblings into one heap: in pairs, then from the last back. */
static ref *join(ref *first)
{
  ref *pairs = NULL, *all = NULL;
  while (first) {
    ref *a = first, *b = a->heap_next;
    first = b ? b->heap_next : NULL;
    a->heap_next = a->heap_prev = NULL;
    if (b) b->heap_next = b->heap_prev = NULL;
    a = meld(a, b);
    a->heap_next = pairs;
    pairs = a;
  }
  while (pairs) {
    ref *next = pairs->heap_next;
    pairs->heap_next = NULL;
    all = meld(all, pairs);
    pairs = next;
  }
  return all;
}

void timer_add(world *w, ref *r)
{
  ASSERT(!r->in_heap && r->due_ms != 0);
  r->heap_child = r->heap_next = r->heap_prev = NULL;
  r->in_heap = 1;
  w->timers = meld(w->timers, r);
}

void timer_remove(world *w, ref *r)
{
  ref *children = r->heap_child;
  ASSERT(r->in_heap);
  if (w->timers == r) w->timers = join(children);
  else {
    if (r->heap_prev->heap_child == r) r->heap_prev->heap_child = r->heap_next;
    else r->heap_prev->heap_next = r->heap_next;
    if (r->heap_next) r->heap_next->heap_prev = r->heap_prev;
    w->timers = meld(w->timers, join(children));
  }
  r->heap_child = r->heap_next = r->heap_prev = NULL;
  r->in_heap = 0;
}

ref *timer_first(const world *w) { return w->timers; }
