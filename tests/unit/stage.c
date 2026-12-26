/* SPDX-License-Identifier: GPL-2.0-only */
#include "stage.h"

#include "console.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

static session *no_session(void *ctx, uint64_t id) { stage *g = ctx; return id == 1 ? &g->at[ALICE] : NULL; }
static void leaves(void *ctx, uint64_t who) { stage *g = ctx; g->left++; script_player_left(g->s, who); }

static void pays(void *ctx, uint64_t who, uint64_t us)
{
  stage *g = ctx;
  int i;
  (void)us;
  for (i = 0; i < 2; i++) if (g->who[i].by_id.id == who) g->paid[i]++;
}

err stage_open(stage *g)
{
  script_hooks h;
  err e;
  int i;
  memset(g, 0, sizeof *g);
  config_defaults(&g->cfg);
  g->cfg.v[CFG_BUDGET_CPU_MS] = 600000;
  g->cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;                  /* the machine may be busy; tests about time set their own */
  strcpy(g->cfg.base_dir, test_path("."));
  buf_init(&g->problems, MEM_GENERAL, 0);
  buf_init(&g->seen, MEM_GENERAL, 0);
  for (i = 0; i < 2; i++) {
    session *s = &g->at[i];
    buf_init(&s->out, MEM_SESSION, 1048576);
    s->factor = 1;
    telnet_init(&s->tn, g->sub[i], sizeof g->sub[i]);
    caps_default(&s->tn.caps);
    s->tn.caps.colors = 0;
    s->tn.caps.utf8 = 1;
    s->set_colors = s->set_utf8 = s->set_reader = s->set_map = s->set_width = -1;
    s->state = SESS_PLAYING;
    s->id = (uint64_t)i + 1;
    session_refresh_caps(s);
  }
  e = world_init(&g->w, &g->cfg);
  if (e != ERR_OK) { buf_free(&g->at[0].out); buf_free(&g->at[1].out); return e; }
  g->open = 1;
  memset(&h, 0, sizeof h);
  h.ctx = g;
  h.session = no_session;
  h.leave_game = leaves;
  h.charge = pays;
  return script_open(&g->s, &g->w, &g->cfg, &h);
}

void stage_close(stage *g)
{
  int i;
  char why[200];
  if (g->open) {
    if (!world_check(&g->w, why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
    for (i = 0; i < 2; i++) {
      pc *q = &g->who[i];
      console_end(&g->at[i]);
      if (q->home) {
        if (q->prev) q->prev->next = q->next; else q->home->pcs = q->next;
        if (q->next) q->next->prev = q->prev;
        idmap_remove(&g->w.pcs, &q->by_id);
        link_remove(&q->all);
      }
    }
    script_close(g->s);
    world_free(&g->w);
    for (i = 0; i < 2; i++) { str_unref(g->who[i].name); buf_free(&g->at[i].out); }
  }
  buf_free(&g->problems);
  buf_free(&g->seen);
  log_close();
}

void stage_file(stage *g, const char *path, const char *text)
{
  char full[600];
  char *slash;
  (void)snprintf(full, sizeof full, "%s/content/%s", g->cfg.base_dir, path);
  slash = strrchr(full, '/');
  *slash = 0;
  (void)dir_make(full);
  *slash = '/';
  /* A fault sweep breaks one call, and is not after this one. */
  if (test_sweeping() && file_write_all(full, text, strlen(text)) == ERR_OK) return;
  CHECK_OK(file_write_all(full, text, strlen(text)));
}

void stage_lines(stage *g, const char *path, const char *const *lines)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  for (; *lines; lines++) { buf_add_z(&b, *lines); buf_add_c(&b, '\n'); }
  buf_add_c(&b, 0);
  CHECK_OK(buf_err(&b));
  if (b.data) stage_file(g, path, b.data);
  buf_free(&b);
}

static err enter(void *ctx)
{
  stage *g = ctx;
  static const char floor_name[] = "floor";
  object *floor = object_find(&g->w, floor_name, sizeof floor_name - 1);
  location at;
  int i;
  err e = ERR_OK;
  at.z = 0;
  for (at.y = -5; floor && at.y <= 5 && e == ERR_OK; at.y++)
    for (at.x = -5; at.x <= 5 && e == ERR_OK; at.x++) e = location_set_terrain(&g->w, &at, floor, NULL);
  for (i = 0; i < 2 && e == ERR_OK; i++) {
    pc *q = &g->who[i];
    q->name = str_new(i ? "Bob" : "Alice", i ? 3 : 5);
    if (!q->name) return ERR_NOMEM;
    at.x = i;
    at.y = 0;
    e = container_new(&g->w, CONT_CHARACTER, &q->body);
    if (e != ERR_OK) return e;
    q->by_id.id = q->body->by_id.id;
    q->user = &g->at[i];
    e = pc_enter(&g->w, q, &at);
  }
  return e;
}

err stage_load(stage *g)
{
  err e = script_load(g->s, NULL, 1, &g->problems);
  int i;
  if (e != ERR_OK) return e;
  if (g->who[0].home) return ERR_OK;
  e = world_command(&g->w, 0, 0, enter, g);
  if (e != ERR_OK) for (i = 0; i < 2; i++) { str_unref(g->who[i].name); memset(&g->who[i], 0, sizeof g->who[i]); }
  return e;
}

void stage_must_load(stage *g)
{
  err e = stage_load(g);
  if (e == ERR_OK) return;
  buf_add_c(&g->problems, 0);
  fprintf(stderr, "  %s: %s\n", err_text(e), g->problems.data);
  CHECK(0);
}

const char *seen_by(stage *g, int who)
{
  session *s = &g->at[who];
  size_t i;
  buf_clear(&g->seen);
  for (i = 0; i < s->out.len; i++) if (s->out.data[i] != '\r') buf_add_c(&g->seen, s->out.data[i]);
  buf_clear(&s->out);
  s->midline = s->at_prompt = s->want_prompt = 0;
  buf_add_c(&g->seen, 0);
  if (buf_err(&g->seen) != ERR_OK) return "";
  if (g->seen.len > 1 && g->seen.data[g->seen.len - 2] == '\n') g->seen.data[g->seen.len - 2] = 0;
  return g->seen.data;
}

const char *type_as(stage *g, int who, const char *line)
{
  int known;
  uint64_t id = g->who[who].by_id.id;
  size_t n = strlen(line);
  if (!console_line(&g->at[who], line, n)) {
    err e = script_command(g->s, id, line, n, &known);
    if (e == ERR_OK && known == 0) session_tell_z(&g->at[who], "Unknown command.");
    if (e == ERR_OK && known == 2) session_tell_z(&g->at[who], "Which one?");
  }
  (void)script_run_ready(g->s, 10000000);
  if (console_waiting(&g->at[who])) (void)console_prompt(&g->at[who]);
  return seen_by(g, who);
}

void script_said(void)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  log_recent(LOG_SCRIPT, 4, "", 0, &b);
  fprintf(stderr, "%.*s", (int)b.len, b.data ? b.data : "");
  buf_free(&b);
}

const char *type(stage *g, const char *line) { return type_as(g, ALICE, line); }

void pass_time(stage *g, uint64_t ms)
{
  uint64_t end = g->w.now_ms + ms;
  while (g->w.now_ms < end) {
    g->w.now_ms += end - g->w.now_ms < 100 ? end - g->w.now_ms : 100;
    (void)script_run_timers(g->s, 10000000);
    script_tick(g->s);
    (void)script_run_ready(g->s, 10000000);
  }
}

/* A small game ------------------------------------------------------------- */

const char stage_thing[] =
  "object { id = 'thing', name = 'red thing', tags = { 'item' }, value = 3, list = { 1, 2, { a = 'b' } } }";

const char *stage_run(stage *g, const char *code)
{
  char file[16000];
  buf_clear(&g->problems);
  (void)snprintf(file, sizeof file, "function cmd_go(pc, args)\n%s\nend\n", code);
  stage_file(g, "commands/go.lua", file);
  if (script_load(g->s, "commands/go.lua", 1, &g->problems) != ERR_OK) {
    buf_add_c(&g->problems, 0);
    return g->problems.data;
  }
  return type(g, "go north fast");
}

void stage_basic(stage *g)
{
  CHECK_OK(stage_open(g));
  stage_file(g, "objects/thing.lua", stage_thing);
  stage_file(g, "objects/floor.lua", "object { id = 'floor', name = 'floor', glyph = '.' }");
  stage_file(g, "objects/bag.lua", "object { id = 'bag', name = 'bag', tags = { 'item' }, holds = { { 'thing', { value = 5 }, count = 2 } } }");
  stage_file(g, "objects/rat.lua",
             "object { id = 'rat', name = 'rat', tags = { 'creature' }, carries = { { 'thing' } } }\n"
             "listen { activity = 'poke', handler = 'on_poke' }\n"
             "function on_poke(self, event) self.poked = (self.poked or 0) + 1 end");
  stage_must_load(g);
}
