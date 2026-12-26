/* SPDX-License-Identifier: GPL-2.0-only */
#include "server.h"

#include <stdio.h>
#include <string.h>

#include "audit.h"
#include "auth.h"
#include "character.h"
#include "console.h"
#include "log.h"
#include "memory.h"
#include "platform_file.h"
#include "platform_time.h"
#include "signin.h"
#include "store.h"

struct server {
  config cfg;
  world w;
  int has_world;
  db *d;
  store st;
  characters cs;
  audit log;
  auth *hasher;
  signin sn;
  admin adm;
  script *scripts;
  network net;
  int has_net, has_wake;
  wake_pipe wake;
  int stop, exit_code;
  int busy;                      /* the last round did something, so there may be more */
  uint64_t last_ms, tick_ms;
};

#define FIRST_SAVE_MS 60000u
#define LAST_SAVE_MS 40000u            /* the supervisors in setup/ wait for 60 seconds */
#define UNDO_BYTES 33554432u           /* of one command: DESIGN.md section 13.3 */
#define CFG(v, key) ((uint64_t)(v)->cfg.v[key])

/* Players ------------------------------------------------------------------ */

static pc *pc_of(const session *s)
{
  const visitor *v = visitor_of(s);
  return s->state == SESS_PLAYING && v && v->c ? &v->c->p : NULL;
}

static void run_line(server *v, session *s, const char *p, size_t n)
{
  int known;
  char who[PLAYER_NAME_MAX + 1];
  uint64_t t = time_mono_us();
  err e;
  strcpy(who, pc_of(s)->name->data);
  e = script_command(v->scripts, pc_of(s)->by_id.id, p, n, &known);
  if (known == 1) admin_ran(&v->adm, p, n, who, time_mono_us() - t);
  if (e != ERR_OK) return;                                /* the player was told */
  if (known == 0) session_tell_z(s, "Unknown command.");
  if (known == 2) session_tell_z(s, WHICH_COMMAND);
}

static void look(server *v, const character *c)
{
  static const char line[] = "look";
  int known;
  (void)script_command(v->scripts, c->p.by_id.id, line, sizeof line - 1, &known);
}

/* A session and a character in the world find each other. */
static void begin_play(session *s, character *c)
{
  visitor_of(s)->c = c;
  c->p.user = s;
  c->lost_ms = 0;
  session_set_state(s, SESS_PLAYING, time_mono_ms());
}

/* The player of a session is gone or goes elsewhere; the character stays. */
static void let_go(void *ctx, session *s)
{
  server *v = ctx;
  visitor *who = visitor_of(s);
  character *c = who ? who->c : NULL;
  if (!c) return;
  script_player_left(v->scripts, c->p.by_id.id);
  c->p.user = NULL;
  c->lost_ms = time_mono_ms();
  who->c = NULL;
}

/* why is NULL when the player goes back to the account menu. */
/* Takes a character out. The session that played it, if any, is returned and
 * must be closed or be given something to do. */
static session *take_away(server *v, character *c)
{
  session *s = c->p.user;
  log_info("%s leaves the world", c->p.name->data);
  script_player_left(v->scripts, c->p.by_id.id);
  if (s) { console_end(s); visitor_of(s)->c = NULL; }
  character_leave(&v->cs, c);
  return s;
}

/* why closes the connection; NULL leads to the account menu. */
static void leave_world(server *v, character *c, const char *why)
{
  session *s = take_away(v, c);
  if (!s) return;
  if (why) session_close(s, why, time_mono_ms()); else signin_menu(&v->sn, s);
}

static void take_up(void *ctx, session *s, character *c)
{
  server *v = ctx;
  c->p.level = visitor_of(s)->acc->level;
  c->p.muted_until = visitor_of(s)->acc->muted_until;
  begin_play(s, c);
  log_info("%s is back from %s", c->p.name->data, s->addr_text);
  look(v, c);
}

/* What an old character lacks is added as it comes in. */
static err bring_up_to_date(server *v, character *c)
{
  uint32_t now = script_char_version(v->scripts);
  err e;
  if (c->p.body->version >= now) return ERR_OK;
  e = script_migrate(v->scripts, c->p.by_id.id, c->p.body->version);
  if (e != ERR_OK && e != ERR_NOT_FOUND) return e;
  c->p.body->version = now;
  container_dirty(&v->w, c->p.body);
  return ERR_OK;
}

static void play(void *ctx, session *s, uint64_t char_id)
{
  server *v = ctx;
  character *c;
  err e = character_play(&v->cs, visitor_of(s)->acc, char_id, s, &c);
  if (e != ERR_OK) {
    log_error("character %lu cannot enter the world: %s", UL(char_id), err_text(e));
    session_tell_z(s, e == ERR_CORRUPT ? "This character, or the place where it is, cannot be read at the moment. The staff has to repair it first."
                    : e == ERR_NOMEM ? "The world is too full at the moment. Please try again later." : "That does not work at the moment. Please try again later.");
    signin_menu(&v->sn, s);
    return;
  }
  begin_play(s, c);
  log_info("%s enters the world from %s", c->p.name->data, s->addr_text);
  e = bring_up_to_date(v, c);
  if (e != ERR_OK) {
    /* With the wrong version in play, scripts might spoil it for good. */
    log_error("%s could not be brought up to date: %s", c->p.name->data, err_text(e));
    session_tell_z(s, "This character cannot play until the staff has repaired something. Nothing is lost.");
    leave_world(v, c, NULL);
    return;
  }
  look(v, c);
}

static void chargen_over(void *ctx, uint64_t session_id, const chargen_result *made)
{
  server *v = ctx;
  session *s = net_session(&v->net, session_id);
  character_plan plan;
  character *c;
  err e;
  if (!s || s->state != SESS_CHARGEN) return;
  if (!made) { session_tell_z(s, "No character was made. Please try again when the staff has repaired this."); signin_menu(&v->sn, s); return; }
  memset(&plan, 0, sizeof plan);
  plan.name = made->name;
  plan.start = made->start;
  plan.version = made->version;
  plan.supplies = made->supplies;
  plan.supply_count = made->supply_count;
  plan.owner = visitor_of(s)->acc;
  plan.user = s;
  e = character_make(&v->cs, &plan, &c);
  if (e != ERR_OK) {
    log_warn("cannot make the character %s: %s", made->name->data, err_text(e));
    session_tell_z(s, e == ERR_EXISTS ? "That name has just been taken. Please try again." : "Your character could not be made. Please try again later.");
    signin_menu(&v->sn, s);
    return;
  }
  store_hurry(&v->st);
  begin_play(s, c);
  log_info("%s enters the world for the first time from %s", c->p.name->data, s->addr_text);
  look(v, c);
}

static void begin_chargen(void *ctx, session *s)
{
  server *v = ctx;
  err e;
  session_set_state(s, SESS_CHARGEN, time_mono_ms());
  e = script_chargen(v->scripts, s->id, chargen_over, v);
  if (e == ERR_OK || s->state != SESS_CHARGEN) return;
  log_error("no character can be made: %s", err_text(e));
  session_tell_z(s, "No new characters can be made at the moment.");
  signin_menu(&v->sn, s);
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
    session_log(s);
    if (c->leaving || (c->lost_ms && time_since(now, c->lost_ms) >= CFG(v, CFG_SESSION_LINKDEAD_SEC) * 1000u)) leave_world(v, c, NULL);
    else if (s && time_since(now, s->input_ms) >= CFG(v, CFG_SESSION_IDLE_SEC) * 1000u) leave_world(v, c, "You have been idle for too long.");
  }
  session_log(NULL);
}

/* What scripts ask for ----------------------------------------------------- */

static session *hook_session(void *ctx, uint64_t id) { server *v = ctx; return net_session(&v->net, id); }

static void hook_leave(void *ctx, uint64_t char_id)
{
  server *v = ctx;
  pc *p = world_pc(&v->w, char_id);
  session *s;
  if (!p) return;
  character_of(p)->leaving = 1;
  s = p->user;
  if (s) s->leaving = 1;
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

static int hook_name_free(void *ctx, const char *p, size_t n) { const server *v = ctx; return character_name_free(&v->cs, p, n); }

/* What the network asks for ------------------------------------------------ */

static void on_open(void *ctx, session *s) { server *v = ctx; signin_open(&v->sn, s); }

static void on_line(void *ctx, session *s, const char *p, size_t n)
{
  server *v = ctx;
  size_t i = 0;
  while (i < n && p[i] == ' ') i++;
  if (s->watcher) session_watched_line(s, p, n);
  /* Never while typing is hidden: a password may begin with anything. */
  if (i < n && p[i] == '@' && (s->state == SESS_PLAYING || s->state == SESS_ACCOUNT_MENU) && !s->tn.echo) {
    admin_line(&v->adm, s, p + i, n - i);
    return;
  }
  if (console_line(s, p, n)) return;
  if (i == n || !pc_of(s)) return;
  run_line(v, s, p, n);
}

static void on_prompt(void *ctx, session *s)
{
  server *v = ctx;
  buffer b;
  if (console_prompt(s) || !pc_of(s)) return;
  if (script_is_busy(v->scripts, pc_of(s)->by_id.id) || (s->growing && s->growing_until_ms > time_mono_ms())) { s->want_prompt = 1; return; }
  buf_init(&b, MEM_SESSION, 4096);
  if (script_prompt(v->scripts, pc_of(s)->by_id.id, &b) != ERR_OK || b.len == 0) { buf_clear(&b); buf_add_z(&b, "> "); }
  session_prompt(s, b.data, b.len);
  buf_free(&b);
}

static void on_close(void *ctx, session *s)
{
  server *v = ctx;
  const pc *p = pc_of(s);
  script_chargen_end(v->scripts, s->id);
  if (p) log_info("%s lost the connection", p->name->data);
  let_go(v, s);
  console_end(s);
  admin_closed(&v->adm, s);
  signin_closed(&v->sn, s);
}

/* The loop ----------------------------------------------------------------- */

static void advance(server *v)
{
  uint64_t now = time_mono_ms(), gone = time_since(now, v->last_ms);
  v->last_ms = now;
  v->w.now_ms += gone < 1000u ? gone : 1000u;             /* after a long stop, not everything is due at once */
}

static void tick(server *v, uint64_t now)
{
  size_t i;
  script_tick(v->scripts);
  if (script_run_timers(v->scripts, CFG(v, CFG_WORLD_TIMER_MS) * 1000u) > 0) v->busy = 1;
  for (i = 0; i < v->net.count; i++) {
    session_log(v->net.sessions[i]);
    console_tick(v->net.sessions[i], now);
  }
  session_log(NULL);
  net_tick(&v->net, now);
  signin_tick(&v->sn, now);
  store_tick(&v->st, now);
  characters_tidy(&v->cs);
  admin_tick(&v->adm, now);
}

void server_round(server *v, int wait_ms)
{
  uint64_t now = time_mono_ms(), began, slice, used;
  if (v->busy && (script_is_ready(v->scripts) || net_lines_ready(&v->net, now))) wait_ms = 0;
  else if (now >= v->tick_ms) wait_ms = 0;
  else if ((uint64_t)wait_ms > v->tick_ms - now) wait_ms = (int)(v->tick_ms - now);
  (void)net_wait(&v->net, wait_ms);
  began = time_mono_us();
  advance(v);
  (void)auth_results(v->hasher);
  (void)db_results(v->d);
  session_log(NULL);
  /* Half of the slice at most for those that were waiting, the rest for new ones. */
  slice = CFG(v, CFG_WORLD_COMMAND_MS) * 1000u;
  now = time_mono_us();
  v->busy = script_run_ready(v->scripts, slice / 2) > 0;
  used = time_mono_us() - now;
  if (net_run_lines(&v->net, used < slice ? slice - used : 1) > 0) v->busy = 1;
  now = time_mono_ms();
  if (now >= v->tick_ms) {
    v->tick_ms = now + CFG(v, CFG_WORLD_TICK_MS);
    tick(v, now);
  }
  check_players(v);
  audit_send(&v->log, now);
  net_flush(&v->net, now);
  admin_round(&v->adm, time_mono_us() - began);
}

void server_run(server *v)
{
  while (!v->stop && !signals_stop_requested()) server_round(v, 1000);
}

int server_exit_code(const server *v) { return v->exit_code; }

/* Opening and closing ------------------------------------------------------ */

static err save_new(server *v, buffer *why)
{
  err e = ERR_OK;
  /* What fails here will fail again, so it is not tried again. */
  while (e == ERR_OK && store_is_dirty(&v->st)) {
    e = store_save(&v->st);
    if (e == ERR_OK && !db_wait_idle(v->d, FIRST_SAVE_MS)) e = ERR_TIMEOUT;
    if (v->st.failed) e = v->st.failed->result;
  }
  if (e != ERR_OK) buf_addf(why, "the new world cannot be saved: %s\n", err_text(e));
  return e;
}

/* All in one batch, unless the world is larger than memory. */
static err import_maps(server *v, buffer *why)
{
  map_hooks h;
  map_list l;
  size_t i;
  err e = script_maps(v->scripts, &l, why);
  h.ctx = &v->st;
  h.placed = store_was_placed;
  h.place = store_place;
  store_importing(&v->st, 1);                             /* saved only if there is more than one batch */
  for (i = 0; e == ERR_OK && i < l.count; i++) {
    int tries = 0;
    do {
      buffer report;
      if (tries || store_wants_room()) { e = save_new(v, why); if (e != ERR_OK) break; store_make_room(&v->st); }
      buf_init(&report, MEM_GENERAL, 0);
      e = script_map(v->scripts, l.v[i]->data, 1, &h, &report);
      if (e != ERR_OK && (e != ERR_NOMEM || tries)) buf_add(why, report.data ? report.data : "", report.len);
      buf_free(&report);
    } while (e == ERR_NOMEM && !tries++);                 /* once more with all the memory there is */
  }
  script_maps_free(&l);
  store_importing(&v->st, 0);
  return e == ERR_OK ? save_new(v, why) : e;
}

static err open_storage(server *v, buffer *why)
{
  char dir[CONFIG_TEXT_MAX * 2 + 8];
  err e;
  config_path(&v->cfg, v->cfg.var_dir, NULL, dir, sizeof dir);
  e = db_open(&v->d, dir, &v->wake, why);
  if (e != ERR_OK) return e;
  e = store_open(&v->st, &v->w, v->d, why);
  if (e != ERR_OK) return e;
  characters_init(&v->cs, &v->w, v->d, &v->st);
  audit_init(&v->log, v->d);
  return auth_open(&v->hasher, &v->wake);
}

static void open_signin(server *v)
{
  signin *sn = &v->sn;
  signin_init(sn);
  sn->cfg = &v->cfg;
  sn->net = &v->net;
  sn->d = v->d;
  sn->hasher = v->hasher;
  sn->log = &v->log;
  sn->cs = &v->cs;
  sn->ctx = v;
  sn->chargen = begin_chargen;
  sn->play = play;
  sn->take_up = take_up;
  sn->let_go = let_go;
}

static session *send_away(void *ctx, character *c) { return take_away(ctx, c); }
static void stop_with(void *ctx, int code) { server *v = ctx; v->exit_code = code; v->stop = 1; }

static void help_admin(void *ctx, session *s)
{
  static const char line[] = "@help";
  server *v = ctx;
  admin_line(&v->adm, s, line, sizeof line - 1);
}

static err open_admin(server *v, buffer *why)
{
  admin *a = &v->adm;
  a->cfg = &v->cfg;
  a->w = &v->w;
  a->d = v->d;
  a->st = &v->st;
  a->cs = &v->cs;
  a->log = &v->log;
  a->hasher = v->hasher;
  a->sn = &v->sn;
  a->scripts = v->scripts;
  a->net = &v->net;
  a->ctx = v;
  a->send_away = send_away;
  a->stop = stop_with;
  v->sn.admin_help = help_admin;
  v->st.trouble = admin_trouble;
  v->st.trouble_ctx = a;
  return admin_open(a, why);
}

void server_limits(const config *cfg)
{
  mem_set_limit(MEM_WORLD, (uint64_t)cfg->v[CFG_WORLD_MEMORY_MB] * 1048576u);
  mem_set_limit(MEM_SESSION, (uint64_t)cfg->v[CFG_NET_MEMORY_MB] * 1048576u);
  mem_set_limit(MEM_UNDO, UNDO_BYTES);
}

err server_open(server **out, const config *cfg, buffer *why)
{
  server *v = mem_zalloc(MEM_GENERAL, sizeof *v);
  script_hooks h;
  err e;
  *out = NULL;
  if (!v) return ERR_NOMEM;
  v->cfg = *cfg;
  server_limits(cfg);
  admin_init(&v->adm);
  e = world_init(&v->w, &v->cfg);
  if (e == ERR_OK) v->has_world = 1;
  memset(&h, 0, sizeof h);
  h.ctx = v;
  h.session = hook_session;
  h.leave_game = hook_leave;
  h.may_run = hook_may_run;
  h.charge = hook_charge;
  h.name_free = hook_name_free;
  if (e == ERR_OK) e = wake_open(&v->wake);
  if (e == ERR_OK) { v->has_wake = 1; e = open_storage(v, why); }
  if (e == ERR_OK) { open_signin(v); e = script_open(&v->scripts, &v->w, &v->cfg, &h); }
  if (e == ERR_OK) e = script_load(v->scripts, NULL, 1, why);
  if (e == ERR_OK && store_is_new(&v->st)) e = import_maps(v, why);
  if (e == ERR_OK) { e = net_open(&v->net, &v->cfg, &v->wake); if (e != ERR_OK) buf_add_z(why, "cannot open the ports\n"); }
  if (e == ERR_OK) { v->has_net = 1; e = open_admin(v, why); }
  if (e == ERR_OK) {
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

/* Everybody leaves, everything is saved, then all of it closes in reverse order. */
void server_close(server *v)
{
  err e;
  if (!v) return;
  if (v->has_net) {
    uint64_t start = time_mono_ms(), took;
    net_close_all(&v->net);
    while (!link_empty(&v->w.all_pcs)) leave_world(v, character_of(LINK_OWNER(pc, all, v->w.all_pcs.next)), NULL);
    e = store_flush(&v->st, LAST_SAVE_MS);
    if (e != ERR_OK) log_error("the last changes could not be saved: %s", err_text(e));
    took = time_since(time_mono_ms(), start);
    e = audit_flush(&v->log, took + 1000u < LAST_SAVE_MS ? LAST_SAVE_MS - (unsigned)took : 1000u);
    if (e != ERR_OK) log_error("the last entries of the audit log could not be saved: %s", err_text(e));
  }
  if (v->scripts) script_close(v->scripts);
  signin_free(&v->sn);
  auth_close(v->hasher);
  characters_free(&v->cs);
  audit_free(&v->log);
  store_close(&v->st);
  db_close(v->d);
  admin_free(&v->adm);
  if (v->has_net) net_free(&v->net);
  if (v->has_wake) wake_close(&v->wake);
  if (v->has_world) world_free(&v->w);
  mem_free(v);
}

unsigned server_port(const server *v) { return v->net.port; }
world *server_world(server *v) { return &v->w; }
network *server_net(server *v) { return &v->net; }
wake_pipe *server_wake(server *v) { return &v->wake; }
store *server_store(server *v) { return &v->st; }
admin *server_admin(server *v) { return &v->adm; }
