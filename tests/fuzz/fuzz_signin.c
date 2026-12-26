/* SPDX-License-Identifier: GPL-2.0-only */
/* Everything a connection can send before somebody plays. Bytes of low value
 * stand for whole lines, or no fuzzer would ever type a password twice. */
#include "whole.h"

#include "platform_time.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
  static const char *const lines[] = {
    "", "new\r\n", "Fuzzy\r\n", PASS "\r\n", "other green teapots sing\r\n", "Newbie\r\n", "1\r\n", "2\r\n", "3\r\n", NULL, NULL, "4\r\n", "5\r\n", NULL,
    "yes\r\n", "\r\n", "\377\374\037\377\374\030", "\377\373\037\377\372\037", "\377\360", "@help\r\n", "quit\r\n", "delete\r\n", "\377\375\001", "\377\376\001", "\377\372\030", "\b\b\b", "look\r\n", NULL
  };
  static whole w;
  static unsigned turn;
  buffer b;
  size_t i;
  if (n < 1 || n > 400) return -1;
  if (!w.g.v || turn++ % 300 == 0) whole_new(&w, 0);
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < n; i++) {
    if (data[i] < ARRAY_LEN(lines) && lines[data[i]]) buf_add_z(&b, lines[data[i]]);
    else buf_add_c(&b, (char)data[i]);
  }
  client_close(&w.c);
  /* After 28,000 connections in a minute the system has no port left for one more. */
  for (i = 0; client_open(&w.c, (unsigned)server_net(w.g.v)->port) != ERR_OK; i++) { CHECK(i < 90); time_sleep_ms(1000); }
  (void)whole_type(&w, b.data, b.len);
  CHECK(!client_saw(&w.c, "(null)"));
  buf_free(&b);
  whole_check(&w, 1);
  time_test_advance_ms(3 * 3600000u);                     /* wrong passwords are forgotten */
  return 0;
}
