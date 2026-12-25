#include "server.h"

#include <stdio.h>
#include <string.h>

#include "character.h"
#include "console.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

struct server {
  config cfg;
  world w;
  int has_world;
  script *scripts;
  network net;
  int has_net, has_wake;
  wake_pipe wake;
  int stop;
  int busy;                      /* the last round did something, so there may be more */
  uint64_t last_ms, tick_ms;
};

#define CFG(v, key) ((uint64_t)(v)->cfg.v[key])

/* Players ------------------------------------------------------------------ */

static pc *pc_of(const session *s) { return s->state == SESS_PLAYING ? s->user : NULL; }

static void run_line(server *v, session *s, const char *p, size_t n)
{
  int known;
  err e = script_command(v->scripts, pc_of(s)->by_id.id, p, n, &known);
  if (e != ERR_OK) return;                                /* the player was told */
  if (known == 0) session_tell_z(s, "Unknown command.");
  if (known == 2) session_tell_z(s, "Which command do you mean? Please type more of it.");
}

static void chargen_over(void *ctx, uint64_t session_id, const chargen_result *made)
{
  static const char look[] = "look";
  server *v = ctx;
  session *s = net_session(&v->net, session_id);
  character_plan plan;
  character *c;
  int known;
  err e;
  if (!s || s->state != SESS_CHARGEN) return;
  if (!made) { session_close(s, "Please come back when the staff has repaired this.", time_mono_ms()); return; }
  memset(&plan, 0, sizeof plan);
  plan.name = made->name;
  plan.start = made->start;
  plan.version = made->version;
  plan.supplies = made->supplies;
  plan.supply_count = made->supply_count;
  plan.user = s;
  e = character_make(&v->w, &plan, &c);
  if (e != ERR_OK) {
    log_warn("cannot make the character %s: %s", made->name->data, err_text(e));
    session_close(s, e == ERR_EXISTS ? "That name has just been taken. Please try again." : "Your character could not be made. Please try again later.", time_mono_ms());
    return;
  }
  s->user = c;
  session_set_state(s, SESS_PLAYING, time_mono_ms());
  log_info("%s enters the world from %s", c->p.name->data, s->addr_text);
  (void)script_command(v->scripts, c->p.by_id.id, look, sizeof look - 1, &known);
}

static void leave_world(server *v, character *c)
{
  session *s = c->p.user;
  log_info("%s leaves the world", c->p.name->data);
  script_player_left(v->scripts, c->p.by_id.id);
  if (s) { console_end(s); s->user = NULL; session_close(s, "Goodbye.", time_mono_ms()); }
  character_leave(&v->w, c);
}

/* What scripts and time decided about players happens between commands. */
static void check_players(server *v)
{
  uint64_t now = time_mono_ms();
  link *l = v->w.all_pcs.next;
  while (l != &v->w.all_pcs) {
    character *c = character_of(LINK_OWNER(pc, all, l));
    const session *s = c->p.user;
    l = l->next;
    if (c->leaving || (c->lost_ms && now - c->lost_ms >= CFG(v, CFG_SESSION_LINKDEAD_SEC) * 1000u) ||
        (s && now - s->input_ms >= CFG(v, CFG_SESSION_IDLE_SEC) * 1000u)) leave_world(v, c);
  }
}

/* What scripts ask for ----------------------------------------------------- */

static session *hook_session(void *ctx, uint64_t id) { server *v = ctx; return net_session(&v->net, id); }

static void hook_leave(void *ctx, uint64_t char_id)
{
  server *v = ctx;
  pc *p = world_pc(&v->w, char_id);
  if (p) character_of(p)->leaving = 1;
}

static session *player_session(server *v, uint64_t char_id)
{
  const pc *p = world_pc(&v->w, char_id);
  return p ? p->user : NULL;
}

static int hook_may_run(void *ctx, uint64_t char_id)
{
  const session *s = player_session(ctx, char_id);
  return !s || !session_held(s, time_mono_ms());
}

static void hook_charge(void *ctx, uint64_t char_id, uint64_t us)
{
  server *v = ctx;
  session *s = player_session(v, char_id);
  if (s) session_charge(s, &v->cfg, us, time_mono_ms());
}

static int hook_name_free(void *ctx, const char *p, size_t n) { server *v = ctx; return !world_find_pc(&v->w, p, n); }

/* What the network asks for ------------------------------------------------ */

static void on_open(void *ctx, session *s)
{
  server *v = ctx;
  session_set_state(s, SESS_CHARGEN, time_mono_ms());
  session_tell_z(s, "{bold}Welcome.{/}");
  if (script_chargen(v->scripts, s->id, chargen_over, v) != ERR_OK)
    session_close(s, "No new characters can be made at the moment.", time_mono_ms());
}

static void on_line(void *ctx, session *s, const char *p, size_t n)
{
  server *v = ctx;
  size_t i = 0;
  while (i < n && p[i] == ' ') i++;
  if (i < n && p[i] == '@') { session_tell_z(s, "Unknown command."); return; }
  if (console_line(s, p, n)) return;
  if (i == n || !pc_of(s)) return;
  run_line(v, s, p, n);
}

static void on_prompt(void *ctx, session *s)
{
  server *v = ctx;
  buffer b;
  if (console_prompt(s) || !pc_of(s)) return;
  if (script_is_busy(v->scripts, pc_of(s)->by_id.id)) { s->want_prompt = 1; return; }
  buf_init(&b, MEM_SESSION, 4096);
  if (script_prompt(v->scripts, pc_of(s)->by_id.id, &b) != ERR_OK || b.len == 0) { buf_clear(&b); buf_add_z(&b, "> "); }
  session_prompt(s, b.data, b.len);
  buf_free(&b);
}

static void on_close(void *ctx, session *s)
{
  server *v = ctx;
  pc *p = pc_of(s);
  script_chargen_end(v->scripts, s->id);
  if (p) {
    character *c = character_of(p);
    script_player_left(v->scripts, p->by_id.id);
    p->user = NULL;
    c->lost_ms = time_mono_ms();
    log_info("%s lost the connection", p->name->data);
  }
  s->user = NULL;
  console_end(s);
}

/* The loop ----------------------------------------------------------------- */

static void advance(server *v)
{
  uint64_t now = time_mono_ms(), gone = now - v->last_ms;
  v->last_ms = now;
  v->w.now_ms += gone < 1000u ? gone : 1000u;             /* after a long stop, not everything is due at once */
}

static void tick(server *v, uint64_t now)
{
  size_t i;
  script_tick(v->scripts);
  if (script_run_timers(v->scripts, CFG(v, CFG_WORLD_TIMER_MS) * 1000u) > 0) v->busy = 1;
  for (i = 0; i < v->net.count; i++) console_tick(v->net.sessions[i], now);
  net_tick(&v->net, now);
}

void server_round(server *v, int wait_ms)
{
  uint64_t now = time_mono_ms();
  if (v->busy && (script_is_ready(v->scripts) || net_lines_ready(&v->net, now))) wait_ms = 0;
  else if (now >= v->tick_ms) wait_ms = 0;
  else if ((uint64_t)wait_ms > v->tick_ms - now) wait_ms = (int)(v->tick_ms - now);
  (void)net_wait(&v->net, wait_ms);
  advance(v);
  v->busy = script_run_ready(v->scripts, CFG(v, CFG_WORLD_COMMAND_MS) * 500u) > 0;
  if (net_run_lines(&v->net, CFG(v, CFG_WORLD_COMMAND_MS) * 1000u) > 0) v->busy = 1;
  now = time_mono_ms();
  if (now >= v->tick_ms) {
    v->tick_ms = now + CFG(v, CFG_WORLD_TICK_MS);
    tick(v, now);
  }
  check_players(v);
  net_flush(&v->net, now);
}

void server_run(server *v)
{
  while (!v->stop && !signals_stop_requested()) server_round(v, 1000);
}

void server_stop(server *v) { v->stop = 1; }

/* Opening and closing ------------------------------------------------------ */

typedef struct importing { server *v; buffer *why; } importing;

static err import_one(void *ctx, const char *file)
{
  importing *im = ctx;
  char name[80];
  buffer report;
  err e;
  size_t n = strlen(file) - 4;
  if (n >= sizeof name) return ERR_ARG;
  memcpy(name, file, n);
  name[n] = 0;
  buf_init(&report, MEM_GENERAL, 0);
  e = script_map(im->v->scripts, name, 1, NULL, &report);
  if (e != ERR_OK) buf_add(im->why, report.data ? report.data : "", report.len);
  buf_free(&report);
  return e;
}

static err import_maps(server *v, buffer *why)
{
  char dir[CONFIG_TEXT_MAX * 2 + 8];
  importing im;
  err e;
  im.v = v;
  im.why = why;
  (void)snprintf(dir, sizeof dir, "%s/%s/maps", v->cfg.base_dir, v->cfg.content_dir);
  e = dir_each(dir, ".lua", import_one, &im);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

err server_open(server **out, const config *cfg, buffer *why)
{
  server *v = mem_zalloc(MEM_GENERAL, sizeof *v);
  script_hooks h;
  err e;
  *out = NULL;
  if (!v) return ERR_NOMEM;
  v->cfg = *cfg;
  e = world_init(&v->w, &v->cfg);
  if (e == ERR_OK) v->has_world = 1;
  memset(&h, 0, sizeof h);
  h.ctx = v;
  h.session = hook_session;
  h.leave_game = hook_leave;
  h.may_run = hook_may_run;
  h.charge = hook_charge;
  h.name_free = hook_name_free;
  if (e == ERR_OK) e = script_open(&v->scripts, &v->w, &v->cfg, &h);
  if (e == ERR_OK) e = script_load(v->scripts, NULL, 1, why);
  if (e == ERR_OK) e = import_maps(v, why);
  if (e == ERR_OK) e = wake_open(&v->wake);
  if (e == ERR_OK) { v->has_wake = 1; e = net_open(&v->net, &v->cfg, &v->wake); if (e != ERR_OK) buf_add_z(why, "cannot open the ports\n"); }
  if (e == ERR_OK) {
    v->has_net = 1;
    v->net.ctx = v;
    v->net.on_open = on_open;
    v->net.on_line = on_line;
    v->net.on_prompt = on_prompt;
    v->net.on_close = on_close;
    v->last_ms = v->tick_ms = time_mono_ms();
    *out = v;
    return ERR_OK;
  }
  if (why->len == 0) { buf_add_z(why, err_text(e)); buf_add_c(why, '\n'); }
  server_close(v);
  return e;
}

void server_close(server *v)
{
  if (!v) return;
  if (v->has_net) net_close_all(&v->net);
  if (v->has_world) while (!link_empty(&v->w.all_pcs)) {
    character *c = character_of(LINK_OWNER(pc, all, v->w.all_pcs.next));
    script_player_left(v->scripts, c->p.by_id.id);
    character_leave(&v->w, c);
  }
  if (v->has_wake) wake_close(&v->wake);
  if (v->scripts) script_close(v->scripts);
  if (v->has_world) world_free(&v->w);
  mem_free(v);
}

unsigned server_port(const server *v) { return v->net.port; }
world *server_world(server *v) { return &v->w; }
network *server_net(server *v) { return &v->net; }
wake_pipe *server_wake(server *v) { return &v->wake; }
