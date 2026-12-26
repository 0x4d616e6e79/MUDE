/* SPDX-License-Identifier: GPL-2.0-only */
/* Map files. Bytes that are hardly ever good Lua would test only the parser,
 * so half of the inputs are the values of a map that is written around them. */
#include "whole.h"

#include <stdlib.h>

#include "platform_time.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

static void quoted(buffer *out, const uint8_t *p, size_t n)
{
  size_t i;
  buf_add_c(out, '"');
  for (i = 0; i < n; i++) buf_addf(out, "\\%03u", (unsigned)p[i]);
  buf_add_c(out, '"');
}

static void put_number(buffer *out, const char *key, const uint8_t *p)
{
  /* Around 0, and at the ends of the world and of an integer. */
  static const char *const base[] = { "0", "32767", "-32768", "2147483647", "-2147483648", "1.5", "nil", "'7'" };
  unsigned k = p[0] < 160 ? 0 : p[0] % 8;                 /* most are sound, or no map ever would be */
  buf_addf(out, "%s = %s%s%u, ", key, base[k], k == 6 ? " or " : " + ", (unsigned)p[1]);
}

/* Most locations are in the legend: floor, wall, nothing, or the symbol of the input. */
static void put_row(buffer *out, const uint8_t *p, size_t n, const uint8_t *symbol, size_t len)
{
  size_t i;
  buf_add_z(out, "table.concat{ ''");
  for (i = 0; i < n; i++) {
    buf_add_z(out, ", ");
    if (p[i] >= 250) quoted(out, p + i, 1);
    else if (p[i] % 4 == 3) quoted(out, symbol, len);
    else buf_add_z(out, p[i] % 4 == 0 ? "'.'" : p[i] % 4 == 1 ? "'#'" : "' '");
  }
  buf_add_z(out, " }");
}

static void write_map(buffer *out, const uint8_t *p, size_t n)
{
  static const char *const things[] = { "floor", "coin", "bag", "purse", "nothing" };
  const uint8_t *symbol = p + 7;
  size_t rows, i, len = 1 + p[6] / 4u % 4u;
  buf_add_z(out, "map { origin = { ");
  put_number(out, "x", p);
  put_number(out, "y", p + 2);
  put_number(out, "z", p + 4);
  buf_addf(out, "}, %s legend = { ['.'] = 'floor', ['#'] = { 'floor', 'coin' }, [", p[6] % 4 ? "" : "region = 'floor',");
  quoted(out, symbol, len);
  buf_addf(out, "] = { 'floor', { '%s', count = %d } } }, rows = { ", things[p[11] % 5], (int)(p[12] % 32) - 4);
  p += 13;
  n -= 13;
  for (rows = 0; n > 0 && rows < 40; rows++) {
    for (i = 0; i < n && p[i] != '\n'; i++) { }
    put_row(out, p, i, symbol, len);
    buf_add_z(out, ", ");
    if (i < n) i++;
    p += i;
    n -= i;
  }
  buf_add_z(out, "} }");
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  static whole w;
  static game files;                                      /* only its directories */
  static unsigned turn;
  buffer text, report;
  char why[200];
  int import;
  /* A new world now and then: every map adds its things, mostly to the same few places. */
  if (!w.g.v || turn % 400 == 0) {
    whole_new(&w, 0);
    /* From here on it reads its maps from the directory of the test. */
    bag_content(&files);
    strcpy(server_admin(w.g.v)->cfg->base_dir, files.cfg.base_dir);
    buf_init(&report, MEM_GENERAL, 0);
    CHECK_OK(script_load(server_admin(w.g.v)->scripts, NULL, 1, &report));
    buf_free(&report);
  }
  if (n < 1 || n > 4000) return -1;
  buf_init(&text, MEM_GENERAL, 0);
  buf_init(&report, MEM_GENERAL, 0);
  if (data[0] % 2 && n >= 14) write_map(&text, data + 1, n - 1); else buf_add(&text, (const char *)data + 1, n - 1);
  buf_add_c(&text, 0);
  write_file(&files, "maps/f.lua", text.data);
  for (import = 0; import < 2; import++) {
    err e = script_map(server_admin(w.g.v)->scripts, "f", import, NULL, &report);
    if (e == ERR_OK && report.len == 0) abort();
  }
  /* Looking at every copy takes far longer than an import. Maps stay loaded for
   * ten inputs, so none escapes. */
  if (++turn % 8 == 0 && !world_check(server_world(w.g.v), why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); abort(); }
  /* Maps have to leave memory soon, which happens only when no batch is on its way. */
  time_test_advance_ms(30000);
  settle(&w.g);
  server_round(w.g.v, 0);
  buf_free(&text);
  buf_free(&report);
  return 0;
}
