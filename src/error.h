/* SPDX-License-Identifier: GPL-2.0-only */
/* Error codes. Every call that can fail returns one, and every caller checks. */
#ifndef MUD_ERROR_H
#define MUD_ERROR_H

#include <stddef.h>
#include <stdint.h>

/* 64-bit values are printed by casting to unsigned long (DESIGN.md, section 3). */
typedef char long_is_64_bits[sizeof(long) == 8 ? 1 : -1];

typedef enum err {
  ERR_OK = 0,
  ERR_NOMEM,       /* an allocation failed or an area reached its limit */
  ERR_LIMIT,       /* a configured limit was reached */
  ERR_ARG,         /* a bad argument from a client, script or file */
  ERR_NOT_FOUND,   /* no such thing, or no longer */
  ERR_EXISTS,      /* the name or ID is taken */
  ERR_BLOCKED,     /* something is in the way */
  ERR_FULL,        /* a container, queue or table is full */
  ERR_DEPTH,       /* nested too deep, or inside itself */
  ERR_DENIED,      /* not allowed */
  ERR_BUSY,        /* try again later */
  ERR_IO,          /* a system call failed */
  ERR_DB,          /* the database refused */
  ERR_CORRUPT,     /* stored data does not make sense */
  ERR_SCRIPT,      /* a script failed; details are in the script log */
  ERR_TIMEOUT,
  ERR_CLOSED,
  ERR_COUNT
} err;

const char *err_text(err e);

/* For the core's own mistakes only, never for input. */
#ifdef BUILD_DEBUG
void assert_failed(const char *what, const char *file, int line);
#define ASSERT(x) ((x) ? (void)0 : assert_failed(#x, __FILE__, __LINE__))
#else
#define ASSERT(x) ((void)0)
#endif

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define UL(x) ((unsigned long)(x))

/* Those of <stdint.h> are long long on macOS, which C90 does not have. */
#define U64_MAX (~(uint64_t)0)
#define I64_MAX ((int64_t)(U64_MAX >> 1))
#define I64_MIN (-I64_MAX - 1)

#endif
