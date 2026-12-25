/* SPDX-License-Identifier: GPL-2.0-only */
#include "fault.h"

#ifdef BUILD_DEBUG
static volatile int armed_kinds;
static volatile unsigned long armed_at, calls, fired, repeat_every;

void fault_arm(int kinds, unsigned long nth)
{
  armed_kinds = nth ? kinds : 0;
  armed_at = nth;
  calls = 0;
  fired = 0;
  repeat_every = 0;
}

void fault_stop(void) { (void)__sync_fetch_and_and(&armed_kinds, 0); }   /* helper threads may be running */
void fault_repeat(unsigned long every) { repeat_every = every; }
unsigned long fault_fired(void) { return fired; }
unsigned long fault_calls(void) { return calls; }

int fault_hit(int kind)
{
  unsigned long n, at = armed_at, every = repeat_every;     /* another thread may change them */
  if (!(__sync_fetch_and_add(&armed_kinds, 0) & kind)) return 0;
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
