/* SPDX-License-Identifier: GPL-2.0-only */
/* Saving and loading the world: what is damaged, late, full or killed. */
#define _DARWIN_C_SOURCE   /* macOS hides MAP_ANONYMOUS from strict POSIX */
#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#define link link_in_unistd                    /* the world has a link of its own */
#include <unistd.h>
#undef link

#include "place.h"

#include "sqlite3.h"

#include "blob.h"
#include "codec.h"
#include "fault.h"
#include "log.h"
#include "platform_time.h"

static char dir[600];
static buffer why;

static void prepare(void)
{
  buf_init(&why, MEM_GENERAL, 0);
  (void)snprintf(dir, sizeof dir, "%s", test_path("var"));
}

static void finish(void) { buf_free(&why); log_close(); }

static err open_again(place *p)
{
  err e;
  place_close(p);
  buf_clear(&why);
  e = place_open_stored(p, dir, &why);
  if (e != ERR_OK && !test_sweeping()) fprintf(stderr, "  %s: %.*s\n", err_text(e), (int)why.len, why.data ? why.data : "");
  return e;
}

/* What somebody with the sqlite3 program could do to the file. */
static void outside(const char *sql, const char *blob, size_t n)
{
  char file[700];
  sqlite3 *h;
  sqlite3_stmt *st;
  (void)snprintf(file, sizeof file, "%s/mud.db", dir);
  CHECK(sqlite3_open(file, &h) == SQLITE_OK);
  if (sqlite3_prepare_v2(h, sql, -1, &st, NULL) != SQLITE_OK) { fprintf(stderr, "  %s\n", sqlite3_errmsg(h)); CHECK(0); }
  if (blob) CHECK(sqlite3_bind_blob(st, 1, blob, (int)n, SQLITE_STATIC) == SQLITE_OK);
  CHECK(sqlite3_step(st) == SQLITE_DONE);
  CHECK(sqlite3_finalize(st) == SQLITE_OK && sqlite3_close(h) == SQLITE_OK);
}

/* The world as text -------------------------------------------------------- */

static err load_all(place *p)
{
  db_rows q;
  err e, got = ERR_OK;
  db_ask(&q, db_main(p->d), READ_ALL_CHUNKS);
  while ((e = db_next(&q)) == ERR_OK && got == ERR_OK) {
    location at;
    chunk *c;
    at.x = (int32_t)db_int(&q, 0) * CHUNK_SIDE;
    at.y = (int32_t)db_int(&q, 1) * CHUNK_SIDE;
    at.z = (int32_t)db_int(&q, 2);
    got = chunk_get(&p->w, &at, &c);
  }
  db_end(&q);
  return got != ERR_OK ? got : e == ERR_NOT_FOUND ? ERR_OK : e;
}

static int by_id(const void *a, const void *b)
{
  const idnode *x = *(idnode *const *)a, *y = *(idnode *const *)b;
  return x->id < y->id ? -1 : x->id > y->id;
}

static void write_ref(buffer *out, const ref *r)
{
  uint32_t i;
  buf_addf(out, "  %lu %s x%u spawned %u by %lu at %lu due %lu for %lu owns %lu", UL(r->by_id.id), r->obj->name->data, r->count,
           r->spawned, UL(r->spawner_id), UL(r->spawner_location), UL(r->due_ms), UL(r->timer_by), UL(r->owns ? r->owns->by_id.id : 0));
  for (i = 0; r->mods && i < r->mods->count; i++) buf_addf(out, " %s=%ld", r->mods->e[i].key.as.s->data, (long)r->mods->e[i].val.as.i);
  buf_add_c(out, '\n');
}

/* Everything that must survive, in a fixed order. */
static void describe(place *p, buffer *out)
{
  world *w = &p->w;
  idnode **all = malloc((w->containers.count + w->chunks.count + 1) * sizeof *all), *n;
  size_t count = 0, i;
  int k;
  buf_init(out, MEM_GENERAL, 0);
  CHECK(all != NULL);
  for (n = idmap_next(&w->containers, NULL); n; n = idmap_next(&w->containers, n)) all[count++] = n;
  qsort(all, count, sizeof *all, by_id);
  for (i = 0; i < count; i++) {
    const container *c = (const container *)(const void *)all[i];
    const ref *r;
    if (!c->first && !c->terrain && c->home) continue;
    buf_addf(out, "%lu kind %u of %lu v%u%s\n", UL(c->by_id.id), c->kind, UL(c->owner ? c->owner->by_id.id : 0), c->version, c->broken ? " broken" : "");
    if (c->terrain) write_ref(out, c->terrain);
    for (r = c->first; r; r = r->next) write_ref(out, r);
  }
  count = 0;
  for (n = idmap_next(&w->chunks, NULL); n; n = idmap_next(&w->chunks, n)) all[count++] = n;
  qsort(all, count, sizeof *all, by_id);
  for (i = 0; i < count; i++) {
    const chunk *c = (const chunk *)(const void *)all[i];
    unsigned a, used = 0;
    for (a = 0; a < CHUNK_LOCATIONS; a++) used += c->terrain[a] || c->region[a];
    if (used) buf_addf(out, "chunk %d %d %d: %lx %lx\n", c->cx, c->cy, c->cz, (unsigned long)crc32_of(c->terrain, sizeof c->terrain), (unsigned long)crc32_of(c->region, sizeof c->region));
  }
  for (k = 0; k < OBJECTS; k++) buf_addf(out, "%s %lu\n", p->o[k]->name->data, UL(p->o[k]->ref_total));
  for (k = 0; k < 2; k++) buf_addf(out, "player %lu at %d %d %d\n", UL(p->player[k].by_id.id), p->player[k].at.x, p->player[k].at.y, p->player[k].at.z);
  free(all);
  CHECK(buf_err(out) == ERR_OK);
}

static void check_same(const buffer *a, const buffer *b)
{
  size_t i = 0, line = 0;
  if (a->len == b->len && memcmp(a->data, b->data, a->len) == 0) return;
  while (i < a->len && i < b->len && a->data[i] == b->data[i]) { if (a->data[i] == '\n') line = i + 1; i++; }
  fprintf(stderr, "  before: %.200s\n  after: %.200s\n", a->data + line, b->data + line);
  CHECK(0);
}

static void check_stored(place *p)
{
  buffer report;
  err e;
  buf_init(&report, MEM_GENERAL, 0);
  e = store_check(db_main(p->d), &report);
  if (e != ERR_OK) { fprintf(stderr, "  %s\n%.*s", err_text(e), (int)report.len, report.data ? report.data : ""); if (!test_sweeping()) CHECK(0); }
  buf_free(&report);
}

/* Random changes ----------------------------------------------------------- */

static const location spots[] = {
  { 0, 0, 0 }, { -1, -1, 0 }, { 5, 5, 0 }, { 31, 31, 0 }, { 32, 31, 0 }, { 32, 32, 0 }, { -33, 3, 0 }, { 200, -200, 0 }, { 0, 0, -1 }, { 8388607, 8388607, 8191 }
};

static container *any_place(place *p)
{
  container *c;
  if (test_below(4) == 0) return p->player[test_below(2)].body;
  if (location_container(&p->w, &spots[test_below(ARRAY_LEN(spots))], &c) != ERR_OK) return NULL;
  while (c->refs && test_below(2)) {
    ref *r = c->first;
    uint64_t skip = test_below(c->refs);
    while (skip--) r = r->next;
    if (!r->owns) break;
    c = r->owns;
  }
  return c;
}

static ref *any_copy(place *p)
{
  container *c = any_place(p);
  ref *r = c ? c->first : NULL;
  uint64_t skip = c ? test_below(c->refs) : 0;
  while (r && skip--) r = r->next;
  return r;
}

/* The number of coins stands in world.data too, and is changed with them. */
static err note_coins(place *p)
{
  ref *data = world_ref(&p->w, WORLD_DATA_REF);
  err e = set_int(&p->w, &data, "coins", (int64_t)p->o[COIN]->ref_total);
  return e == ERR_OK ? set_int(&p->w, &data, "round", get_int(data, "round") + 1) : e;
}

static err change(void *ctx)
{
  place *p = ctx;
  world *w = &p->w;
  err e = ERR_OK;
  int n = 1 + (int)test_below(4);
  while (n-- && e == ERR_OK) {
    container *in = any_place(p);
    ref *r = any_copy(p), *made;
    location at = spots[test_below(ARRAY_LEN(spots))];
    if (!in) return ERR_NOMEM;
    at.x -= (int32_t)test_below(3);
    if (w->refs.count > 400 && r) { e = ref_delete(w, r); continue; }
    switch (test_below(12)) {
      case 0: case 1: e = ref_create(w, in, p->o[test_below(CLOCK + 1)], NULL, 1 + test_below(3), &made); break;
      case 2: if (r) e = ref_delete(w, r); break;
      case 3: case 4: case 5: if (r) e = ref_move(w, r, in); break;
      case 6: if (r) e = set_int(w, &r, test_below(2) ? "a" : "b", (int64_t)test_below(5)); break;
      case 7: if (r) e = ref_timer(w, &r, test_below(3) ? w->now_ms + test_below(100000) : 0); break;
      case 8: if (r && r->count == 1) e = ref_spawn(w, r, p->o[COIN], NULL, &made); break;
      case 9: e = location_set_terrain(w, &at, p->o[test_below(2) ? WALL : FLOOR], NULL);
              if (e == ERR_OK && test_below(2)) { e = location_terrain_ref(w, &at, &made); if (e == ERR_OK) e = set_int(w, &made, "a", (int64_t)test_below(9)); } break;
      case 10: e = location_set_region(w, &at, test_below(3) ? p->o[test_below(2) ? WALL : FLOOR] : NULL); break;
      default: e = pc_move(w, &p->player[test_below(2)], &at); break;
    }
    if (e == ERR_DEPTH || e == ERR_FULL || e == ERR_ARG || e == ERR_LIMIT) return e;       /* and all of it is taken back */
  }
  return e == ERR_OK ? note_coins(p) : e;
}

static void change_much(place *p, int times)
{
  while (times--) {
    err e = world_command(&p->w, 0, 0, change, p);
    if (e != ERR_OK && test_sweeping()) return;            /* a chunk could not be read, or there was no memory */
    if (e != ERR_OK && e != ERR_DEPTH && e != ERR_FULL && e != ERR_ARG && e != ERR_LIMIT) CHECK_OK(e);
  }
}

static int64_t noted(place *p, const char *what)
{
  const ref *data = world_ref(&p->w, WORLD_DATA_REF);
  int64_t v = data ? get_int(data, what) : -1;
  return v < 0 ? 0 : v;
}

/* Coming back -------------------------------------------------------------- */

static void t_round_trip(void)
{
  place p;
  buffer a, b;
  int i;
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  for (i = 0; i < 12; i++) {
    change_much(&p, 100);
    CHECK_OK(store_flush(&p.s, 20000));
    CHECK(!store_is_dirty(&p.s));
    check_stored(&p);
    CHECK_OK(load_all(&p));
    describe(&p, &a);
    CHECK_OK(open_again(&p));
    CHECK_OK(load_all(&p));
    describe(&p, &b);
    check_same(&a, &b);
    CHECK(noted(&p, "coins") == (int64_t)p.o[COIN]->ref_total || noted(&p, "round") == 0);
    buf_free(&a);
    buf_free(&b);
  }
  CHECK(noted(&p, "round") > 300);
  place_close(&p);
  finish();
}

/* Chunks come and go under a world that keeps changing. */
static void t_unload(void)
{
  place p;
  buffer a, b;
  unsigned gone = 0;
  int i;
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  for (i = 0; i < 600; i++) {
    change_much(&p, 1 + (int)test_below(6));
    p.w.now_ms += test_below(1000);
    if (test_below(3) == 0) { (void)store_save(&p.s); }
    if (test_below(3) == 0) (void)db_results(p.d);
    if (test_below(4) == 0) CHECK(db_wait_idle(p.d, 20000));
    gone += store_unload(&p.s, test_below(1500));
    if (i % 50 == 0) { char text[200]; if (!world_check(&p.w, text, sizeof text)) { fprintf(stderr, "  %s\n", text); CHECK(0); } }
  }
  CHECK(gone > 100);
  CHECK_OK(store_flush(&p.s, 20000));
  check_stored(&p);
  CHECK_OK(load_all(&p));
  describe(&p, &a);
  CHECK_OK(open_again(&p));
  CHECK_OK(load_all(&p));
  describe(&p, &b);
  check_same(&a, &b);
  buf_free(&a);
  buf_free(&b);
  place_close(&p);
  finish();
}

/* Never what is unsaved, what is on its way, or what is next to a player. */
static void t_keep(void)
{
  static const location far_away = { 200, -200, 0 }, near = { 40, 0, 0 };
  place p;
  uint64_t sword;
  ref *r;
  container *c;
  undo_mark m;
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  p.w.now_ms += 1000;
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &far_away, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[BAG], NULL, 1, &r));
  CHECK_OK(ref_create(&p.w, r->owns, p.o[COIN], NULL, 5, &r));
  CHECK_OK(location_container(&p.w, &near, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[COIN], NULL, 5, &r));
  world_commit(&p.w, m);
  p.w.now_ms += 1000000;
  CHECK_U(store_unload(&p.s, 0), 0);                       /* not saved */
  CHECK(chunk_loaded(&p.w, &far_away) != NULL);
  CHECK_OK(store_save(&p.s));
  CHECK_U(store_unload(&p.s, 0), 0);                       /* on its way */
  CHECK(db_wait_idle(p.d, 20000));
  /* A change deep inside, though the chunk itself is as it was. */
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &far_away, &c));
  CHECK_OK(ref_create(&p.w, c->first->owns, p.o[SWORD], NULL, 1, &r));
  sword = r->by_id.id;
  world_commit(&p.w, m);
  CHECK(!chunk_loaded(&p.w, &far_away)->dirty.next);
  p.w.now_ms += 1000000;
  (void)store_unload(&p.s, 1000);
  CHECK(chunk_loaded(&p.w, &far_away) != NULL);
  CHECK_OK(store_flush(&p.s, 20000));
  (void)store_unload(&p.s, 1000);
  CHECK(chunk_loaded(&p.w, &far_away) == NULL && chunk_loaded(&p.w, &near) != NULL);
  CHECK(world_ref(&p.w, sword) == NULL);
  CHECK_OK(location_container(&p.w, &far_away, &c));           /* all of it is there again */
  CHECK(c->refs == 1 && c->first->owns->refs == 2 && c->first->owns->first->count == 5);
  place_close(&p);
  finish();
}

/* Timers ------------------------------------------------------------------- */

/* The fuller the memory, the sooner and the more often idle parts go. */
static void t_short(void)
{
  static const location far_away = { 200, -200, 0 };
  static const unsigned long idle[] = { 1, 9999, 10001, 299999, 300001 }, ago[] = { 0, 99, 100, 999, 1000 }, percent[] = { 50, 74, 76, 86, 89, 101 };
  const size_t row = test_row();
  const unsigned long i = idle[row % 5], a = ago[row / 5 % 5], full = percent[row / 25];
  const unsigned long needs = full > 87 ? 0 : full > 75 ? 10000 : 300000, every = full > 87 ? 100 : 1000;
  place p;
  ref *r;
  container *c;
  undo_mark m;
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  CHECK_U(p.w.cfg->v[CFG_WORLD_UNLOAD_SEC], 300);
  p.w.now_ms = 1000000;
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &far_away, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[BAG], NULL, 1, &r));
  world_commit(&p.w, m);
  CHECK_OK(store_flush(&p.s, 20000));
  p.w.now_ms += i;
  mem_set_limit(MEM_WORLD, mem_used(MEM_WORLD) * 100 / full);
  store_tick(&p.s, p.s.looked_ms + a);
  if (!chunk_loaded(&p.w, &far_away) != (a >= every && i > needs)) { fprintf(stderr, "  %lu%% full, idle for %lu ms, looked %lu ms ago\n", full, i, a); CHECK(0); }
  mem_set_limit(MEM_WORLD, 0);
  CHECK_OK(location_container(&p.w, &far_away, &c));
  CHECK(c->first && c->first->obj == p.o[BAG]);
  place_close(&p);
  finish();
}

static unsigned heard;
static uint64_t heard_late;
static err on_heard(void *ctx, object *o, const listener *l, uint64_t self, event *e)
{
  (void)ctx; (void)o; (void)l; (void)self;
  if (e->activity == ACT_TIMER) { heard++; heard_late = e->late_ms; }
  return ERR_OK;
}

static err fire_due(void *ctx)
{
  world *w = ctx;
  ref *r = timer_first(w);
  return r && r->due_ms <= w->now_ms ? timer_fire(w, r) : ERR_NOT_FOUND;
}

static void t_timers(void)
{
  static const location far_away = { 200, -200, 0 };
  place p;
  ref *r;
  container *c;
  undo_mark m;
  uint64_t due, start;
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  p.w.now_ms = 1000000;
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &far_away, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[CLOCK], NULL, 1, &r));
  CHECK_OK(ref_timer(&p.w, &r, 1005000));
  CHECK_OK(ref_create(&p.w, p.player[0].body, p.o[BAG], NULL, 1, &r));
  CHECK_OK(ref_create(&p.w, r->owns, p.o[CLOCK], NULL, 1, &r));
  CHECK_OK(ref_timer(&p.w, &r, 1030000));
  world_commit(&p.w, m);
  CHECK_OK(store_flush(&p.s, 20000));
  p.w.now_ms = 1010000;
  /* Not here, so it does not run; once it is here, it runs once and knows how late. */
  CHECK(store_unload(&p.s, 5000) >= 1 && !chunk_loaded(&p.w, &far_away));
  p.w.run_handler = on_heard;
  CHECK(world_command(&p.w, 0, 0, fire_due, &p.w) == ERR_NOT_FOUND);
  p.w.now_ms = 1020000;
  CHECK_OK(location_container(&p.w, &far_away, &c));
  CHECK_OK(world_command(&p.w, 0, 0, fire_due, &p.w));
  CHECK(heard == 1 && heard_late == 15000);
  CHECK(world_command(&p.w, 0, 0, fire_due, &p.w) == ERR_NOT_FOUND);
  /* A player leaves with 10 seconds to go. That is still so an hour later. */
  pc_remove(&p.w, &p.player[0]);
  CHECK(timer_first(&p.w) == NULL);
  p.w.now_ms += 3000;
  CHECK_OK(store_flush(&p.s, 20000));
  player_forget(&p, 0);
  p.w.now_ms += 3600000;
  CHECK_OK(player_return(&p, 0));
  r = timer_first(&p.w);
  CHECK(r && r->due_ms - p.w.now_ms == 10000);
  /* Here when the server was killed: it rests from the last thing that was saved. */
  CHECK_OK(store_flush(&p.s, 20000));
  due = r->due_ms;
  start = p.w.now_ms;
  p.w.now_ms += 5000;                                      /* never saved */
  CHECK_OK(open_again(&p));
  CHECK(p.w.now_ms == start);
  r = timer_first(&p.w);
  CHECK(r && r->due_ms == due);
  /* Entering is taken back when the command fails, timers included. */
  pc_remove(&p.w, &p.player[0]);
  p.w.now_ms += 77;
  m = world_begin(&p.w);
  CHECK_OK(pc_enter(&p.w, &p.player[0], &p.player[0].at));
  CHECK(timer_first(&p.w) && timer_first(&p.w)->due_ms == due + 77);
  world_rollback(&p.w, m);
  facts_clear(&p.w);
  CHECK(timer_first(&p.w) == NULL && p.player[0].gone && p.player[0].left_ms == start);
  m = world_begin(&p.w);
  CHECK_OK(pc_enter(&p.w, &p.player[0], &p.player[0].at));
  world_commit(&p.w, m);
  facts_clear(&p.w);
  CHECK(timer_first(&p.w)->due_ms == due + 77);
  m = world_begin(&p.w);
  CHECK_OK(pc_leave(&p.w, &p.player[0]));
  CHECK(timer_first(&p.w) == NULL);
  CHECK(ref_create(&p.w, p.player[0].body, p.o[COIN], NULL, 1, &r) == ERR_NOT_FOUND);     /* nobody reaches it now */
  world_rollback(&p.w, m);
  facts_clear(&p.w);
  CHECK(timer_first(&p.w)->due_ms == due + 77 && !p.player[0].left_ms);
  p.w.run_handler = NULL;
  place_close(&p);
  finish();
}

/* Trouble ------------------------------------------------------------------ */

static unsigned troubles;
static void on_trouble(void *ctx, const char *text) { (void)ctx; CHECK(text[0]); troubles++; }

/* Thirty chunks in which no two locations are alike. */
static err much(void *ctx)
{
  place *p = ctx;
  location at;
  err e = ERR_OK;
  at.z = 5;
  for (at.y = 0; at.y < CHUNK_SIDE && e == ERR_OK; at.y++)
    for (at.x = 0; at.x < 30 * CHUNK_SIDE && e == ERR_OK; at.x++) e = location_set_terrain(&p->w, &at, p->o[at.x % 2 ? WALL : FLOOR], NULL);
  return e;
}

static void t_retry(void)
{
  place p;
  buffer a, b;
  int i;
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  p.s.trouble = on_trouble;
  change_much(&p, 30);
  p.w.facts_extra = 100000;
  CHECK_OK(world_command(&p.w, 0, 0, much, &p));
  CHECK_OK(db_test_max_pages(p.d, 1));                     /* as if the disk were full */
  CHECK(store_flush(&p.s, 0) == ERR_TIMEOUT);
  CHECK(db_wait_idle(p.d, 20000));
  CHECK(p.s.failed && troubles == 1);
  for (i = 0; i < 5; i++) {
    /* The game goes on, and nothing is thrown away meanwhile. */
    change_much(&p, 30);
    p.w.now_ms += 1000000;
    CHECK_U(store_unload(&p.s, 0), 0);
    CHECK(store_save(&p.s) == ERR_BUSY);
    store_tick(&p.s, p.s.retry_ms - 1);
    CHECK(p.s.failed && !p.s.in_flight);                   /* not yet */
    store_tick(&p.s, p.s.retry_ms);
    CHECK(!p.s.failed && p.s.in_flight);
    CHECK(db_wait_idle(p.d, 20000));
    CHECK(p.s.failed != NULL);
  }
  CHECK_U(troubles, 6);
  CHECK(store_flush(&p.s, 0) == ERR_FULL);
  CHECK_OK(db_test_max_pages(p.d, 0));
  CHECK_OK(store_flush(&p.s, 20000));
  CHECK(!p.s.failed && p.s.tries == 0);
  check_stored(&p);
  CHECK_OK(load_all(&p));
  describe(&p, &a);
  CHECK_OK(open_again(&p));
  CHECK_OK(load_all(&p));
  describe(&p, &b);
  check_same(&a, &b);
  buf_free(&a);
  buf_free(&b);
  place_close(&p);
  finish();
}

typedef struct placing { place *p; const char *object; location at; int fail; } placing;
static err place_it(void *ctx)
{
  placing *g = ctx;
  str *name = str_new(g->object, strlen(g->object));
  err e;
  CHECK(name != NULL);
  e = store_place(&g->p->s, "harbor", &g->at, name);
  str_unref(name);
  if (e == ERR_OK && g->fail) e = ERR_DENIED;
  return e;
}

static int was_placed(place *p, const char *map, const char *object, int32_t x)
{
  str *name = str_new(object, strlen(object));
  location at;
  int yes;
  CHECK(name != NULL);
  at.x = x;
  at.y = at.z = 0;
  yes = store_was_placed(&p->s, map, &at, name);
  str_unref(name);
  return yes;
}

static void t_placements(void)
{
  place p;
  placing g;
  int i;
  prepare();
  memset(&p, 0, sizeof p);
  memset(&g, 0, sizeof g);
  CHECK_OK(open_again(&p));
  g.p = &p;
  g.object = "coin";
  g.fail = 1;
  CHECK(world_command(&p.w, 0, 0, place_it, &g) == ERR_DENIED);
  CHECK(!was_placed(&p, "harbor", "coin", 0) && !p.s.placed_first && !store_is_dirty(&p.s));
  g.fail = 0;
  for (i = 0; i < 100; i++) { g.at.x = i; CHECK_OK(world_command(&p.w, 0, 0, place_it, &g)); }
  CHECK_OK(world_command(&p.w, 0, 0, place_it, &g));       /* twice is once */
  CHECK(was_placed(&p, "harbor", "coin", 99) && store_is_dirty(&p.s));
  CHECK_OK(store_save(&p.s));
  CHECK(was_placed(&p, "harbor", "coin", 99));             /* while it is on its way */
  g.at.x = 100;
  CHECK_OK(world_command(&p.w, 0, 0, place_it, &g));
  CHECK(db_wait_idle(p.d, 20000));
  CHECK(p.s.placed_first && !p.s.placed_first->next && store_is_dirty(&p.s));
  CHECK_OK(store_flush(&p.s, 20000));
  CHECK(!p.s.placed_first);
  CHECK_OK(open_again(&p));
  for (i = 0; i <= 100; i++) CHECK(was_placed(&p, "harbor", "coin", i));
  CHECK(!was_placed(&p, "harbor", "coin", 101) && !was_placed(&p, "harbor", "sword", 5) && !was_placed(&p, "docks", "coin", 5));
  place_close(&p);
  finish();
}

/* Damage ------------------------------------------------------------------- */

static err ignore_ref(void *ctx, unsigned at, const stored_ref *r) { (void)at; (void)r; ++*(unsigned *)ctx; return ERR_OK; }

static void fix_checksum(buffer *b)
{
  uint32_t crc = crc32_of(b->data + 12, b->len - 12), i;
  for (i = 0; i < 4; i++) b->data[8 + i] = (char)(unsigned char)(crc >> (8 * i));
}

/* Data whose checksum is right and whose contents are not, one lie at a time. */
#define KIND(k, n) ((uint64_t)(k) << 62 | (n))
#define A_LOCATION KIND(ID_TERRAIN, 5)
enum { M_COUNT = 1, M_SPAWNED = 2, M_OWNS = 4, M_SPAWNER = 8, M_TIMER = 16, M_MODS = 32, M_TERRAIN = 64 };
typedef struct made { int on_map; unsigned has; uint64_t id; unsigned obj, count; uint64_t owns, due; int mods, good; } made;
static const made mades[] = {
  { 0, 0, 5, 7, 0, 0, 0, 0, 1 }, { 0, 0, 0, 7, 0, 0, 0, 0, 0 }, { 0, 0, 5, 0, 0, 0, 0, 0, 0 }, { 0, 128, 5, 7, 0, 0, 0, 0, 0 }, { 1, 0, 5, 7, 0, 0, 0, 0, 1 }, { 1, 128, 5, 7, 0, 0, 0, 0, 0 },
  { 0, 0, KIND(ID_REGION, 5), 7, 0, 0, 0, 0, 0 }, { 0, 0, KIND(ID_LOCATION, 5), 7, 0, 0, 0, 0, 0 }, { 0, 0, A_LOCATION, 7, 0, 0, 0, 0, 0 }, { 1, 0, KIND(ID_REGION, 5), 7, 0, 0, 0, 0, 0 }, { 1, 0, KIND(ID_LOCATION, 5), 7, 0, 0, 0, 0, 0 }, { 1, 0, A_LOCATION, 7, 0, 0, 0, 0, 0 },
  { 0, M_COUNT, 5, 7, 0, 0, 0, 0, 0 }, { 0, M_COUNT, 5, 7, 1, 0, 0, 0, 1 }, { 0, M_COUNT, 5, 7, 2, 0, 0, 0, 1 }, { 0, M_COUNT, 5, 7, 0xffffffffu, 0, 0, 0, 1 },
  { 0, M_SPAWNED, 5, 7, 0, 0, 0, 0, 1 }, { 0, M_SPAWNER, 5, 7, 0, 0, 0, 0, 1 }, { 0, M_OWNS, 5, 7, 0, 9, 0, 0, 1 }, { 0, M_OWNS, 5, 7, 0, 0, 0, 0, 0 }, { 0, M_OWNS, 5, 7, 0, KIND(ID_LOCATION, 9), 0, 0, 0 }, { 0, M_OWNS, 5, 7, 0, KIND(ID_REGION, 9), 0, 0, 0 }, { 0, M_OWNS, 5, 7, 0, KIND(ID_TERRAIN, 9), 0, 0, 0 },
  { 0, M_TIMER, 5, 7, 0, 0, 1, 0, 1 }, { 0, M_TIMER, 5, 7, 0, 0, 0, 0, 0 }, { 0, M_MODS, 5, 7, 0, 0, 0, 1, 1 }, { 0, M_MODS, 5, 7, 0, 0, 0, 2, 0 }, { 0, M_MODS, 5, 7, 0, 0, 0, 0, 1 },
  { 0, M_COUNT | M_OWNS, 5, 7, 2, 9, 0, 0, 0 }, { 0, M_COUNT | M_OWNS, 5, 7, 1, 9, 0, 0, 1 }, { 0, M_COUNT | M_TIMER, 5, 7, 2, 0, 1, 0, 0 }, { 0, M_COUNT | M_TIMER, 5, 7, 1, 0, 1, 0, 1 }, { 0, M_COUNT | M_SPAWNER, 5, 7, 2, 0, 0, 0, 0 }, { 0, M_COUNT | M_SPAWNER, 5, 7, 1, 0, 0, 0, 1 },
  { 0, M_COUNT | M_SPAWNED, 5, 7, 2, 0, 0, 0, 0 }, { 0, M_COUNT | M_SPAWNED, 5, 7, 1, 0, 0, 0, 1 }, { 0, M_COUNT | M_MODS, 5, 7, 2, 0, 0, 1, 1 }, { 0, M_COUNT | M_MODS, 5, 7, 2, 0, 0, 2, 0 },
  { 0, M_TERRAIN, A_LOCATION, 7, 0, 0, 0, 0, 0 }, { 0, M_TERRAIN, 5, 7, 0, 0, 0, 0, 0 }, { 1, M_TERRAIN, A_LOCATION, 7, 0, 0, 0, 0, 1 }, { 1, M_TERRAIN, 5, 7, 0, 0, 0, 0, 0 }, { 1, M_TERRAIN, KIND(ID_REGION, 5), 7, 0, 0, 0, 0, 0 }, { 1, M_TERRAIN, KIND(ID_LOCATION, 5), 7, 0, 0, 0, 0, 0 },
  { 1, M_TERRAIN | M_COUNT, A_LOCATION, 7, 2, 0, 0, 0, 0 }, { 1, M_TERRAIN | M_COUNT, A_LOCATION, 7, 1, 0, 0, 0, 1 }, { 1, M_TERRAIN | M_OWNS, A_LOCATION, 7, 0, 9, 0, 0, 0 }, { 1, M_TERRAIN | M_MODS, A_LOCATION, 7, 0, 0, 0, 1, 1 }, { 1, M_TERRAIN | M_TIMER, A_LOCATION, 7, 0, 0, 1, 0, 1 },
  { 1, M_COUNT | M_SPAWNED | M_OWNS | M_SPAWNER | M_TIMER | M_MODS, 5, 7, 1, 9, 1, 1, 1 }
};

static void make_ref(enc *e, const made *m)
{
  vtable *t = NULL;
  buf_add_u8(&e->body, m->has);
  buf_add_u64(&e->body, m->id);
  buf_add_u32(&e->body, m->obj);
  if (m->has & M_COUNT) buf_add_u32(&e->body, m->count);
  if (m->has & M_SPAWNED) buf_add_u32(&e->body, 3);
  if (m->has & M_OWNS) buf_add_u64(&e->body, m->owns);
  if (m->has & M_SPAWNER) { buf_add_u64(&e->body, 11); buf_add_u64(&e->body, KIND(ID_LOCATION, 1)); }
  if (m->has & M_TIMER) { buf_add_u64(&e->body, m->due); buf_add_u64(&e->body, 0); }
  if (!(m->has & M_MODS)) return;
  if (m->mods) {
    t = vtable_new(1);
    CHECK(t != NULL);
    t->e[0].key = m->mods == 1 ? val_str(str_new("key", 3)) : val_int(1);
    t->e[0].val = val_int(5);
    CHECK_OK(vtable_seal(t));
  }
  enc_table(e, t);
  vtable_unref(t);
}

/* What a chunk or a container around the references says: right, or how it is wrong. */
enum { AS_IT_IS, TOO_MANY, TOO_FEW, MORE_BEHIND, TWICE, LOCATION_AGAIN, LOCATION_BEFORE, LOCATION_OUTSIDE, NO_RUN, LONG_RUN, SHORT_RUNS, OTHER_PLACE, OTHER_KIND, WAYS };

static void t_handmade(void)
{
  static uint32_t terrain[CHUNK_LOCATIONS], region[CHUNK_LOCATIONS];
  const made *m = &mades[test_row()];
  int how;
  for (how = AS_IT_IS; how < WAYS; how++) {
    enc e;
    buffer b;
    unsigned refs = 0, n = how == TOO_MANY ? 2 : how == TOO_FEW ? 0 : how == TWICE ? 2 : 1, i;
    uint64_t left = 0;
    err got;
    int good = m->good && (how == AS_IT_IS || (how == TWICE && !(m->has & M_TERRAIN)));
    if (!m->on_map && how >= LOCATION_AGAIN && how <= SHORT_RUNS) continue;
    enc_init(&e);
    if (m->on_map) {
      buf_add_u32(&e.body, 0);
      buf_add_u32(&e.body, 0);
      buf_add_u32(&e.body, how == OTHER_PLACE ? 1u : 0u);
      for (i = 0; i < 2; i++) {                            /* terrain, region */
        if (how == NO_RUN && i) { buf_add_u16(&e.body, 0); buf_add_u32(&e.body, 0); }
        buf_add_u16(&e.body, how == LONG_RUN && i ? CHUNK_LOCATIONS + 1u : how == SHORT_RUNS && i ? CHUNK_LOCATIONS - 1u : CHUNK_LOCATIONS);
        buf_add_u32(&e.body, 0);
      }
      buf_add_u16(&e.body, how == LOCATION_AGAIN || how == LOCATION_BEFORE ? 2 : 1);
      buf_add_u16(&e.body, how == LOCATION_OUTSIDE ? CHUNK_LOCATIONS : 5);
    } else { buf_add_u64(&e.body, how == OTHER_PLACE ? 100u : 99u); buf_add_u64(&e.body, 0); }
    buf_add_u32(&e.body, n);
    make_ref(&e, m);
    if (how == TWICE) make_ref(&e, m);
    if (how == LOCATION_AGAIN || how == LOCATION_BEFORE) { buf_add_u16(&e.body, how == LOCATION_AGAIN ? 5 : 4); buf_add_u32(&e.body, 1); make_ref(&e, m); }
    if (how == MORE_BEHIND) buf_add_u8(&e.body, 0);
    buf_init(&b, MEM_GENERAL, 0);
    CHECK_OK(enc_finish(&e, (uint16_t)((m->on_map ? 2 : 1) ^ (how == OTHER_KIND ? 3 : 0)), &b));
    got = m->on_map ? blob_get_chunk(b.data, b.len, 0, 0, 0, terrain, region, ignore_ref, &refs) : blob_get_container(b.data, b.len, 99, &left, ignore_ref, &refs);
    if (got != (good ? ERR_OK : ERR_CORRUPT)) { fprintf(stderr, "  way %d: %s\n", how, err_text(got)); CHECK(0); }
    buf_free(&b);
    enc_free(&e);
  }
}

/* A chunk and a chest, bent in every way: an answer, never a crash. */
static void t_blobs(void)
{
  static uint32_t terrain[CHUNK_LOCATIONS], region[CHUNK_LOCATIONS];
  place p;
  const chunk *ch;
  buffer good[2], bad;
  unsigned refs = 0, accepted = 0;
  uint64_t left, body;
  size_t n;
  int i, k;
  prepare();
  CHECK_OK(place_open(&p));
  CHECK_OK(world_make_data(&p.w));
  change_much(&p, 300);
  ch = chunk_loaded(&p.w, &spots[0]);
  body = p.player[0].body->by_id.id;
  for (k = 0; k < 3; k++) buf_init(k < 2 ? &good[k] : &bad, MEM_GENERAL, 0);
  CHECK_OK(blob_put_chunk(ch, &good[0]));
  CHECK_OK(blob_put_container(p.player[0].body, &good[1]));
#define READ(k, b) ((k) ? blob_get_container((b)->data, (b)->len, body, &left, ignore_ref, &refs) \
                        : blob_get_chunk((b)->data, (b)->len, ch->cx, ch->cy, ch->cz, terrain, region, ignore_ref, &refs))
  for (k = 0; k < 2; k++) {
    CHECK_OK(READ(k, &good[k]));
    for (n = 0; n < good[k].len; n++) {
      buffer part = good[k];
      part.len = n;
      CHECK(READ(k, &part) == ERR_CORRUPT);                /* cut off anywhere */
    }
    for (i = 0; i < 20000; i++) {
      size_t at = (size_t)test_below(good[k].len);
      char was = good[k].data[at];
      good[k].data[at] = (char)test_below(256);
      if (good[k].data[at] != was) CHECK(READ(k, &good[k]) == ERR_CORRUPT);
      good[k].data[at] = was;
    }
    /* With a checksum that fits, as somebody would who means harm. */
    for (i = 0; i < 30000; i++) {
      size_t cut = test_below(4) ? 0 : (size_t)test_below(30), m = 1 + (size_t)test_below(4);
      err e;
      if (cut > good[k].len - 13) cut = good[k].len - 13;  /* the header stays, and one byte to bend */
      buf_clear(&bad);
      buf_add(&bad, good[k].data, good[k].len - cut);
      while (m--) bad.data[12 + test_below(bad.len - 12)] = (char)(test_below(3) ? test_below(256) : test_below(2) * 255);
      fix_checksum(&bad);
      e = READ(k, &bad);
      CHECK(e == ERR_OK || e == ERR_CORRUPT);
      accepted += e == ERR_OK;
    }
  }
  CHECK(accepted > 0);
  CHECK(blob_get_container(good[0].data, good[0].len, body, &left, ignore_ref, &refs) == ERR_CORRUPT);
  CHECK(blob_get_container(good[1].data, good[1].len, body + 1, &left, ignore_ref, &refs) == ERR_CORRUPT);
  CHECK(blob_get_chunk(good[0].data, good[0].len, ch->cx + 1, ch->cy, ch->cz, terrain, region, ignore_ref, &refs) == ERR_CORRUPT);
  for (k = 0; k < 2; k++) buf_free(&good[k]);
  buf_free(&bad);
  place_close(&p);
  finish();
}

static void read_blob(place *p, uint64_t container_id, buffer *out)
{
  db_rows q;
  size_t n;
  const char *z;
  buf_clear(out);
  db_ask(&q, db_main(p->d), container_id ? READ_CONTAINER : READ_CHUNK);
  if (container_id) db_ask_int(&q, (int64_t)container_id); else { db_ask_int(&q, 0); db_ask_int(&q, 0); db_ask_int(&q, 0); }
  CHECK_OK(db_next(&q));
  z = db_text(&q, container_id ? 3 : 0, &n);
  buf_add(out, z, n);
  db_end(&q);
}

/* The same, seen by the whole world: what is read is sound, or it is closed
 * and stays on disk as it was. */
static void t_altered(void)
{
  place p;
  buffer good, bad, now;
  int i, broken = 0;
  const location *zero = &spots[0];
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  change_much(&p, 200);
  CHECK_OK(store_flush(&p.s, 20000));
  buf_init(&good, MEM_GENERAL, 0);
  buf_init(&bad, MEM_GENERAL, 0);
  buf_init(&now, MEM_GENERAL, 0);
  read_blob(&p, 0, &good);
  for (i = 0; i < 60; i++) {
    container *c;
    chunk *ch;
    ref *r;
    undo_mark m;
    size_t k = 1 + (size_t)test_below(3);
    place_close(&p);
    buf_clear(&bad);
    buf_add(&bad, good.data, good.len);
    while (k--) bad.data[12 + test_below(bad.len - 12)] = (char)test_below(256);
    if (i % 4) fix_checksum(&bad);
    outside("UPDATE chunks SET data = ?1 WHERE cx = 0 AND cy = 0 AND cz = 0", bad.data, bad.len);
    if (open_again(&p) != ERR_OK) CHECK(0);
    CHECK_OK(chunk_get(&p.w, zero, &ch));
    if (!ch->broken) { CHECK_OK(load_all(&p)); continue; }
    broken++;
    m = world_begin(&p.w);
    CHECK_OK(location_container(&p.w, zero, &c));
    CHECK(ref_create(&p.w, c, p.o[COIN], NULL, 1, &r) == ERR_CORRUPT);
    CHECK(location_set_terrain(&p.w, zero, p.o[WALL], NULL) == ERR_CORRUPT);
    CHECK(location_set_region(&p.w, zero, p.o[WALL]) == ERR_CORRUPT);
    world_rollback(&p.w, m);
    p.w.meta_dirty = 1;
    CHECK_OK(store_flush(&p.s, 20000));
    read_blob(&p, 0, &now);
    CHECK(now.len == bad.len && memcmp(now.data, bad.data, bad.len) == 0);
  }
  CHECK(broken > 20);
  buf_free(&good);
  buf_free(&bad);
  buf_free(&now);
  place_close(&p);
  finish();
}

/* Rows that are sound by themselves and do not fit together. */
static void t_mixed_up(void)
{
  static const location a = { 0, 0, 0 }, b = { 200, -200, 0 };
  place p;
  container *c;
  ref *bag, *r;
  chunk *ch;
  undo_mark m;
  uint64_t inside, bag_id;
  char sql[200];
  buffer report, one;
  prepare();
  memset(&p, 0, sizeof p);
  buf_init(&report, MEM_GENERAL, 0);
  buf_init(&one, MEM_GENERAL, 0);
  CHECK_OK(open_again(&p));
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &b, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[BAG], NULL, 1, &bag));
  CHECK_OK(ref_create(&p.w, bag->owns, p.o[COIN], NULL, 7, &r));
  CHECK_OK(location_container(&p.w, &a, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[COIN], NULL, 7, &r));
  world_commit(&p.w, m);
  inside = bag->owns->by_id.id;
  bag_id = bag->by_id.id;
  CHECK_OK(store_flush(&p.s, 20000));
  /* One chunk's bytes in the place of another. */
  outside("UPDATE chunks SET data = (SELECT data FROM chunks WHERE cx = 0 AND cy = 0) WHERE cx = 6", NULL, 0);
  CHECK(store_check(db_main(p.d), &report) == ERR_CORRUPT);
  CHECK_OK(open_again(&p));
  CHECK_OK(chunk_get(&p.w, &b, &ch));
  CHECK(ch->broken);
  CHECK_OK(chunk_get(&p.w, &a, &ch));
  CHECK(!ch->broken);
  place_close(&p);

  /* The inside of a bag is missing: the bag is there, closed, and cannot be lost. */
  CHECK(system(NULL));
  (void)snprintf(sql, sizeof sql, "rm -r '%.150s'", dir);
  CHECK(system(sql) == 0);
  CHECK_OK(open_again(&p));
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &b, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[BAG], NULL, 1, &bag));
  CHECK_OK(ref_create(&p.w, bag->owns, p.o[COIN], NULL, 7, &r));
  world_commit(&p.w, m);
  inside = bag->owns->by_id.id;
  bag_id = bag->by_id.id;
  CHECK_OK(store_flush(&p.s, 20000));
  (void)snprintf(sql, sizeof sql, "UPDATE containers SET owner_ref = 5 WHERE container_id = %lu", UL(inside));
  outside(sql, NULL, 0);
  CHECK_OK(open_again(&p));
  CHECK_OK(chunk_get(&p.w, &b, &ch));
  bag = world_ref(&p.w, bag_id);
  CHECK(!ch->broken && bag && bag->owns && bag->owns->broken && !bag->owns->first);
  m = world_begin(&p.w);
  CHECK(ref_delete(&p.w, bag) == ERR_CORRUPT);
  CHECK(ref_create(&p.w, bag->owns, p.o[COIN], NULL, 1, &r) == ERR_CORRUPT);
  CHECK(ref_replace(&p.w, bag, p.o[BAG], NULL, &r) == ERR_CORRUPT);
  world_rollback(&p.w, m);
  m = world_begin(&p.w);
  CHECK_OK(ref_move(&p.w, bag, p.player[0].body));         /* it may be carried away */
  world_commit(&p.w, m);
  facts_clear(&p.w);
  CHECK_OK(store_flush(&p.s, 20000));
  read_blob(&p, inside, &one);                             /* and is stored as it was */
  (void)snprintf(sql, sizeof sql, "UPDATE containers SET owner_ref = %lu WHERE container_id = %lu", UL(bag_id), UL(inside));
  outside(sql, NULL, 0);                                   /* repaired */
  CHECK_OK(open_again(&p));
  bag = world_ref(&p.w, bag_id);
  CHECK(bag && bag->in == p.player[0].body && !bag->owns->broken && bag->owns->first->count == 7);
  check_stored(&p);

  /* A bag inside itself. */
  (void)snprintf(sql, sizeof sql, "UPDATE containers SET data = ?1 WHERE container_id = %lu", UL(inside));
  buf_clear(&one);
  m = world_begin(&p.w);
  bag->in = bag->owns;                                     /* only to make the bytes */
  { ref *first = bag->owns->first, *next = bag->next, *prev = bag->prev;
    bag->next = bag->prev = NULL; bag->owns->first = bag;
    CHECK_OK(blob_put_container(bag->owns, &one));
    bag->next = next; bag->prev = prev; bag->owns->first = first; bag->in = p.player[0].body; }
  world_rollback(&p.w, m);
  outside(sql, one.data, one.len);
  CHECK_OK(open_again(&p));
  bag = world_ref(&p.w, bag_id);
  CHECK(bag && bag->owns->broken);
  buf_clear(&report);
  CHECK(store_check(db_main(p.d), &report) == ERR_CORRUPT);

  /* A body that is not there: the player cannot come, and everybody else can play. */
  player_forget(&p, 0);
  outside("UPDATE containers SET data = x'00' WHERE container_id = (SELECT container_id FROM characters WHERE name = 'Alice')", NULL, 0);
  CHECK(player_return(&p, 0) == ERR_CORRUPT);
  CHECK(p.player[0].body == NULL);
  /* Counters that would hand out numbers a second time are refused. */
  place_close(&p);
  outside("UPDATE meta SET value = 3 WHERE key = 'next_id'", NULL, 0);
  CHECK(place_open_stored(&p, dir, &why) == ERR_CORRUPT);
  place_close(&p);
  outside("UPDATE meta SET value = 9223372036854775807 WHERE key = 'next_id'", NULL, 0);
  CHECK(place_open_stored(&p, dir, &why) == ERR_CORRUPT);
  place_close(&p);
  outside("UPDATE meta SET value = 9000 WHERE key = 'next_id'", NULL, 0);
  outside("UPDATE objects SET name = 'Not A Name' WHERE name = 'coin'", NULL, 0);
  CHECK(place_open_stored(&p, dir, &why) == ERR_CORRUPT);
  place_close(&p);
  buf_free(&report);
  buf_free(&one);
  finish();
}

/* A script that is gone keeps its copies: they wait for it. */
static void t_placeholder(void)
{
  static const location far_away = { 200, -200, 0 };
  place p;
  world w;
  store s;
  db *d;
  config cfg;
  container *c;
  ref *r;
  undo_mark m;
  chunk *ch;
  uint64_t id;
  prepare();
  memset(&p, 0, sizeof p);
  CHECK_OK(open_again(&p));
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &far_away, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[SWORD], NULL, 1, &r));
  CHECK_OK(set_int(&p.w, &r, "b", 4));
  id = r->by_id.id;
  world_commit(&p.w, m);
  CHECK_OK(store_flush(&p.s, 20000));
  place_close(&p);
  config_defaults(&cfg);                                   /* a world without any script */
  CHECK_OK(world_init(&w, &cfg));
  CHECK_OK(db_open(&d, dir, NULL, &why));
  CHECK_OK(store_open(&s, &w, d, &why));
  CHECK_OK(location_container(&w, &far_away, &c));
  CHECK(c->refs == 1 && c->first->by_id.id == id && !c->first->obj->has_def && get_int(c->first, "b") == 4);
  m = world_begin(&w);
  r = c->first;
  CHECK_OK(set_int(&w, &r, "c", 6));                       /* the chunk is written again */
  world_commit(&w, m);
  facts_clear(&w);
  CHECK_OK(store_flush(&s, 20000));
  db_close(d);
  store_close(&s);
  world_free(&w);
  CHECK_OK(open_again(&p));
  CHECK_OK(chunk_get(&p.w, &far_away, &ch));
  r = world_ref(&p.w, id);
  CHECK(r && r->obj == p.o[SWORD] && r->obj->has_def && get_int(r, "b") == 4 && get_int(r, "c") == 6 && get_int(r, "a") == 3);
  check_stored(&p);
  place_close(&p);
  finish();
}

/* Faults ------------------------------------------------------------------- */

static void t_sweep(void)
{
  place p;
  buffer report;
  int64_t round = 0;
  prepare();
  memset(&p, 0, sizeof p);
  buf_init(&report, MEM_GENERAL, 0);
  TRY(open_again(&p), out);
  change_much(&p, 12);
  if (store_save(&p.s) == ERR_OK) (void)db_wait_idle(p.d, 20000);
  p.w.now_ms += 100000;
  (void)store_unload(&p.s, 0);
  change_much(&p, 12);
  if (p.s.failed) store_tick(&p.s, p.s.retry_ms);
  if (store_flush(&p.s, 20000) == ERR_OK) round = noted(&p, "round");
  (void)store_check(db_main(p.d), &report);
  TRY(open_again(&p), out);
  (void)load_all(&p);
  (void)store_check(db_main(p.d), &report);
out:
  fault_stop();
  /* Whatever failed: what was said to be saved is there, and it is sound. */
  CHECK_OK(open_again(&p));
  CHECK_OK(load_all(&p));
  CHECK(noted(&p, "round") >= round);
  buf_clear(&report);
  if (store_check(db_main(p.d), &report) != ERR_OK) { fprintf(stderr, "%.*s", (int)report.len, report.data); CHECK(0); }
  buf_free(&report);
  place_close(&p);
  finish();
}

/* Killed ------------------------------------------------------------------- */

/* What the victim says it has saved. It outlives the victim. */
typedef struct saved { volatile int64_t round; volatile int ready; } saved;

static void victim(saved *told, int first_wait)
{
  place p;
  int64_t round = 0;
  memset(&p, 0, sizeof p);
  if (first_wait) told->ready = 1;
  if (open_again(&p) != ERR_OK) _exit(3);
  told->ready = 1;
  for (;;) {
    change_much(&p, 1 + (int)test_below(5));
    p.w.now_ms += test_below(400);
    if (test_below(3) == 0) (void)db_results(p.d);
    if (!p.s.in_flight) {
      if (p.s.failed) _exit(4);
      if (round) told->round = round;
      round = noted(&p, "round");
      if (test_below(2) && store_save(&p.s) != ERR_OK) _exit(5);
      if (!p.s.in_flight) round = 0;
    }
    (void)store_unload(&p.s, test_below(3000));
  }
}

static void kill_often(int times)
{
  saved *told = mmap(NULL, sizeof *told, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  place p;
  int i, status;
  int64_t rounds = 0, before = 0;
  CHECK(told != MAP_FAILED);
  prepare();
  memset(&p, 0, sizeof p);
  for (i = 0; i < times; i++) {
    pid_t pid;
    int early = test_below(4) == 0;                        /* perhaps before it is even open */
    if (i % 25 == 0) {
      char sql[200];
      (void)snprintf(sql, sizeof sql, "rm -rf '%.150s'", dir);
      CHECK(system(sql) == 0);
      told->round = before = 0;
    }
    told->ready = 0;
    (void)fflush(stderr);
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
      uint64_t skip = (uint64_t)i * 1000u;                 /* each victim does something else */
      while (skip--) (void)test_random();
      victim(told, early);
    }
    while (!told->ready && waitpid(pid, &status, WNOHANG) == 0) time_sleep_ms(1);
    time_sleep_ms((unsigned)test_below(early ? 25 : 40));
    CHECK(kill(pid, SIGKILL) == 0 && waitpid(pid, &status, 0) == pid);
    if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGKILL) { fprintf(stderr, "  round %d: the victim ended by itself: %d\n", i, status); CHECK(0); }
    CHECK_OK(open_again(&p));
    check_stored(&p);
    CHECK_OK(load_all(&p));
    if (noted(&p, "round") < told->round) { fprintf(stderr, "  %ld was saved, %ld is there\n", (long)told->round, (long)noted(&p, "round")); CHECK(0); }
    CHECK(noted(&p, "coins") == (int64_t)p.o[COIN]->ref_total || noted(&p, "round") == 0);
    rounds += noted(&p, "round") - before;
    before = noted(&p, "round");
    told->round = noted(&p, "round");
    place_close(&p);
  }
  CHECK(rounds > times);
  CHECK(munmap(told, sizeof *told) == 0);
  finish();
}

/* A thousand together; four, so that they run side by side. */
static void t_kill_1(void) { kill_often(250); }
static void t_kill_2(void) { kill_often(250); }
static void t_kill_3(void) { kill_often(250); }
static void t_kill_4(void) { kill_often(250); }

/* Sound data that does not fit the rest of the world. Loading and the check of
 * the whole database must agree about it. The numbers stand for: */
enum { NONE, NEXT = 100000, LAST, FREE, USED, OLD_BAG, OLD_INSIDE, BODY_0, LOST, HIGHEST, HERE, THERE, UNKNOWN = 4000 };
enum { CLOSED, OPEN, BAG_CLOSED };
typedef struct foreign { unsigned terrain, region, has; unsigned long id; unsigned obj; unsigned long owns; int want; } foreign;
#define OBJ(i) ((i) + 10)              /* the number of an object in place.h */
static const foreign foreigns[] = {
  { OBJ(FLOOR), 0, M_TERRAIN | M_MODS, HERE, OBJ(FLOOR), NONE, OPEN }, { OBJ(FLOOR), 0, M_TERRAIN | M_MODS, THERE, OBJ(FLOOR), NONE, CLOSED }, { OBJ(FLOOR), 0, M_TERRAIN | M_MODS, HERE, OBJ(BAG), NONE, CLOSED },
  { 0, 0, M_TERRAIN | M_MODS, HERE, OBJ(FLOOR), NONE, CLOSED }, { UNKNOWN, 0, M_TERRAIN | M_MODS, HERE, UNKNOWN, NONE, CLOSED }, { OBJ(FLOOR), 0, M_TERRAIN | M_TIMER, HERE, OBJ(FLOOR), NONE, OPEN },
  { OBJ(FLOOR), 0, 0, FREE, OBJ(COIN), NONE, OPEN }, { OBJ(FLOOR), 0, 0, LAST, OBJ(COIN), NONE, OPEN }, { OBJ(FLOOR), 0, 0, NEXT, OBJ(COIN), NONE, CLOSED }, { OBJ(FLOOR), 0, 0, HIGHEST, OBJ(COIN), NONE, CLOSED },
  { OBJ(FLOOR), 0, 0, 999, OBJ(COIN), NONE, CLOSED }, { OBJ(FLOOR), 0, 0, 1, OBJ(COIN), NONE, CLOSED }, { OBJ(FLOOR), 0, 0, 2, OBJ(COIN), NONE, CLOSED }, { OBJ(FLOOR), 0, 0, USED, OBJ(COIN), NONE, CLOSED },
  { OBJ(FLOOR), 0, 0, OLD_BAG, OBJ(COIN), NONE, OPEN }, { OBJ(FLOOR), 0, 0, FREE, UNKNOWN, NONE, CLOSED },
  { 0, 0, 0, FREE, OBJ(COIN), NONE, OPEN }, { UNKNOWN, 0, 0, FREE, OBJ(COIN), NONE, CLOSED }, { OBJ(FLOOR), UNKNOWN, 0, FREE, OBJ(COIN), NONE, CLOSED }, { OBJ(FLOOR), OBJ(FLOOR), 0, FREE, OBJ(COIN), NONE, OPEN }, { 0, UNKNOWN, 0, FREE, OBJ(COIN), NONE, CLOSED },
  { OBJ(FLOOR), 0, M_OWNS, OLD_BAG, OBJ(BAG), OLD_INSIDE, OPEN }, { OBJ(FLOOR), 0, M_OWNS, FREE, OBJ(BAG), OLD_INSIDE, BAG_CLOSED }, { OBJ(FLOOR), 0, M_OWNS, FREE, OBJ(BAG), LOST, BAG_CLOSED }, { OBJ(FLOOR), 0, M_OWNS, FREE, OBJ(BAG), LAST, BAG_CLOSED },
  { OBJ(FLOOR), 0, M_OWNS, FREE, OBJ(BAG), NEXT, CLOSED }, { OBJ(FLOOR), 0, M_OWNS, FREE, OBJ(BAG), HIGHEST, CLOSED }, { OBJ(FLOOR), 0, M_OWNS, FREE, OBJ(BAG), BODY_0, CLOSED },
  { OBJ(FLOOR), 0, M_COUNT | M_SPAWNED, FREE, OBJ(COIN), NONE, OPEN }, { OBJ(FLOOR), 0, M_COUNT | M_TIMER | M_MODS, FREE, OBJ(COIN), NONE, OPEN }, { OBJ(FLOOR), 0, M_SPAWNER, FREE, OBJ(COIN), NONE, OPEN }
};

static void t_foreign(void)
{
  static const location far = { 200, -200, 0 };
  const foreign *f = &foreigns[test_row()];
  place p;
  container *c;
  chunk *ch;
  ref *bag, *r;
  undo_mark m;
  uint64_t numbers[THERE - NEXT + 1];
  location at;
  uint64_t id;
  buffer b, was, report;
  made x;
  enc e;
  db_rows q;
  unsigned i;
  size_t n;
  const char *z;
  unsigned reasons = 0;
  prepare();
  memset(&p, 0, sizeof p);
  buf_init(&b, MEM_GENERAL, 0);
  buf_init(&was, MEM_GENERAL, 0);
  buf_init(&report, MEM_GENERAL, 0);
  CHECK_OK(open_again(&p));
  m = world_begin(&p.w);
  CHECK_OK(location_container(&p.w, &far, &c));
  CHECK_OK(ref_create(&p.w, c, p.o[BAG], NULL, 1, &bag));
  CHECK_OK(ref_create(&p.w, bag->owns, p.o[COIN], NULL, 7, &r));
  CHECK_OK(ref_create(&p.w, p.player[0].body, p.o[COIN], NULL, 1, &r));
  world_commit(&p.w, m);
  memset(numbers, 0, sizeof numbers);
  numbers[USED - NEXT] = r->by_id.id;
  numbers[OLD_BAG - NEXT] = bag->by_id.id;
  numbers[OLD_INSIDE - NEXT] = bag->owns->by_id.id;
  numbers[BODY_0 - NEXT] = p.player[0].body->by_id.id;
  CHECK_OK(store_flush(&p.s, 20000));
  for (i = 0; i < OBJECTS; i++) CHECK_U(p.o[i]->by_id.id, OBJ(i));
  /* A hundred numbers more were given out than are in use. */
  outside("UPDATE meta SET value = value + 100 WHERE key = 'next_id'", NULL, 0);
  CHECK_OK(open_again(&p));
  numbers[NEXT - NEXT] = p.w.next_id;
  numbers[LAST - NEXT] = p.w.next_id - 1;
  numbers[FREE - NEXT] = p.w.next_id - 50;
  numbers[LOST - NEXT] = p.w.next_id - 40;
  numbers[HIGHEST - NEXT] = ((uint64_t)1 << 62) - 1;
  at.x = 6 * CHUNK_SIDE + 5;                               /* location 5 of the chunk */
  at.y = -7 * CHUNK_SIDE;
  at.z = 0;
  numbers[HERE - NEXT] = location_id(ID_TERRAIN, &at);
  at.x++;
  numbers[THERE - NEXT] = location_id(ID_TERRAIN, &at);
  memset(&x, 0, sizeof x);
  x.has = f->has;
  x.id = id = f->id >= NEXT ? numbers[f->id - NEXT] : f->id;
  x.obj = f->obj;
  x.count = 1;
  x.owns = f->owns >= NEXT ? numbers[f->owns - NEXT] : f->owns;
  x.due = 1u << 30;
  x.mods = 1;
  enc_init(&e);
  buf_add_u32(&e.body, 6);
  buf_add_u32(&e.body, (uint32_t)-7);
  buf_add_u32(&e.body, 0);
  buf_add_u16(&e.body, CHUNK_LOCATIONS);
  buf_add_u32(&e.body, f->terrain);
  buf_add_u16(&e.body, CHUNK_LOCATIONS);
  buf_add_u32(&e.body, f->region);
  buf_add_u16(&e.body, 1);
  buf_add_u16(&e.body, 5);
  buf_add_u32(&e.body, 1);
  make_ref(&e, &x);
  CHECK_OK(enc_finish(&e, 2, &b));
  enc_free(&e);
  outside("INSERT OR REPLACE INTO chunks(cx, cy, cz, data) VALUES(6, -7, 0, ?1)", b.data, b.len);
  CHECK(store_check(db_main(p.d), &report) == ERR_CORRUPT);
  buf_add_c(&report, 0);
  /* The totals are never right now, and the old bag may have lost its inside. Anything else must be what is wrong. */
  for (z = report.data; *z; z = strchr(z, '\n') + 1) reasons += (strncmp(z, "objects: ", 9) != 0 || !strstr(z, "should have") || strstr(z, "should have") > strchr(z, '\n')) && strncmp(z, "containers: belongs to nothing", 30) != 0;
  fprintf(stderr, "  reference %lu, next is %lu, inside %lu, %u reasons in:\n%s\n", UL(id), UL(p.w.next_id), UL(x.owns), reasons, report.data);
  CHECK_OK(open_again(&p));
  CHECK_OK(chunk_get(&p.w, &far, &ch));
  r = world_ref(&p.w, id);
  fprintf(stderr, "  closed %d, there %d\n", ch->broken, r != NULL);
  CHECK(ch->broken == (f->want == CLOSED));
  if (f->want != CLOSED) CHECK(r && r->obj->by_id.id == f->obj);
  if (f->want == BAG_CLOSED) CHECK(r->owns && r->owns->broken && !r->owns->first);
  if (f->want == OPEN && x.owns) CHECK(r->owns && !r->owns->broken && r->owns->first && r->owns->first->count == 7);
  CHECK((reasons > 0) == (f->want != OPEN));
  /* Whatever happens next to it, what cannot be read stays as it was. */
  m = world_begin(&p.w);
  if (f->want == CLOSED) CHECK(location_container(&p.w, &far, &c) == ERR_CORRUPT || ref_create(&p.w, c, p.o[COIN], NULL, 1, &r) == ERR_CORRUPT);
  CHECK_OK(ref_create(&p.w, p.player[1].body, p.o[COIN], NULL, 3, &r));
  world_commit(&p.w, m);
  facts_clear(&p.w);
  CHECK_OK(store_flush(&p.s, 20000));
  if (f->want == CLOSED) {
    db_ask(&q, db_main(p.d), READ_CHUNK);
    db_ask_int(&q, 6);
    db_ask_int(&q, -7);
    db_ask_int(&q, 0);
    CHECK_OK(db_next(&q));
    z = db_text(&q, 0, &n);
    buf_add(&was, z, n);
    db_end(&q);
    CHECK(was.len == b.len && memcmp(was.data, b.data, b.len) == 0);
  }
  buf_free(&b);
  buf_free(&was);
  buf_free(&report);
  place_close(&p);
  finish();
}

/* Bags in bags, deeper than any script can put them, on the map and with a
 * character; and bags that are in each other, which nobody can ever open. */
#define CHAIN_FIRST 5000u
static const struct { unsigned deep; int loop, good; } chains[] = {
  { 1, 0, 1 }, { 2, 0, 1 }, { 32, 0, 1 }, { 33, 0, 1 }, { 63, 0, 1 }, { 64, 0, 1 }, { 65, 0, 0 }, { 66, 0, 0 }, { 200, 0, 0 }, { 1, 1, 0 }, { 2, 1, 0 }, { 3, 1, 0 }, { 64, 1, 0 }, { 200, 1, 0 }
};

static void t_chains(void)
{
  static const location far = { 192, -224, 0 };
  unsigned deep = chains[test_row()].deep, i;
  int loop = chains[test_row()].loop;
  buffer b, report;
  place p;
  made x;
  enc e;
  chunk *ch;
  const container *c;
  const char *z;
  int deeper = 0, broken;
  prepare();
  memset(&p, 0, sizeof p);
  memset(&x, 0, sizeof x);
  buf_init(&b, MEM_GENERAL, 0);
  buf_init(&report, MEM_GENERAL, 0);
  CHECK_OK(open_again(&p));
  CHECK_OK(store_flush(&p.s, 20000));
  outside("UPDATE meta SET value = 1000000 WHERE key = 'next_id'", NULL, 0);
  for (i = 0; i <= deep; i++) {                            /* 0 is the chunk */
    char sql[200];
    if (i == 0 && loop) continue;
    enc_init(&e);
    if (i == 0) {
      buf_add_u32(&e.body, 6);
      buf_add_u32(&e.body, (uint32_t)-7);
      buf_add_u32(&e.body, 0);
      buf_add_u16(&e.body, CHUNK_LOCATIONS);
      buf_add_u32(&e.body, OBJ(FLOOR));
      buf_add_u16(&e.body, CHUNK_LOCATIONS);
      buf_add_u32(&e.body, 0);
      buf_add_u16(&e.body, 1);
      buf_add_u16(&e.body, 0);
    } else { buf_add_u64(&e.body, CHAIN_FIRST + i); buf_add_u64(&e.body, 0); }
    buf_add_u32(&e.body, i < deep || loop ? 1 : 0);
    if (i < deep || loop) {
      x.has = M_OWNS;
      x.id = CHAIN_FIRST + 1000 + i;
      x.obj = OBJ(BAG);
      x.owns = i < deep ? CHAIN_FIRST + i + 1 : CHAIN_FIRST + 1;
      make_ref(&e, &x);
    }
    buf_clear(&b);
    CHECK_OK(enc_finish(&e, i ? 1 : 2, &b));
    enc_free(&e);
    if (i == 0) strcpy(sql, "INSERT OR REPLACE INTO chunks(cx, cy, cz, data) VALUES(6, -7, 0, ?1)");
    else (void)snprintf(sql, sizeof sql, "INSERT INTO containers(container_id, kind, owner_ref, version, data) VALUES(%u, 2, %u, 0, ?1)", CHAIN_FIRST + i, i > 1 || !loop ? CHAIN_FIRST + 999 + i : CHAIN_FIRST + 1000 + deep);
    outside(sql, b.data, b.len);
  }
  CHECK(store_check(db_main(p.d), &report) == ERR_CORRUPT);         /* the totals are wrong */
  buf_add_c(&report, 0);
  for (z = report.data; (z = strstr(z, "is inside itself, or in too many others")) != NULL; z++) deeper++;
  fprintf(stderr, "  %u deep, %d too deep\n%s", deep, deeper, report.data);
  CHECK((deeper > 0) == !chains[test_row()].good);
  if (loop && deep < 10) CHECK_U(deeper, deep);            /* not all of a long report is shown */
  CHECK_OK(open_again(&p));
  CHECK_OK(chunk_get(&p.w, &far, &ch));
  c = world_container(&p.w, CHAIN_FIRST + 1);
  if (loop) CHECK(c == NULL);
  else {
    broken = ch->broken;
    for (i = 1; c && !broken && i <= deep; i++) { broken = c->broken; if (i < deep) c = c->first ? c->first->owns : NULL; }
    fprintf(stderr, "  closed: %d\n", broken);
    CHECK(broken == !chains[test_row()].good);
  }
  buf_free(&b);
  buf_free(&report);
  place_close(&p);
  finish();
}

const test_case suite_store[] = {
  { "short", t_short, T_ROWS(150) },
  { "chains", t_chains, T_ROWS(ARRAY_LEN(chains)) },
  { "handmade", t_handmade, T_ROWS(ARRAY_LEN(mades)) },
  { "foreign", t_foreign, T_ROWS(ARRAY_LEN(foreigns)) },
  { "round_trip", t_round_trip, 0 },
  { "unload", t_unload, 0 },
  { "keep", t_keep, 0 },
  { "timers", t_timers, 0 },
  { "retry", t_retry, 0 },
  { "placements", t_placements, 0 },
  { "blobs", t_blobs, 0 },
  { "altered", t_altered, 0 },
  { "mixed_up", t_mixed_up, 0 },
  { "placeholder", t_placeholder, 0 },
  { "sweep", t_sweep, T_SWEEP },
  { "kill_1", t_kill_1, T_LONG },
  { "kill_2", t_kill_2, T_LONG },
  { "kill_3", t_kill_3, T_LONG },
  { "kill_4", t_kill_4, T_LONG },
  { NULL, NULL, 0 }
};
