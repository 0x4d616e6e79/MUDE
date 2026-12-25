/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Encoded blobs for the database: a format number, a checksum, the key names
 * the blob uses, then a body. Reading treats every byte as untrusted: a read
 * past the end sets bad and returns zeros from then on.
 */
#ifndef MUD_CODEC_H
#define MUD_CODEC_H

#include "buffer.h"
#include "value.h"

typedef struct enc {
  buffer body;
  str **names;           /* the names used, in order of first use */
  uint32_t *slots;       /* hash table of name numbers plus one */
  uint32_t name_count, name_cap, slot_count;
} enc;

void enc_init(enc *e);
void enc_free(enc *e);
void enc_name(enc *e, str *name);             /* a short number in the body */
void enc_value(enc *e, const value *v);
void enc_table(enc *e, const vtable *t);      /* NULL is written as empty */
/* The finished blob is added to out. */
err enc_finish(enc *e, uint16_t kind, buffer *out);

typedef struct dec {
  const unsigned char *p, *end;
  int bad;
  str **names;
  uint32_t name_count;
  unsigned depth_max;
} dec;

/* Checks the format, kind and checksum and reads the names. */
err dec_init(dec *d, const void *data, size_t n, uint16_t kind, unsigned depth_max);
void dec_free(dec *d);
unsigned dec_u8(dec *d);
unsigned dec_u16(dec *d);
uint32_t dec_u32(dec *d);
uint64_t dec_u64(dec *d);
size_t dec_left(const dec *d);
str *dec_name(dec *d);                        /* counted by d, not the caller; NULL if bad */
err dec_value(dec *d, value *out);
err dec_table(dec *d, vtable **out);          /* NULL when empty */

uint32_t crc32_of(const void *p, size_t n);

#endif
