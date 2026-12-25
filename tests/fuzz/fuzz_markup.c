/* SPDX-License-Identifier: GPL-2.0-only */
/* Any text, on any terminal, in every layout. */
#include <string.h>

#include "error.h"
#include "output.h"
#include "textfmt.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  static const int32_t depths[] = { 0, 16, 256, 16777216 };
  term_caps caps;
  buffer a, b;
  const char *p;
  if (n < 3) return 0;
  caps_default(&caps);
  caps.colors = depths[data[0] & 3];
  caps.utf8 = (data[0] & 4) != 0;
  caps.reader = (data[0] & 8) != 0;
  caps.width = (uint16_t)(40 + data[1] % 211);
  p = (const char *)data + 3;
  n -= 3;
  buf_init(&a, MEM_GENERAL, 1u << 22);
  buf_init(&b, MEM_GENERAL, 1u << 22);
  (void)out_render_wrapped(&a, &caps, p, n, 0);
  buf_clear(&a);
  text_wrap(&a, p, n, data[2] % 60u, data[1] % 20u);
  ASSERT(buf_err(&a) != ERR_OK || a.len <= n * 60 + 100);
  out_render(&b, &caps, a.data, a.len);
  buf_clear(&a);
  text_strip(&a, p, n);
  buf_clear(&b);
  text_escape(&b, a.data, a.len);
  buf_clear(&a);
  text_strip(&a, b.data, b.len);
  buf_clear(&a);
  text_pad(&a, p, n, data[2], ALIGN_CENTER);
  buf_clear(&a);
  text_cut(&a, p, n, data[2]);
  ASSERT(buf_err(&a) != ERR_OK || text_width(a.data, a.len) <= data[2]);
  buf_free(&a);
  buf_free(&b);
  return 0;
}
