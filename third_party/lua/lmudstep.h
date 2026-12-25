/*
** MUD patch: a budget for work done inside C code, where count hooks never
** fire. See DESIGN.md section 7.3.
**
** The host stores a pointer to a lmud_steps in lua_getextraspace(L). New
** coroutines copy it from the main thread. A NULL pointer means no limit.
**
** Steps are for loops that a script can make as long as it likes: when they
** run out, the script is stopped at once. Work is for single operations that
** are only as long as their operands: every LMUD_LOOK bytes the host looks at
** the clock. That may happen anywhere, so 'look' must not raise an error.
*/

#ifndef lmudstep_h
#define lmudstep_h

#include "lua.h"

typedef struct lmud_steps {
  long left;                          /* steps the current command may use */
  void (*tripped) (lua_State *L);     /* must raise a Lua error */
  size_t work;                        /* bytes since the last look */
  void (*look) (lua_State *L);        /* must set 'work' to 0 */
} lmud_steps;

#define LMUD_LOOK	8388608u

/* longer texts are not numbers, whatever they hold */
#define LMUD_NUMERAL	1000

/* the string table is one block; the host refuses larger ones */
#define LMUD_MAXSTRTB	524288

#define lmud_getsteps(L)	(*(lmud_steps **)lua_getextraspace(L))

#define lmud_charge(L,n) \
  { lmud_steps *ms_ = lmud_getsteps(L); \
    if (ms_ != 0 && (ms_->left -= (long)(n)) < 0) ms_->tripped(L); }

#define lmud_work(L,n) \
  { lmud_steps *ms_ = lmud_getsteps(L); \
    if (ms_ != 0 && (ms_->work += (size_t)(n)) > LMUD_LOOK) ms_->look(L); }

#endif
