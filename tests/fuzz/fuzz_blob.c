/* SPDX-License-Identifier: GPL-2.0-only */
/* Stored containers and chunks. The checksum is made to fit, or nothing after
 * it would ever be tested. */
#include <stdlib.h>
#include <string.h>

#include "blob.h"
#include "codec.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static uint64_t sum;

static err on_ref(void *ctx, unsigned loc, const stored_ref *r)
{
  (void)ctx;
  if (loc >= CHUNK_LOCATIONS || r->id == 0 || r->count == 0) abort();
  sum += r->id + (r->mods ? r->mods->count : 0);
  return ERR_OK;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
  static uint32_t terrain[CHUNK_LOCATIONS], region[CHUNK_LOCATIONS];
  char *copy;
  uint32_t crc, i;
  uint64_t left;
  err e;
  if (size < 12) return 0;
  copy = malloc(size);                                    /* exactly as long, so that every byte beyond is caught */
  if (!copy) return 0;
  memcpy(copy, data, size);
  crc = crc32_of(copy + 12, size - 12);
  for (i = 0; i < 4; i++) copy[8 + i] = (char)(unsigned char)(crc >> (8 * i));
  e = blob_get_container(copy, size, 1000, &left, on_ref, NULL);
  if (e != ERR_OK && e != ERR_CORRUPT && e != ERR_NOMEM) abort();
  e = blob_get_chunk(copy, size, 0, 0, 0, terrain, region, on_ref, NULL);
  if (e != ERR_OK && e != ERR_CORRUPT && e != ERR_NOMEM) abort();
  free(copy);
  return 0;
}
