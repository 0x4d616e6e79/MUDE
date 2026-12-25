/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What the fuzzer found, on every machine and in every run of the tests: each
 * input in tests/corpus goes through its fuzz target once more, and then the
 * same input with random damage, which is different every time.
 */
#include "test.h"

#include <stdlib.h>

#include "../fuzz/whole.h"
#include "platform_file.h"

typedef int target(const uint8_t *data, size_t n);
target fuzz_admin, fuzz_blob, fuzz_config, fuzz_content, fuzz_layout, fuzz_map, fuzz_markup, fuzz_play, fuzz_proxy, fuzz_script, fuzz_signin, fuzz_telnet;

#define NAMES_MAX 2000
#define BYTES_MAX 65536

typedef struct corpus { char *names[NAMES_MAX]; size_t count; } corpus;

static err note_name(void *ctx, const char *name)
{
  corpus *c = ctx;
  CHECK(c->count < NAMES_MAX);
  c->names[c->count] = malloc(strlen(name) + 1);
  CHECK(c->names[c->count] != NULL);
  strcpy(c->names[c->count++], name);
  return ERR_OK;
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* One to four changes: a bit, a byte, a piece that is lost, doubled or moved. */
static size_t damage(uint8_t *p, size_t n)
{
  static const uint8_t telling[] = { 0, 1, 10, 13, 27, 32, 48, 57, 64, 123, 125, 127, 128, 240, 250, 251, 253, 254, 255 };
  int times;
  for (times = 1 + (int)test_below(4); times > 0; times--) {
    size_t at = n ? (size_t)test_below(n) : 0, len = n ? 1 + (size_t)test_below(n - at < 32 ? n - at : 32) : 0, to;
    switch (test_below(7)) {
      case 0: if (n) p[at] = (uint8_t)(p[at] ^ (1u << test_below(8))); break;
      case 1: if (n) p[at] = (uint8_t)test_below(256); break;
      case 2: if (n) p[at] = telling[test_below(ARRAY_LEN(telling))]; break;
      case 3: memmove(p + at, p + at + len, n - at - len); n -= len; break;
      case 4: if (n + len <= BYTES_MAX) { memmove(p + at + len, p + at, n - at); n += len; } break;
      case 5: if (n) { to = (size_t)test_below(n - len + 1); memmove(p + to, p + at, len); } break;
      default: if (n) n = at; break;
    }
  }
  return n;
}

/* Row i takes file i, and begins again when there are more rows than files. */
static void replay(const char *name, target *fn, size_t files, unsigned damaged)
{
  static corpus c;
  static uint8_t now[BYTES_MAX];
  char dir[80], path[400];
  char *text;
  size_t n, i;
  unsigned k;
  (void)snprintf(dir, sizeof dir, "tests/corpus/%s", name);
  CHECK_OK(dir_each(dir, "", note_name, &c));
  qsort(c.names, c.count, sizeof c.names[0], by_name);
  if (c.count != files) { fprintf(stderr, "  %s has %lu files: say so in test_replay.c\n", dir, UL(c.count)); CHECK(0); }
  (void)snprintf(path, sizeof path, "%s/%s", dir, c.names[test_row() % files]);
  for (i = 0; i < c.count; i++) free(c.names[i]);
  CHECK_OK(file_read_all(path, BYTES_MAX, &text, &n));
  fprintf(stderr, "  %s\n", path);
  if (test_row() < files) (void)fn((const uint8_t *)text, n);
  for (k = 0; k < damaged; k++) {
    uint8_t *exact;
    size_t len;
    memcpy(now, text, n);
    len = damage(now, n);
    exact = malloc(len ? len : 1);                         /* so that a byte beyond is caught */
    CHECK(exact != NULL);
    memcpy(exact, now, len);
    (void)fn(exact, len);
    free(exact);
  }
  free(text);
  whole_end();
}

#define TARGETS \
  TARGET(admin, 82, 1, 6) \
  TARGET(blob, 111, 1, 300) \
  TARGET(config, 109, 1, 40) \
  TARGET(content, 101, 1, 4) \
  TARGET(layout, 21, 10, 3) \
  TARGET(map, 2, 20, 8) \
  TARGET(markup, 330, 1, 100) \
  TARGET(play, 8, 10, 8) \
  TARGET(proxy, 29, 1, 1000) \
  TARGET(script, 139, 2, 2) \
  TARGET(signin, 20, 5, 20) \
  TARGET(telnet, 190, 1, 200)

#define TARGET(name, files, times, damaged) static void t_##name(void) { replay(#name, fuzz_##name, files, damaged); }
TARGETS
#undef TARGET

const test_case suite_replay[] = {
#define TARGET(name, files, times, damaged) { #name, t_##name, T_ROWS((files) * (times)) },
  TARGETS
#undef TARGET
  { NULL, NULL, 0 }
};
