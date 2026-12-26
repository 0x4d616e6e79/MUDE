/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Running scripts: commands and tasks, which may wait, and handlers, the
 * prompt and migrate, which may not. DESIGN.md section 7.5.
 */
#include "script_int.h"

#include <stdio.h>
#include <string.h>

#include "platform_time.h"

/* Tasks -------------------------------------------------------------------- */

void drop_task(script *s, task *t)
{
  session *se = t->asked ? term_session(s, t->asked) : NULL;
  if (t == s->task) { t->dead = 1; return; }              /* it is running: later */
  if (se && se->answering == t->id) se->answering = 0;
  if (t->state == WAIT_ANSWER && se) console_forget(se, s, t->id);
  luaL_unref(s->cur, LUA_REGISTRYINDEX, t->co_ref);
  link_remove(&t->all);
  link_remove(&t->ready);
  s->task_count--;
  str_unref(t->answer);
  str_unref(t->line);
  mem_free(t);
}

static err new_task(script *s, int kind, uint64_t actor, uint64_t owner, task **out)
{
  task *t;
  size_t mine = 0;
  const link *l;
  *out = NULL;
  if (s->task_count >= (size_t)s->cfg->v[CFG_SCRIPT_TASKS_MAX]) return ERR_LIMIT;
  for (l = s->tasks.next; owner && l != &s->tasks; l = l->next) mine += LINK_OWNER(const task, all, l)->owner == owner;
  if (mine >= (size_t)s->cfg->v[CFG_SCRIPT_TASKS_PER_PC]) return ERR_LIMIT;
  t = mem_zalloc(MEM_GENERAL, sizeof *t);
  if (!t) return ERR_NOMEM;
  t->id = s->next_task++;
  t->kind = kind;
  t->actor = actor;
  t->owner = owner;
  t->co_ref = LUA_NOREF;
  link_add(&s->tasks, &t->all);
  s->task_count++;
  *out = t;
  return ERR_OK;
}

static void make_ready(script *s, task *t)
{
  t->state = WAIT_READY;
  link_add(&s->ready, &t->ready);
}

void need_wait(lua_State *L)
{
  const script *s = script_of(L);
  if (!s->task || L != s->task->co || s->handler_depth > 0)
    luaL_error(L, "nothing can wait here, because the caller needs a result now; use start(function() ... end)");
  if (!lua_isyieldable(L)) luaL_error(L, "nothing can wait inside this function");
}

void answered(void *ctx, uint64_t tag, session *se, ask_outcome how, const char *p, size_t n)
{
  script *s = ctx;
  link *l;
  task *t = NULL;
  for (l = s->tasks.next; l != &s->tasks; l = l->next) {
    t = LINK_OWNER(task, all, l);
    if (t->id == tag) break;
  }
  if (l == &s->tasks || t->state != WAIT_ANSWER) return;
  t->state = WAIT_NONE;
  if (how == ASK_ANSWERED) t->answer = str_in(MEM_SESSION, p, n);
  if (how == ASK_CLOSED || (how == ASK_ANSWERED && !t->answer)) { drop_task(s, t); return; }
  if (how == ASK_ANSWERED) se->answering = t->id;
  make_ready(s, t);
}

/* Commands ----------------------------------------------------------------- */

static int same_word(const str *a, const char *p, size_t n) { return a->len == n && memcmp(a->data, p, n) == 0; }

static int begins(const str *a, const char *p, size_t n) { return a->len >= n && memcmp(a->data, p, n) == 0; }

/* Whole names first, then the only one that begins so. */
static script_file *find_command_file(script *s, const char *p, size_t n, int64_t level, int *several)
{
  script_file *best = NULL;
  size_t i;
  unsigned k;
  *several = 0;
  for (i = 0; i < s->files.count; i++) {
    script_file *f = s->files.v[i];
    int starts;
    if (f->kind != FILE_COMMAND || f->disabled || f->cmd.level > level) continue;
    if (same_word(f->cmd.name, p, n)) { *several = 0; return f; }
    starts = begins(f->cmd.name, p, n);
    for (k = 0; k < f->cmd.alias_count; k++) {
      if (same_word(f->cmd.aliases[k], p, n)) { *several = 0; return f; }
      starts |= begins(f->cmd.aliases[k], p, n);
    }
    if (starts) { *several += best != NULL; if (!best) best = f; }
  }
  return best;
}

static int is_command(script *s, const char *p, size_t n, int64_t level)
{
  int several;
  const script_file *f = find_command_file(s, p, n, level, &several);
  unsigned k;
  if (!f || several) return 0;
  for (k = 0; k < f->cmd.alias_count; k++) if (same_word(f->cmd.aliases[k], p, n)) return 1;
  return same_word(f->cmd.name, p, n);
}

/* ":smiles" is ":" and "smiles", unless some command is called ":smiles". */
static int stands_alone(script *s, const char *p, size_t n, size_t max, int64_t level)
{
  if (n < 2 || (p[0] >= '0' && p[0] <= '9') || (p[0] >= 'a' && p[0] <= 'z') || p[0] <= ' ' || p[0] >= 127) return 0;
  return is_command(s, p, 1, level) && (n == max || !is_command(s, p, n, level));
}

/* "sou" is south, although it could become southeast. */
static int verb_direction(const command *c, const char *p, size_t n)
{
  const str *best = NULL;
  unsigned k;
  if (dir_parse(p, n) != DIR_NONE) return dir_parse(p, n);
  for (k = 0; k <= c->alias_count; k++) {
    const str *a = k ? c->aliases[k - 1] : c->name;
    if (begins(a, p, n) && dir_parse(a->data, a->len) != DIR_NONE && (!best || a->len < best->len)) best = a;
  }
  return best ? dir_parse(best->data, best->len) : DIR_NONE;
}

typedef struct preparing { script *s; task *t; const script_file *f; const char *p; size_t n; size_t verb; const char *small; /* the verb in small letters */ } preparing;

/* Leaves function, character and arguments in the task's coroutine. */
static int prepare_command(lua_State *L)
{
  preparing *a = lua_touserdata(L, 1);
  task *t = a->t;
  size_t i = 0, count = 0, rest;
  int dir = DIR_NONE, args;
  t->co = lua_newthread(L);
  t->co_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  lua_rawgeti(L, LUA_REGISTRYINDEX, a->f->cmd.fn);
  push_proxy(L, P_CHARACTER, t->actor);
  lua_createtable(L, 0, 4);
  args = lua_gettop(L);
  push_escaped(L, a->p, a->verb);
  lua_setfield(L, args, "verb");
  rest = a->verb;
  while (rest < a->n && a->p[rest] == ' ') rest++;
  i = a->n;
  while (i > rest && a->p[i - 1] == ' ') i--;
  a->n = i;
  push_escaped(L, a->p + rest, a->n - rest);
  lua_setfield(L, args, "text");
  lua_newtable(L);
  for (i = rest; i < a->n; ) {
    size_t from = i;
    while (i < a->n && a->p[i] != ' ') i++;
    push_escaped(L, a->p + from, i - from);
    lua_rawseti(L, -2, (lua_Integer)++count);
    if (dir == DIR_NONE) dir = dir_parse(a->p + from, i - from);
    while (i < a->n && a->p[i] == ' ') i++;
  }
  lua_setfield(L, args, "words");
  if (dir == DIR_NONE) dir = verb_direction(&a->f->cmd, a->small, a->verb);
  if (dir != DIR_NONE) { lua_pushstring(L, dir_name(dir)); lua_setfield(L, args, "dir"); }
  lua_xmove(L, t->co, 3);
  t->nargs = 2;
  return 0;
}

static void take_error(script *s, lua_State *L, int top, const char *path, const char *what)
{
  size_t n = 0;
  const char *z = lua_gettop(L) > top ? lua_tolstring(L, top + 1, &n) : NULL;
  if (z) note_error(s, path, what, z, n); else note_error(s, path, what, "no memory for the message", 25);
  lua_settop(L, top);
}

#define WHAT_MAX 100

static const char *task_what(const task *t, char out[WHAT_MAX])
{
  if (t->kind == TASK_CHARGEN) (void)snprintf(out, WHAT_MAX, "character generation");
  else (void)snprintf(out, WHAT_MAX, "a %s of #%lu", t->kind == TASK_STARTED ? "task" : "command", UL(t->actor));
  return out;
}

static const char *event_what(const script *s, const event *e, char out[WHAT_MAX])
{
  const str *a = activity_name(s->w, e->activity);
  int n = sprintf(out, "%s %.*s", e->request ? "request" : "fact", a ? (int)(a->len < 40 ? a->len : 40) : 10, a ? a->data : "of no name");
  if (e->subject) n += sprintf(out + n, " of #%lu", UL(e->subject));
  if (e->actor && e->actor != e->subject) (void)sprintf(out + n, " by #%lu", UL(e->actor));
  return out;
}

/* Finds the command in a line and makes the task ready to run it. */
static err command_of(script *s, task *t, const char *line, size_t n, int *known)
{
  char verb[64 + 1];                                      /* one more shows that it is too long */
  size_t i = 0, len;
  int several;
  const container *c = world_container(s->w, t->actor);
  preparing a;
  const script_file *f;
  err e;
  int64_t level;
  *known = 0;
  if (!c) return ERR_NOT_FOUND;
  level = c->player ? c->player->level : 0;
  while (n > 0 && *line == ' ') { line++; n--; }
  while (i < n && line[i] != ' ' && i < sizeof verb) {
    verb[i] = line[i] >= 'A' && line[i] <= 'Z' ? (char)(line[i] + 32) : line[i];
    i++;
  }
  len = i;
  if (len == 0 || verb[0] == '@') return ERR_OK;
  if (stands_alone(s, verb, len, sizeof verb, level)) len = 1;
  if (len == sizeof verb) return ERR_OK;
  f = find_command_file(s, verb, len, level, &several);
  if (!f) return ERR_OK;
  if (several) { *known = 2; return ERR_OK; }
  *known = 1;
  (void)snprintf(t->path, sizeof t->path, "%s", f->path);
  a.s = s;
  a.t = t;
  a.f = f;
  a.p = line;
  a.n = n;
  a.verb = len;
  a.small = verb;
  limits_begin(s);
  {
    int top = lua_gettop(s->L);
    char what[WHAT_MAX];
    e = script_protected(s, s->L, prepare_command, &a);
    if (e != ERR_OK) take_error(s, s->L, top, f->path, task_what(t, what));
  }
  limits_end(s);
  return e;
}

/* Running one piece of a task ---------------------------------------------- */

typedef struct running { script *s; task *t; int status, results; } running;

static int trace_error(lua_State *L)
{
  const script *s = script_of(L);
  lua_State *co = lua_touserdata(L, 1);
  const char *msg = lua_type(co, -1) == LUA_TSTRING ? lua_tostring(co, -1) : NULL;
  if (!msg) {
    if (!lua_checkstack(co, 1)) return 0;
    lua_pushvalue(co, -1);
    lua_xmove(co, L, 1);
    msg = lua_pushfstring(L, "(the error is %s, not text)", shown(L, lua_gettop(L)));
  }
  /* It hit something else in the same moment: the log is to say why it really ended. */
  if (s->tripped && !strstr(msg, "stopped: ")) {
    size_t n = strlen(msg);
    lua_pushlstring(L, msg, n < 200 ? n : 200);            /* the log cuts long lines */
    msg = lua_pushfstring(L, "%s; stopped: %s", lua_tostring(L, -1), s->trip_text);
  }
  traceback(L, co, msg, 0);
  lua_setfield(L, LUA_REGISTRYINDEX, "mud.error");
  return 0;
}

static void note_task_error(script *s, const task *t)
{
  int top = lua_gettop(s->L);
  size_t n;
  const char *z;
  char what[WHAT_MAX];
  (void)task_what(t, what);
  s->left_command = s->left_handler = s->steps.left = 1000000;
  if (script_protected(s, s->L, trace_error, t->co) == ERR_OK && lua_checkstack(s->L, 2) &&
      lua_getfield(s->L, LUA_REGISTRYINDEX, "mud.error") == LUA_TSTRING) {
    z = lua_tolstring(s->L, -1, &n);
    note_error(s, t->path, what, z, n);
  } else if (lua_type(t->co, -1) == LUA_TSTRING) {
    z = lua_tolstring(t->co, -1, &n);
    note_error(s, t->path, what, z, n);
  }
  lua_settop(s->L, top);
}

static err resume_it(void *ctx)
{
  running *r = ctx;
  script *s = r->s;
  task *t = r->t;
  s->yielded = WAIT_NONE;
  s->cur = t->co;
  hook_on(s, t->co);
  r->status = lua_resume(t->co, s->L, t->nargs, &r->results);
  s->cur = s->L;
  hook_on(s, s->L);
  lua_sethook(t->co, NULL, 0, 0);
  t->nargs = 0;
  if (r->status == LUA_OK) return ERR_OK;
  if (r->status == LUA_YIELD) return s->yielded == WAIT_NONE ? ERR_SCRIPT : ERR_OK;
  if (r->status == LUA_ERRMEM) trip(s, 2, "there is no memory left for scripts");
  note_task_error(s, t);
  return ERR_SCRIPT;
}

/* session_id is that of a character being made, which has no owner yet. */
static void charge(script *s, uint64_t who, uint64_t session_id, const char *path, uint64_t us, int failed)
{
  script_file *f = find_file(&s->files, path);
  session *se = session_id ? term_session(s, session_id | TERM_SESSION) : NULL;
  if (f) { f->runs++; f->used_us += us; f->errors += failed != 0; }
  if (se) session_charge(se, s->cfg, us, time_mono_ms());
  if (who && s->hooks.charge) s->hooks.charge(s->hooks.ctx, who, us);
}

static void sorry(script *s, const task *t)
{
  uint64_t whom = t->kind == TASK_CHARGEN ? t->actor | TERM_SESSION : t->actor;
  session *se = term_session(s, whom);
  if (se) session_tell_z(se, "Something went wrong with that. It has been written down for the staff.");
}

/* What chargen() returned is on top of its coroutine. */
static int read_chargen(lua_State *L)
{
  task *t = lua_touserdata(L, 1);
  script *s = script_of(L);
  chargen_result *m = &s->made;
  size_t n, i;
  const char *z, *why;
  char name[PLAYER_NAME_MAX];
  lua_Integer v[3];
  static const char *const axes[] = { "x", "y", "z" }, *const names[] = { "name", "start", "version", "carries", NULL };
  err e;
  if (!lua_istable(t->co, -1)) return luaL_error(L, "chargen must return a table with name, start and carries");
  lua_pushvalue(t->co, -1);
  lua_xmove(t->co, L, 1);
  only_options(L, 2, names, "what chargen returns");
  if (lua_getfield(L, 2, "name") != LUA_TSTRING) return luaL_error(L, "chargen must return a name");
  z = lua_tolstring(L, -1, &n);
  if (!player_name_fix(z, n, name)) return luaL_error(L, "'%s' cannot be the name of a character", shown(L, -1));
  m->name = str_new(name, n);
  if (!m->name) return raise_err(L, ERR_NOMEM, "cannot create the character");
  if (lua_getfield(L, 2, "start") != LUA_TTABLE) return luaL_error(L, "chargen must return start = { x =, y =, z = }");
  for (i = 0; i < 3; i++) {
    if (lua_getfield(L, 4, axes[i]) == LUA_TNIL && i == 2) v[i] = 0;
    else if (!lua_isinteger(L, -1)) return luaL_error(L, "start.%s must be a whole number", axes[i]);
    else v[i] = lua_tointeger(L, -1);
    if (v[i] < -WORLD_XY_LIMIT || v[i] >= WORLD_XY_LIMIT) return luaL_error(L, "start is outside the world");
  }
  m->start.x = (int32_t)v[0];
  m->start.y = (int32_t)v[1];
  m->start.z = (int32_t)v[2];
  if (!location_valid(&m->start)) return luaL_error(L, "start is outside the world");
  lua_settop(L, 2);
  m->version = s->char_version;
  if (lua_getfield(L, 2, "version") != LUA_TNIL) {
    if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 0 || lua_tointeger(L, -1) > 1000000000) return luaL_error(L, "version must be a whole number");
    m->version = (uint32_t)lua_tointeger(L, -1);
  }
  (void)lua_getfield(L, 2, "carries");
  e = to_supplies(L, 4, &m->supplies, &m->supply_count, &why);
  if (e != ERR_OK) return luaL_error(L, "carries %s", e == ERR_NOMEM ? err_text(e) : why);
  for (i = 0; i < m->supply_count; i++) {
    const object *o = object_find(s->w, m->supplies[i].object->data, m->supplies[i].object->len);
    if (!o || !o->has_def) {
      lua_pushlstring(L, m->supplies[i].object->data, m->supplies[i].object->len);
      return luaL_error(L, "carries names an object that does not exist: '%s'", shown(L, -1));
    }
  }
  return 0;
}

static void free_made(script *s)
{
  object_def d;
  memset(&d, 0, sizeof d);
  str_unref(s->made.name);
  d.supplies = s->made.supplies;
  d.supply_count = s->made.supply_count;
  object_def_free(&d);
  memset(&s->made, 0, sizeof s->made);
}

/* Runs a task until it ends or waits. The task may be gone afterwards. */
static err run_task(script *s, task *t)
{
  running r;
  err e;
  uint64_t from = time_mono_us();
  uint64_t owner = t->owner, id = t->actor, session_id = t->kind == TASK_CHARGEN ? t->actor : 0;
  chargen_done done = NULL;
  void *done_ctx = t->done_ctx;
  char path[128], what[WHAT_MAX];
  int good = 0;
  memcpy(path, t->path, sizeof path);
  (void)task_what(t, what);
  r.s = s;
  r.t = t;
  r.status = LUA_OK;
  r.results = 0;
  limits_begin(s);
  s->task = t;
  e = world_command(s->w, t->kind == TASK_CHARGEN ? 0 : t->actor, owner, resume_it, &r);
  s->task = NULL;
  if (e != ERR_OK && (r.status == LUA_OK || r.status == LUA_YIELD)) {
    char text[120];
    (void)snprintf(text, sizeof text, "all of it was undone: %s", err_text(e));
    note_error(s, path, what, text, strlen(text));
  }
  if (e != ERR_OK) sorry(s, t);
  if (e == ERR_OK && r.status == LUA_YIELD && !t->dead) {
    untrip(s);
    if (s->yielded == WAIT_ANSWER) {
      session *se = term_session(s, s->ask_whom);
      question *q = s->ask;
      s->ask = NULL;
      if (se && q) {
        t->state = WAIT_ANSWER;
        t->asked = s->ask_whom;
        q->done = answered;
        q->ctx = s;
        q->tag = t->id;
        limits_end(s);
        console_ask(se, q);
        charge(s, owner, session_id, path, time_mono_us() - from, 0);
        return ERR_OK;
      }
      question_free(q);                                    /* nobody is there: it ends quietly */
    } else {
      t->state = WAIT_TIME;
      t->due_ms = s->w->now_ms + s->wait_ms;
      limits_end(s);
      charge(s, owner, session_id, path, time_mono_us() - from, 0);
      return ERR_OK;
    }
  }
  if (t->kind == TASK_CHARGEN && !(e == ERR_OK && (r.status == LUA_YIELD || t->dead))) {
    done = t->done;
    if (e == ERR_OK) {
      int top = lua_gettop(s->L);
      if (r.results == 0) lua_pushnil(t->co);
      if (r.results > 1) lua_pop(t->co, r.results - 1);    /* the first one counts, as in Lua */
      untrip(s);
      e = script_protected(s, s->L, read_chargen, t);
      if (e == ERR_OK) good = 1;
      else { take_error(s, s->L, top, path, what); sorry(s, t); }
    }
  }
  question_free(s->ask);
  s->ask = NULL;
  limits_end(s);
  drop_task(s, t);
  charge(s, owner, session_id, path, time_mono_us() - from, e != ERR_OK);
  if (done) done(done_ctx, id, good ? &s->made : NULL);
  free_made(s);
  return e;
}

err script_command(script *s, uint64_t who, const char *line, size_t n, int *known)
{
  task *t;
  const container *c = world_container(s->w, who);
  err e;
  *known = 0;
  if (!c) return ERR_NOT_FOUND;
  e = new_task(s, TASK_COMMAND, who, c->player ? who : 0, &t);
  if (e == ERR_LIMIT) {
    session *se = term_session(s, term_of(c));
    *known = 1;
    if (se) session_tell_z(se, "You are already doing too many things.");
    return e;
  }
  if (e != ERR_OK) return e;
  e = command_of(s, t, line, n, known);
  if (e != ERR_OK || *known != 1) { drop_task(s, t); return e; }
  return run_task(s, t);
}

static int prepare_answer(lua_State *L)
{
  const preparing *a = lua_touserdata(L, 1);
  push_escaped(L, a->p, a->n);
  lua_xmove(L, a->t->co, 1);
  return 0;
}

/* A task that waited goes on. */
static void go_on(script *s, task *t)
{
  if (t->kind == TASK_LINE) {
    int known;
    err e;
    str *line = t->line;
    t->line = NULL;
    t->kind = TASK_COMMAND;
    e = command_of(s, t, line->data, line->len, &known);
    str_unref(line);
    if (e == ERR_OK && known == 1) { (void)run_task(s, t); return; }
    if (e == ERR_OK) {
      session *se = term_session(s, t->actor);
      if (se) session_tell_z(se, known == 2 ? WHICH_COMMAND : "Unknown command.");
    }
    drop_task(s, t);
    return;
  }
  if (t->asked) {
    int top = lua_gettop(s->L);
    str *a = t->answer;
    session *se = term_session(s, t->asked);
    if (se && se->answering == t->id) se->answering = 0;
    t->answer = NULL;
    t->asked = 0;
    if (a) {
      preparing p;
      char what[WHAT_MAX];
      memset(&p, 0, sizeof p);
      p.t = t;
      p.p = a->data;
      p.n = a->len;
      limits_begin(s);
      if (script_protected(s, s->L, prepare_answer, &p) != ERR_OK) {
        take_error(s, s->L, top, t->path, task_what(t, what));
        limits_end(s);
        str_unref(a);
        drop_task(s, t);
        return;
      }
      limits_end(s);
      str_unref(a);
    } else lua_pushnil(t->co);
    t->nargs = 1;
  }
  (void)run_task(s, t);
}

/* The player it is charged to has used too much time. */
static int on_hold(script *s, const task *t)
{
  if (t->kind == TASK_CHARGEN) {
    const session *se = term_session(s, t->actor | TERM_SESSION);
    return se && session_held(se, time_mono_ms());
  }
  return t->owner && s->hooks.may_run && !s->hooks.may_run(s->hooks.ctx, t->owner);
}

unsigned script_run_ready(script *s, uint64_t slice_us)
{
  link held;
  unsigned ran = 0;
  uint64_t end = time_mono_us() + slice_us;
  uint64_t newest = s->next_task;
  link_init(&held);
  while (!link_empty(&s->ready) && time_mono_us() < end) {
    task *t = LINK_OWNER(task, ready, s->ready.next);
    link_remove(&t->ready);
    /* Those started from now on wait for the next round. */
    if (t->id >= newest || on_hold(s, t)) {
      /* Somebody else who answered it need not wait for the one it belongs to. */
      session *se = t->asked && t->asked != t->owner && t->kind != TASK_CHARGEN ? term_session(s, t->asked) : NULL;
      if (se && se->answering == t->id) se->answering = 0;
      link_add(&held, &t->ready);
      continue;
    }
    t->state = WAIT_NONE;
    session_log(term_session(s, t->kind == TASK_CHARGEN ? t->actor | TERM_SESSION : t->actor));
    go_on(s, t);
    session_log(NULL);
    ran++;
  }
  while (!link_empty(&held)) {
    link *l = held.next;
    link_remove(l);
    link_add(&s->ready, l);
  }
  return ran;
}

int script_is_ready(const script *s) { return !link_empty(&s->ready); }

int script_is_busy(const script *s, uint64_t char_id)
{
  const link *l;
  for (l = s->ready.next; l != &s->ready; l = l->next) {
    const task *t = LINK_OWNER(const task, ready, l);
    if (t->kind != TASK_CHARGEN && t->actor == char_id) return 1;
  }
  return 0;
}

void script_tick(script *s)
{
  link *l = s->tasks.next;
  while (l != &s->tasks) {
    task *t = LINK_OWNER(task, all, l);
    l = l->next;
    if (t->state == WAIT_TIME && t->due_ms <= s->w->now_ms) make_ready(s, t);
  }
}

void script_player_left(script *s, uint64_t char_id)
{
  link *l = s->tasks.next;
  while (l != &s->tasks) {
    task *t = LINK_OWNER(task, all, l);
    l = l->next;
    if (t->kind != TASK_CHARGEN && (t->actor == char_id || t->asked == char_id)) drop_task(s, t);
  }
}

void script_task_counts(const script *s, size_t *waiting, size_t *ready)
{
  const link *l;
  *waiting = *ready = 0;
  for (l = s->tasks.next; l != &s->tasks; l = l->next)
    if (LINK_OWNER(const task, all, l)->state == WAIT_READY) ++*ready; else ++*waiting;
}

/* Timers ------------------------------------------------------------------- */

typedef struct firing { world *w; ref *r; } firing;
static err fire(void *ctx) { firing *f = ctx; return timer_fire(f->w, f->r); }
static err silence(void *ctx) { firing *f = ctx; return ref_timer(f->w, &f->r, 0); }
/* A shortage of memory may be over soon, and then nothing is wrong with it. */
static err again_later(void *ctx) { firing *f = ctx; return ref_timer(f->w, &f->r, f->w->now_ms + 10000u); }

unsigned script_run_timers(script *s, uint64_t slice_us)
{
  world *w = s->w;
  unsigned ran = 0;
  uint64_t end = time_mono_us() + slice_us;
  firing f;
  f.w = w;
  while ((f.r = timer_first(w)) != NULL && f.r->due_ms <= w->now_ms) {
    uint64_t from = time_mono_us(), by = f.r->timer_by, id = f.r->by_id.id;
    char text[160], what[WHAT_MAX];
    err e;
    if (from >= end) break;
    limits_begin(s);
    e = world_command(w, 0, by, fire, &f);
    limits_end(s);
    if (e != ERR_OK) {
      /* All of it was undone, the timer too: without this it would be due again. */
      (void)snprintf(text, sizeof text, "the timer of reference %lu was undone: %s", UL(id), err_text(e));
      (void)snprintf(what, sizeof what, "the timer of #%lu", UL(id));
      note_error(s, "", what, text, strlen(text));
      f.r = world_ref(w, id);
      if (f.r && (e != ERR_NOMEM || world_command(w, 0, by, again_later, &f) != ERR_OK)) (void)world_command(w, 0, 0, silence, &f);
    }
    if (by && s->hooks.charge) s->hooks.charge(s->hooks.ctx, by, time_mono_us() - from);
    ran++;
  }
  return ran;
}

/* Handlers ----------------------------------------------------------------- */

typedef struct handling { script *s; const listener *l; uint64_t self, serial; } handling;

static int handle(lua_State *L)
{
  const handling *h = lua_touserdata(L, 1);
  lua_rawgeti(L, LUA_REGISTRYINDEX, h->l->fn);
  push_proxy(L, P_REF, h->self);
  push_proxy(L, P_EVENT, h->serial);
  lua_call(L, 2, 0);
  return 0;
}

/* Whether the trace is on and is about this. self is 0 when nobody listens. */
static int traces(script *s, const event *e, uint64_t self)
{
  uint64_t id = s->trace_id;
  if (!s->trace_fn) return 0;
  if (time_mono_ms() > s->trace_until) { s->trace_fn = NULL; return 0; }
  return self == id || e->actor == id || e->subject == id || e->origin == id;
}

static void trace(script *s, const event *e, const char *fate)
{
  char line[400], what[WHAT_MAX];
  (void)snprintf(line, sizeof line, "%s: %.290s", event_what(s, e, what), fate);
  s->trace_fn(s->trace_ctx, line, strlen(line));
}

void trace_unheard(void *ctx, const event *e)
{
  if (traces(ctx, e, 0)) trace(ctx, e, "nobody listens");
}

/* did: how many changes, messages and new events came from it. */
static void trace_heard(script *s, const object *o, uint64_t self, const event *e, err r, size_t did)
{
  char fate[260], deeds[40];
  if (!traces(s, e, self)) return;
  if (did) (void)sprintf(deeds, "did %lu thing%s", UL(did), did == 1 ? "" : "s"); else strcpy(deeds, "did nothing");
  (void)snprintf(fate, sizeof fate, "%.*s #%lu heard it at distance %u, depth %u, and %s%s", (int)o->name->len, o->name->data, UL(self), e->distance, e->depth,
                 r == ERR_OK ? deeds : "failed", e->cancelled ? "; it is cancelled" : "");
  trace(s, e, fate);
}

err run_handler(void *ctx, object *o, const listener *l, uint64_t self, event *e)
{
  script *s = ctx;
  script_file *f = o->def.script;
  lua_State *L = s->cur;
  int top = lua_gettop(L);
  long left = s->left_handler;
  live_event live;
  handling h;
  uint64_t from;
  size_t done;
  char what[WHAT_MAX];
  err r;
  if (!f || f->disabled) return ERR_OK;
  (void)script_work(s, 1000);                              /* short ones may never reach a hook */
  from = time_mono_us();
  live.serial = ++s->next_event;
  live.e = e;
  live.up = s->events;
  s->events = &live;
  h.s = s;
  h.l = l;
  h.self = self;
  h.serial = live.serial;
  done = s->w->log.count;
  s->handler_depth++;
  s->left_handler = (long)s->cfg->v[CFG_SCRIPT_HANDLER_INSTR];
  r = script_protected(s, L, handle, &h);
  if (r != ERR_OK) { f->errors++; take_error(s, L, top, f->path, event_what(s, e, what)); }
  s->left_handler = left;                                  /* the one outside goes on where it was */
  s->handler_depth--;
  s->events = live.up;
  if (s->tripped == 1) {                                   /* only this handler had to stop */
    untrip(s);
    hook_on(s, L);
  }
  f->runs++;
  f->used_us += time_mono_us() - from;
  trace_heard(s, o, self, e, r, s->w->log.count > done ? s->w->log.count - done : 0);
  return r;
}

/* The prompt and migrate --------------------------------------------------- */

typedef struct plain { script *s; int fn; uint64_t who; int64_t from; buffer *out; int top; const char *path; } plain;

static int plain_body(lua_State *L)
{
  const plain *p = lua_touserdata(L, 1);
  lua_rawgeti(L, LUA_REGISTRYINDEX, p->fn);
  push_proxy(L, P_CHARACTER, p->who);
  if (p->out) lua_call(L, 1, 1);
  else { lua_pushinteger(L, (lua_Integer)p->from); lua_call(L, 2, 0); }
  if (p->out) {
    size_t n;
    const char *z = luaL_checklstring(L, -1, &n);
    buf_add(p->out, z, n);
  }
  return 0;
}

static err plain_run(void *ctx)
{
  plain *p = ctx;
  int top = lua_gettop(p->s->L);
  err e = script_protected(p->s, p->s->L, plain_body, p);
  if (e != ERR_OK) take_error(p->s, p->s->L, top, p->path, p->out ? "the prompt" : "migrate");
  return e;
}

static err run_plain(script *s, int fn, const char *path, uint64_t who, int64_t from, buffer *out)
{
  plain p;
  uint64_t start = time_mono_us();
  err e;
  p.s = s;
  p.fn = fn;
  p.who = who;
  p.from = from;
  p.out = out;
  p.path = path;
  limits_begin(s);
  e = world_command(s->w, who, who, plain_run, &p);
  limits_end(s);
  charge(s, who, 0, path, time_mono_us() - start, e != ERR_OK);
  return e;
}

err script_prompt(script *s, uint64_t who, buffer *out)
{
  const script_file *f = find_file(&s->files, "prompt.lua");
  if (!f || f->disabled || f->fn_prompt == LUA_NOREF) return ERR_NOT_FOUND;
  return run_plain(s, f->fn_prompt, f->path, who, 0, out);
}

uint32_t script_char_version(const script *s) { return s->char_version; }

err script_migrate(script *s, uint64_t who, uint32_t from)
{
  const script_file *f = find_file(&s->files, "chargen.lua");
  if (!f || f->disabled || f->fn_migrate == LUA_NOREF) return ERR_NOT_FOUND;
  return run_plain(s, f->fn_migrate, f->path, who, from, NULL);
}

/* Character generation ----------------------------------------------------- */

static int prepare_chargen(lua_State *L)
{
  preparing *a = lua_touserdata(L, 1);
  a->t->co = lua_newthread(L);
  a->t->co_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  lua_rawgeti(L, LUA_REGISTRYINDEX, a->f->fn_chargen);
  push_proxy(L, P_SESSION, a->t->actor);
  lua_xmove(L, a->t->co, 2);
  a->t->nargs = 1;
  return 0;
}

err script_chargen(script *s, uint64_t session_id, chargen_done done, void *ctx)
{
  const script_file *f = find_file(&s->files, "chargen.lua");
  preparing a;
  task *t;
  int top = lua_gettop(s->L);
  err e;
  if (!f || f->disabled || f->fn_chargen == LUA_NOREF) return ERR_NOT_FOUND;
  e = new_task(s, TASK_CHARGEN, session_id, 0, &t);
  if (e != ERR_OK) return e;
  (void)snprintf(t->path, sizeof t->path, "%s", f->path);
  t->done = done;
  t->done_ctx = ctx;
  memset(&a, 0, sizeof a);
  a.s = s;
  a.t = t;
  a.f = f;
  limits_begin(s);
  e = script_protected(s, s->L, prepare_chargen, &a);
  if (e != ERR_OK) take_error(s, s->L, top, f->path, "character generation");
  limits_end(s);
  if (e != ERR_OK) { drop_task(s, t); return e; }
  (void)run_task(s, t);                                    /* done hears how it ended */
  return ERR_OK;
}

void script_chargen_end(script *s, uint64_t session_id)
{
  link *l = s->tasks.next;
  while (l != &s->tasks) {
    task *t = LINK_OWNER(task, all, l);
    l = l->next;
    if (t->kind == TASK_CHARGEN && t->actor == session_id) drop_task(s, t);
  }
}

/* start, wait, run --------------------------------------------------------- */

typedef struct starting { script *s; task *t; } starting;

static void start_back(void *ctx, void *payload) { starting *u = payload; (void)ctx; drop_task(u->s, u->t); }

static void start_now(void *ctx, void *payload)
{
  starting *u = payload;
  (void)ctx;
  make_ready(u->s, u->t);
}

/* A task that is ready once the running command is final. */
static task *later(lua_State *L, int kind, uint64_t actor, uint64_t owner, int co_ref, str *line)
{
  static const undo_ops ops = { start_back, start_now };
  script *s = script_of(L);
  starting *u;
  task *t;
  err e = new_task(s, kind, actor, owner, &t);
  if (e == ERR_OK) {
    t->co_ref = co_ref;
    t->line = line;
    u = world_undo(s->w, &ops, sizeof *u);
    if (!u) { t->co_ref = LUA_NOREF; t->line = NULL; drop_task(s, t); e = ERR_NOMEM; }
    else { u->s = s; u->t = t; }
  }
  if (e != ERR_OK) {
    luaL_unref(L, LUA_REGISTRYINDEX, co_ref);
    str_unref(line);
    raise_err(L, e, "cannot start another task");
  }
  return t;
}

static int g_start(lua_State *L)
{
  const world *w = need_world(L);
  int n = lua_gettop(L), ref;
  lua_State *co;
  task *t;
  lua_Debug ar;
  luaL_checktype(L, 1, LUA_TFUNCTION);
  co = lua_newthread(L);
  ref = luaL_ref(L, LUA_REGISTRYINDEX);
  if (n > 100 || !lua_checkstack(co, n + 4)) { luaL_unref(L, LUA_REGISTRYINDEX, ref); return luaL_error(L, "too many arguments"); }
  t = later(L, TASK_STARTED, w->actor, w->charge_to, ref, NULL);
  t->co = co;
  t->nargs = n - 1;
  if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "S", &ar)) (void)snprintf(t->path, sizeof t->path, "%.120s", ar.short_src);
  lua_xmove(L, co, n);
  return 0;
}

static int waited(lua_State *L, int status, lua_KContext ctx) { (void)L; (void)status; (void)ctx; return 0; }

static int g_wait(lua_State *L)
{
  script *s = script_of(L);
  lua_Number sec = luaL_optnumber(L, 1, 0);
  if (!(sec >= 0 && sec <= 86400)) return luaL_argerror(L, 1, "must be 0 to 86400 seconds; use a timer for longer");
  need_wait(L);
  s->yielded = WAIT_TIME;
  s->wait_ms = (uint64_t)(sec * 1000.0);
  return lua_yieldk(L, 0, 0, waited);
}

static int char_run(lua_State *L)
{
  const container *c = check_character(L, 1);
  size_t n;
  const char *z = luaL_checklstring(L, 2, &n);
  str *line;
  while (n > 0 && *z == ' ') { z++; n--; }
  while (n > 0 && z[n - 1] == ' ') n--;
  if (n == 0) { lua_settop(L, 1); return 1; }
  if (*z == '@') return luaL_error(L, "scripts cannot run administration commands");
  if (memchr(z, '\n', n) || memchr(z, '\r', n)) return luaL_error(L, "run needs a single line");
  if (n > (size_t)script_of(L)->cfg->v[CFG_INPUT_LINE_MAX]) return luaL_error(L, "the line is too long");
  line = str_in(MEM_GENERAL, z, n);
  if (!line) return raise_err(L, ERR_NOMEM, "cannot run it");
  (void)later(L, TASK_LINE, c->by_id.id, term_of(c), LUA_NOREF, line);
  lua_settop(L, 1);
  return 1;
}

static int w_commands(lua_State *L)
{
  const script *s = script_of(L);
  int64_t level = 0;
  size_t i;
  unsigned k;
  lua_Integer n = 0;
  if (!lua_isnoneornil(L, 1)) { const container *c = check_character(L, 1); level = c->player ? c->player->level : 0; }
  lua_newtable(L);
  for (i = 0; i < s->files.count; i++) {
    const script_file *f = s->files.v[i];
    if (f->kind != FILE_COMMAND || f->disabled || f->cmd.level > level) continue;
    lua_createtable(L, 0, 4);
    lua_pushlstring(L, f->cmd.name->data, f->cmd.name->len);
    lua_setfield(L, -2, "name");
    if (f->cmd.help) { lua_pushlstring(L, f->cmd.help->data, f->cmd.help->len); lua_setfield(L, -2, "help"); }
    lua_pushinteger(L, (lua_Integer)f->cmd.level);
    lua_setfield(L, -2, "level");
    lua_newtable(L);
    for (k = 0; k < f->cmd.alias_count; k++) {
      lua_pushlstring(L, f->cmd.aliases[k]->data, f->cmd.aliases[k]->len);
      lua_rawseti(L, -2, (lua_Integer)k + 1);
    }
    lua_setfield(L, -2, "aliases");
    lua_rawseti(L, -2, ++n);
  }
  return 1;
}

void open_tasks(lua_State *L)
{
  static const luaL_Reg fns[] = { { "start", g_start }, { "wait", g_wait }, { NULL, NULL } };
  luaL_setfuncs(L, fns, 0);
  lua_getfield(L, -1, "world");
  lua_pushcfunction(L, w_commands);
  lua_setfield(L, -2, "commands");
  lua_pop(L, 1);
}

void add_tasks(lua_State *L, int methods)
{
  lua_pushcfunction(L, char_run);
  lua_setfield(L, methods, "run");
}
