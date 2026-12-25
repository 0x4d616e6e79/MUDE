/* SPDX-License-Identifier: GPL-2.0-only */
#include "random.h"

#include "platform_file.h"

static uint64_t s[4] = { 1, 2, 3, 4 };
static uint64_t hash_seed = (uint64_t)0x51ed270b76f2a3c1ul;

static uint64_t splitmix(uint64_t *x)
{
  uint64_t z = (*x += (uint64_t)0x9e3779b97f4a7c15ul);
  z = (z ^ (z >> 30)) * (uint64_t)0xbf58476d1ce4e5b9ul;
  z = (z ^ (z >> 27)) * (uint64_t)0x94d049bb133111ebul;
  return z ^ (z >> 31);
}

void random_seed(uint64_t seed)
{
  int i;
  for (i = 0; i < 4; i++) s[i] = splitmix(&seed);
}

err random_init(void)
{
  uint64_t raw[2];
  err e = sys_random(raw, sizeof raw);
  if (e != ERR_OK) return e;
  random_seed(raw[0]);
  hash_seed = raw[1];
  return ERR_OK;
}

static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }

uint64_t random_u64(void)   /* xoshiro256** */
{
  uint64_t result = rotl(s[1] * 5, 7) * 9, t = s[1] << 17;
  s[2] ^= s[0];
  s[3] ^= s[1];
  s[1] ^= s[2];
  s[0] ^= s[3];
  s[2] ^= t;
  s[3] = rotl(s[3], 45);
  return result;
}

int64_t random_between(int64_t low, int64_t high)
{
  uint64_t span = (uint64_t)high - (uint64_t)low + 1, limit, r;
  if (high <= low) return low;
  if (span == 0) return (int64_t)random_u64();
  /* Reject the uneven tail, so every number is equally likely. */
  limit = U64_MAX - (U64_MAX % span + 1) % span;
  do r = random_u64(); while (r > limit);
  return (int64_t)((uint64_t)low + r % span);
}

double random_unit(void) { return (double)(random_u64() >> 11) / 9007199254740992.0; }

uint64_t hash_u64(uint64_t v)
{
  uint64_t x = v ^ hash_seed;
  return splitmix(&x);
}

uint64_t hash_bytes(const void *p, size_t n)
{
  const unsigned char *b = p;
  uint64_t h = hash_seed ^ n;
  size_t i;
  for (i = 0; i < n; i++) h = (h ^ b[i]) * (uint64_t)0x100000001b3ul;
  return splitmix(&h);
}
