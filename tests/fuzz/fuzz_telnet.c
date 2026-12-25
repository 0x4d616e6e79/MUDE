/* SPDX-License-Identifier: GPL-2.0-only */
/* Telnet, line input and drawing, in every combination a client can cause. */
#include <stdlib.h>
#include <string.h>

#include "error.h"
#include "markup.h"
#include "telnet.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  telnet t;
  line_editor l;
  char sub[64], line[80];
  buffer reply, out, safe;
  size_t i;
  telnet_init(&t, sub, sizeof sub);
  line_init(&l, line, sizeof line);
  buf_init(&reply, MEM_GENERAL, 1u << 20);
  buf_init(&out, MEM_GENERAL, 1u << 20);
  buf_init(&safe, MEM_GENERAL, 1u << 20);
  for (i = 0; i < n; i++) {
    line_event e = line_feed(&l, telnet_feed(&t, data[i], &reply));
    ASSERT(l.len <= sizeof line && t.sub_len <= sizeof sub);
    if (e == LINE_READY) {
      size_t k;
      for (k = 0; k < l.len; k++) ASSERT(line[k] >= 0x20 && line[k] < 0x7f);
      buf_clear(&safe);
      text_escape(&safe, line, l.len);
      buf_clear(&out);
      (void)out_render_wrapped(&out, &t.caps, safe.data, safe.len, 0);
      for (k = 0; k < out.len; k++) ASSERT(out.data[k] != 27);     /* never read as markup */
    }
    if (e == LINE_READY || e == LINE_TOO_LONG) line_reset(&l);
  }
  ASSERT(reply.len <= 256 * 6 + 6 * 8);
  buf_free(&reply);
  buf_free(&out);
  buf_free(&safe);
  return 0;
}
