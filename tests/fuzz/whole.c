/* SPDX-License-Identifier: GPL-2.0-only */
#include "whole.h"

#include <stdlib.h>

#include "platform_file.h"
#include "platform_time.h"

#define PLAYER "Fuzzy"

unsigned long whole_worlds;

static config usual;

static err remove_one(void *ctx, const char *name)
{
  char path[700];
  (void)snprintf(path, sizeof path, "%s/%s", (const char *)ctx, name);
  (void)file_remove(path);
  return ERR_OK;
}

/* A long run makes thousands of worlds, too many for a disk. */
static void remove_world(void)
{
  char dir[600];
  (void)snprintf(dir, sizeof dir, "%s", test_path("var/backups"));
  (void)dir_each(dir, "", remove_one, dir);
  (void)snprintf(dir, sizeof dir, "%s", test_path("var"));
  (void)dir_each(dir, "", remove_one, dir);
}

static void no_stop(void *ctx, int code) { (void)ctx; (void)code; }

static whole *last;

void whole_end(void)
{
  if (!last || !last->g.v) return;
  client_close(&last->c);
  game_close(&last->g);
  remove_world();
}

void whole_new(whole *w, int admin)
{
  game *g = &w->g;
  CHECK(!last || last == w);
  whole_end();
  last = w;
  whole_worlds++;
  w->news++;
  w->admin = admin;
  game_config(g);
  /* What is typed matters here, not how fast or how long. */
  g->cfg.v[CFG_RATE_CMD_BURST] = g->cfg.v[CFG_RATE_CMD_PER_SEC] = 1000;
  g->cfg.v[CFG_RATE_BYTES_PER_SEC] = 1000000;
  g->cfg.v[CFG_INPUT_DROPPED_PER_MIN] = 1000000;
  g->cfg.v[CFG_SESSION_IDLE_SEC] = 86400;
  g->cfg.v[CFG_BUDGET_CPU_MS] = 10000;
  g->cfg.v[CFG_SCRIPT_COMMAND_MS] = 10000;
  g->cfg.v[CFG_DB_BACKUP_KEEP] = 2;
  CHECK_OK(game_open(g));
  server_admin(g->v)->stop = no_stop;
  usual = *server_admin(g->v)->cfg;
  if (admin) {
    sign_up(g, &w->c, PLAYER);
    client_close(&w->c);
    settle(g);
    (void)ask_db(g, "UPDATE accounts SET level = 100");
    sign_in(g, &w->c, PLAYER);
    expect(g, &w->c, "1", "Choose 1-3: ");
    expect(g, &w->c, "1", "What is your name? ");
    expect(g, &w->c, PLAYER, "20/20 > ");
  } else join(g, &w->c, "1", PLAYER);
}

int whole_type(whole *w, const char *p, size_t n)
{
  unsigned quiet = 0, i;
  client_send(&w->c, p, n);
  client_send(&w->c, "\r\n", 2);
  for (i = 0; i < 400 && quiet < 3; i++) {
    const session *s;
    if (i % 4 == 3) time_test_advance_ms(100);
    server_round(w->g.v, 0);
    client_read(&w->c);
    if (w->c.in.len > 100000) buf_clear(&w->c.in);
    if (w->c.eof) return 0;
    s = newest(&w->g);
    quiet = s && s->pending_lines == 0 && !s->busy ? quiet + 1 : 0;
    if (!quiet && i >= 40) time_sleep_ms(1);                    /* a helper thread is at work */
  }
  return 1;
}

void whole_check(whole *w, int alive)
{
  char why[200];
  buf_clear(&w->c.in);
  if (!world_check(server_world(w->g.v), why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); abort(); }
  *server_admin(w->g.v)->cfg = usual;                     /* an admin may have changed any of it */
  /* Closing also checks everything that was stored. */
  if (!alive || ++w->inputs % 2000 == 0 || mem_used(MEM_WORLD) > ((size_t)64 << 20)) whole_new(w, w->admin);
}
