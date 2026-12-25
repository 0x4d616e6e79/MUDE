/* SPDX-License-Identifier: GPL-2.0-only */
#include "client.h"

#include "platform_net.h"

err client_open(client *c, unsigned port)
{
  memset(c, 0, sizeof *c);
  buf_init(&c->in, MEM_GENERAL, 0);
  c->fd = -1;
  return net_connect_loopback(port, &c->fd);
}

void client_close(client *c) { net_close(c->fd); c->fd = -1; buf_free(&c->in); }

void client_read(client *c)
{
  char b[4096];
  long n, i;
  if (c->eof || c->fd < 0) return;
  while ((n = net_read(c->fd, b, sizeof b)) > 0) {
    if (!c->plain) { buf_add(&c->in, b, (size_t)n); continue; }
    for (i = 0; i < n; i++) {
      if (c->in_code) c->in_code = !((b[i] >= 'a' && b[i] <= 'z') || (b[i] >= 'A' && b[i] <= 'Z'));
      else if (b[i] == 27) c->in_code = 1;
      else buf_add_c(&c->in, b[i]);
    }
  }
  if (n == NET_EOF || n == NET_ERROR) c->eof = 1;
}

void client_send(client *c, const char *p, size_t n) { (void)net_write(c->fd, p, n); }

int client_saw(const client *c, const char *z)
{
  size_t n = strlen(z), i;
  for (i = 0; i + n <= c->in.len; i++) if (memcmp(c->in.data + i, z, n) == 0) return 1;
  return 0;
}
