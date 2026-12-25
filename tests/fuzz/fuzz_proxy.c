/* SPDX-License-Identifier: GPL-2.0-only */
#include <string.h>

#include "error.h"
#include "telnet.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  net_addr a;
  int whole = proxy_parse((const char *)data, n, &a);
  ASSERT(whole <= (int)n);
  if (whole > 0) {
    char text[NET_ADDR_TEXT];
    net_addr b;
    size_t i;
    net_addr_format(&a, text);
    ASSERT(net_addr_parse(text, strlen(text), &b) && net_addr_equal(&a, &b));
    /* A shorter part of a good line is never an answer of its own. */
    for (i = 0; i < (size_t)whole; i++) ASSERT(proxy_parse((const char *)data, i, &b) == 0);
  }
  return 0;
}
