/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * A growable run of bytes. Errors stick: after one failure every further add
 * does nothing, so a caller may add many things and check buf_err once.
 */
#ifndef MUD_BUFFER_H
#define MUD_BUFFER_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"
#include "memory.h"

typedef struct buffer {
  char *data;
  size_t len;
  size_t cap;
  size_t max;        /* 0 = no limit of its own */
  mem_area area;
  err failed;
} buffer;

void buf_init(buffer *b, mem_area area, size_t max);
void buf_free(buffer *b);
void buf_clear(buffer *b);                    /* keeps the memory, clears the error */
err buf_err(const buffer *b);
char *buf_space(buffer *b, size_t n);         /* room for n more bytes, or NULL */
void buf_add(buffer *b, const char *p, size_t n);
void buf_add_c(buffer *b, char c);
void buf_add_z(buffer *b, const char *z);     /* for literals */
void buf_add_repeat(buffer *b, char c, size_t n);
void buf_addf(buffer *b, const char *fmt, ...);   /* at most 1023 bytes */
void buf_add_ul(buffer *b, uint64_t v);
void buf_drop_front(buffer *b, size_t n);
void buf_truncate(buffer *b, size_t len);

/* Little-endian integers, whatever the machine. */
void buf_add_u8(buffer *b, unsigned v);
void buf_add_u16(buffer *b, unsigned v);
void buf_add_u32(buffer *b, uint32_t v);
void buf_add_u64(buffer *b, uint64_t v);

#endif
