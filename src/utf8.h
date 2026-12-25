/* SPDX-License-Identifier: GPL-2.0-only */
/* UTF-8 and how wide text looks on a terminal. */
#ifndef MUD_UTF8_H
#define MUD_UTF8_H

#include <stddef.h>
#include <stdint.h>

#define UTF8_BAD 0xfffdu

/* Reads one character. Returns the bytes used, at least 1 while n > 0. A bad
 * byte gives UTF8_BAD and uses one byte. *valid may be NULL. */
size_t utf8_next(const char *p, size_t n, uint32_t *cp, int *valid);
size_t utf8_put(uint32_t cp, char out[4]);
int utf8_valid(const char *p, size_t n);
/* 0 for combining marks, 2 for wide characters, 1 otherwise. */
unsigned utf8_width(uint32_t cp);

#endif
