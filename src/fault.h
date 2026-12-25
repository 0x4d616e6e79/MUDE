/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Fault injection. A test asks for the Nth allocation, database call, socket
 * call, file call or thread start to fail. Compiled out of release builds.
 */
#ifndef MUD_FAULT_H
#define MUD_FAULT_H

enum {
  FAULT_ALLOC = 1,
  FAULT_DB = 2,
  FAULT_SOCKET = 4,
  FAULT_THREAD = 8,
  FAULT_FILE = 16,
  FAULT_ALL = 31
};

#ifdef BUILD_DEBUG
/* Makes call number nth (from 1) of any kind in the mask fail; 0 turns it off. */
void fault_arm(int kinds, unsigned long nth);
/* After the first failure, keep failing every nth call after it (0 = once). */
void fault_repeat(unsigned long every);
/* No more failures, but what has happened is still counted. */
void fault_stop(void);
unsigned long fault_fired(void);
unsigned long fault_calls(void);
int fault_hit(int kind);
#else
#define fault_hit(kind) 0
#endif

#endif
