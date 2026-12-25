/* SPDX-License-Identifier: GPL-2.0-only */
#include "fault.h"

#ifdef BUILD_DEBUG
/* The test arms, and helper threads may be running. */
static volatile unsigned long armed_kinds, armed_at, calls, fired, repeat_every;

#define GET(x) __sync_fetch_and_add(&(x), 0ul)
#define SET(x, to) ((void)__sync_lock_test_and_set(&(x), (to)))

void fault_arm(int kinds, unsigned long nth)
{
  SET(armed_kinds, 0ul);
  SET(armed_at, nth);
  SET(calls, 0ul);
  SET(fired, 0ul);
  SET(repeat_every, 0ul);
  if (nth) SET(armed_kinds, (unsigned long)kinds);         /* last, when the rest is right */
}

void fault_stop(void) { SET(armed_kinds, 0ul); }
void fault_repeat(unsigned long every) { SET(repeat_every, every); }
unsigned long fault_fired(void) { return GET(fired); }
unsigned long fault_calls(void) { return GET(calls); }

int fault_hit(int kind)
{
  unsigned long n, at, every;
  if (!(GET(armed_kinds) & (unsigned long)kind)) return 0;
  at = GET(armed_at);
  every = GET(repeat_every);
  n = __sync_add_and_fetch(&calls, 1ul);
  if (n == at || (every && n > at && (n - at) % every == 0)) {
    (void)__sync_add_and_fetch(&fired, 1ul);
    return 1;
  }
  return 0;
}
#else
typedef int fault_not_built;
#endif
