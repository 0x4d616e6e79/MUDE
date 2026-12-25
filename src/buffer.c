/* SPDX-License-Identifier: GPL-2.0-only */
#include "buffer.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void buf_init(buffer *b, mem_area area, size_t max)
{
  memset(b, 0, sizeof *b);
  b->area = area;
  b->max = max;
}

void buf_free(buffer *b)
{
  mem_free(b->data);
  b->data = NULL;
  b->len = b->cap = 0;
}

void buf_clear(buffer *b)
{
  b->len = 0;
  b->failed = ERR_OK;
}

err buf_err(const buffer *b) { return b->failed; }

static int grow(buffer *b, size_t n)
{
  size_t need, cap;
  char *p;
  if (b->failed != ERR_OK) return 0;
  if (n > SIZE_MAX / 4 || b->len > SIZE_MAX / 4) { b->failed = ERR_LIMIT; return 0; }
  need = b->len + n;
  if (b->max && need > b->max) { b->failed = ERR_LIMIT; return 0; }
  if (need <= b->cap) return 1;
  cap = b->cap ? b->cap * 2 : 64;
  while (cap < need) cap *= 2;
  if (b->max && cap > b->max) cap = b->max;
  p = mem_resize(b->area, b->data, cap);
  if (!p) { b->failed = ERR_NOMEM; return 0; }
  b->data = p;
  b->cap = cap;
  return 1;
}

char *buf_space(buffer *b, size_t n) { return grow(b, n) && b->data ? b->data + b->len : NULL; }

void buf_add(buffer *b, const char *p, size_t n)
{
  if (n == 0 || !grow(b, n)) return;
  memcpy(b->data + b->len, p, n);
  b->len += n;
}

void buf_add_c(buffer *b, char c) { buf_add(b, &c, 1); }
void buf_add_z(buffer *b, const char *z) { buf_add(b, z, strlen(z)); }

void buf_add_repeat(buffer *b, char c, size_t n)
{
  if (n == 0 || !grow(b, n)) return;
  memset(b->data + b->len, c, n);
  b->len += n;
}

void buf_addf(buffer *b, const char *fmt, ...)
{
  char tmp[1024];
  va_list ap;
  int n;
  va_start(ap, fmt);
  n = vsnprintf(tmp, sizeof tmp, fmt, ap);
  va_end(ap);
  if (n < 0) { b->failed = ERR_ARG; return; }
  buf_add(b, tmp, (size_t)n < sizeof tmp ? (size_t)n : sizeof tmp - 1);
}

void buf_add_ul(buffer *b, uint64_t v)
{
  char tmp[24];
  (void)snprintf(tmp, sizeof tmp, "%lu", UL(v));
  buf_add_z(b, tmp);
}

void buf_drop_front(buffer *b, size_t n)
{
  if (n >= b->len) { b->len = 0; return; }
  if (n == 0) return;
  memmove(b->data, b->data + n, b->len - n);
  b->len -= n;
}

void buf_truncate(buffer *b, size_t len) { if (len < b->len) b->len = len; }

void buf_add_u8(buffer *b, unsigned v) { buf_add_c(b, (char)(unsigned char)v); }

static void add_le(buffer *b, uint64_t v, unsigned bytes)
{
  char tmp[8];
  unsigned i;
  for (i = 0; i < bytes; i++) tmp[i] = (char)(unsigned char)(v >> (8 * i));
  buf_add(b, tmp, bytes);
}

void buf_add_u16(buffer *b, unsigned v) { add_le(b, v, 2); }
void buf_add_u32(buffer *b, uint32_t v) { add_le(b, v, 4); }
void buf_add_u64(buffer *b, uint64_t v) { add_le(b, v, 8); }
