/*
** MUD patch: a budget for work done inside C library loops, where count
** hooks never fire. See DESIGN.md section 7.3.
**
** The host stores a pointer to a lmud_steps in lua_getextraspace(L). New
** coroutines copy it from the main thread. A NULL pointer means no limit.
*/

#ifndef lmudstep_h
#define lmudstep_h

#include "lua.h"

typedef struct lmud_steps {
  long left;                          /* steps the current command may use */
  void (*tripped) (lua_State *L);     /* must raise a Lua error */
} lmud_steps;

#define lmud_getsteps(L)	(*(lmud_steps **)lua_getextraspace(L))

#define lmud_charge(L,n) \
  { lmud_steps *ms_ = lmud_getsteps(L); \
    if (ms_ != 0 && (ms_->left -= (long)(n)) < 0) ms_->tripped(L); }

#endif
