/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Map files. map { } only describes; the import happens afterwards, as one
 * command, so that a map is there completely or not at all.
 */
#include "script_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform_file.h"
#include "platform_time.h"
#include "utf8.h"

#define BLOCKS_MAX 256u
#define SYMBOLS_MAX 256u
#define THINGS_MAX 32u
#define ROWS_MAX 4096u
#define ROW_BYTES 4194304u             /* all rows of a file together */
#define PROBLEMS_MAX 20u
#define TRY_BYTES 10000u                /* so much about maps with problems is enough */

typedef struct symbol { uint32_t cp; supply *things; uint32_t count; int checked; } symbol;

typedef struct block {
  location origin;
  str *region;                   /* NULL: leave the region alone */
  symbol *symbols;
  uint32_t symbol_count;
  str **rows;
  uint32_t row_count;
} block;

typedef struct map_plan { block *v[BLOCKS_MAX]; size_t count, bytes; } map_plan;

static void free_plan(map_plan *p)
{
  size_t i;
  uint32_t k;
  for (i = 0; i < p->count; i++) {
    block *b = p->v[i];
    for (k = 0; k < b->symbol_count; k++) {
      object_def d;
      memset(&d, 0, sizeof d);
      d.supplies = b->symbols[k].things;
      d.supply_count = b->symbols[k].count;
      object_def_free(&d);
    }
    for (k = 0; k < b->row_count; k++) str_unref(b->rows[k]);
    str_unref(b->region);
    mem_free(b->symbols);
    mem_free(b->rows);
    mem_free(b);
  }
  p->count = 0;
}

/* map { } ------------------------------------------------------------------ */

static void read_origin(lua_State *L, block *b)
{
  static const char *const axes[] = { "x", "y", "z" };
  lua_Integer v[3];
  int i;
  if (lua_getfield(L, 1, "origin") != LUA_TTABLE) luaL_error(L, "map needs origin = { x =, y =, z = }");
  for (i = 0; i < 3; i++) {
    v[i] = 0;
    if (lua_getfield(L, -1, axes[i]) == LUA_TNIL && i == 2) { lua_pop(L, 1); continue; }
    if (!lua_isinteger(L, -1)) luaL_error(L, "origin.%s must be a whole number", axes[i]);
    v[i] = lua_tointeger(L, -1);
    if (v[i] < -WORLD_XY_LIMIT || v[i] >= WORLD_XY_LIMIT) luaL_error(L, "origin is outside the world");
    lua_pop(L, 1);
  }
  b->origin.x = (int32_t)v[0];
  b->origin.y = (int32_t)v[1];
  b->origin.z = (int32_t)v[2];
  if (!location_valid(&b->origin)) luaL_error(L, "origin is outside the world");
  lua_pop(L, 1);
}

static void read_legend(lua_State *L, block *b)
{
  if (lua_getfield(L, 1, "legend") != LUA_TTABLE) luaL_error(L, "map needs a legend = { }");
  b->symbols = mem_zalloc(MEM_GENERAL, SYMBOLS_MAX * sizeof *b->symbols);
  if (!b->symbols) raise_err(L, ERR_NOMEM, "cannot read the map");
  lua_pushnil(L);
  while (lua_next(L, -2)) {
    size_t n;
    const char *z = lua_type(L, -2) == LUA_TSTRING ? lua_tolstring(L, -2, &n) : NULL;
    const char *why = "";
    symbol *y;
    uint32_t cp = 0;
    int valid = 0;
    err e;
    if (!z || n == 0 || utf8_next(z, n, &cp, &valid) != n || !valid || cp <= ' ') luaL_error(L, "every key of the legend must be one character, and not a space");
    if (b->symbol_count == SYMBOLS_MAX) luaL_error(L, "the legend has more than %d symbols", (int)SYMBOLS_MAX);
    if (lua_type(L, -1) == LUA_TSTRING) { lua_createtable(L, 1, 0); lua_insert(L, -2); lua_rawseti(L, -2, 1); }
    y = &b->symbols[b->symbol_count++];
    y->cp = cp;
    e = to_supplies(L, lua_gettop(L), &y->things, &y->count, &why);
    if (e != ERR_OK) luaL_error(L, "legend '%s' %s", shown(L, -2), e == ERR_NOMEM ? err_text(e) : why);
    if (y->count == 0 || y->count > THINGS_MAX) luaL_error(L, "legend '%s' needs a terrain and at most %d things on it", shown(L, -2), (int)THINGS_MAX - 1);
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
}

static void read_rows(lua_State *L, map_plan *plan, block *b)
{
  lua_Integer i, n;
  if (lua_getfield(L, 1, "rows") != LUA_TTABLE) luaL_error(L, "map needs rows = { }");
  n = luaL_len(L, -1);
  if (n < 1 || n > (lua_Integer)ROWS_MAX) luaL_error(L, "a map needs 1 to %d rows", (int)ROWS_MAX);
  only_list(L, -1, n, "rows");
  b->rows = mem_zalloc(MEM_GENERAL, (size_t)n * sizeof *b->rows);
  if (!b->rows) raise_err(L, ERR_NOMEM, "cannot read the map");
  for (i = 1; i <= n; i++) {
    size_t len;
    const char *z;
    if (lua_geti(L, -1, i) != LUA_TSTRING) luaL_error(L, "row %d is not text", (int)i);
    z = lua_tolstring(L, -1, &len);
    plan->bytes += len;
    if (plan->bytes > ROW_BYTES) luaL_error(L, "the maps of a file can have at most %d bytes of rows", (int)ROW_BYTES);
    b->rows[b->row_count] = str_new(z, len);
    if (!b->rows[b->row_count]) raise_err(L, ERR_NOMEM, "cannot read the map");
    b->row_count++;
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
}

int make_map(lua_State *L)
{
  static const char *const keys[] = { "origin", "region", "legend", "rows", NULL };
  map_plan *plan = script_of(L)->plan;
  block *b;
  (void)opening(L, FILE_MAP, "map");
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 1);
  only_options(L, 1, keys, "map");
  if (plan->count == BLOCKS_MAX) return luaL_error(L, "a file can have at most %d maps", (int)BLOCKS_MAX);
  b = mem_zalloc(MEM_GENERAL, sizeof *b);
  if (!b) return raise_err(L, ERR_NOMEM, "cannot read the map");
  plan->v[plan->count++] = b;                             /* from here on the plan frees it */
  read_origin(L, b);
  if (lua_getfield(L, 1, "region") != LUA_TNIL) {
    size_t n = 0;
    const char *z = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &n) : NULL;
    need_option(L, z && n <= VALUE_NAME_MAX, "region", "the name of an object");
    b->region = str_new(z, n);
    if (!b->region) return raise_err(L, ERR_NOMEM, "cannot read the map");
  }
  read_legend(L, b);
  read_rows(L, plan, b);
  return 0;
}

/* Walking over the plan ---------------------------------------------------- */

typedef struct counts { uint64_t locs, terrain, regions, placed, before; location low, high; } counts;

typedef struct importing {
  script *s;
  const map_plan *plan;
  const map_hooks *hooks;
  const char *name;
  int doing;
  counts c;
} importing;

static object *object_named(world *w, const str *name) { return object_find(w, name->data, name->len); }

static symbol *symbol_of(const block *b, uint32_t cp)
{
  uint32_t i;
  for (i = 0; i < b->symbol_count; i++) if (b->symbols[i].cp == cp) return &b->symbols[i];
  return NULL;
}

static err place(importing *im, const location *at, const symbol *y)
{
  world *w = im->s->w;
  const map_hooks *h = im->hooks;
  uint32_t i, was = 0;
  err e;
  for (i = 1; i < y->count; i++)                          /* ask first: one map may put two of a kind here */
    if (h && h->placed && h->placed(h->ctx, im->name, at, y->things[i].object)) was |= (uint32_t)1 << i;
  for (i = 1; i < y->count; i++) {
    container *in;
    ref *r;
    if (was & ((uint32_t)1 << i)) { im->c.before++; continue; }
    im->c.placed++;
    if (!im->doing) continue;
    e = location_container(w, at, &in);
    if (e == ERR_OK) e = ref_create(w, in, object_named(w, y->things[i].object), y->things[i].mods, y->things[i].count, &r);
    if (e == ERR_OK && h && h->place) e = h->place(h->ctx, im->name, at, y->things[i].object);
    if (e != ERR_OK) return e;
  }
  return ERR_OK;
}

/* Whether the terrain has every value that the map gives it. */
static int has_values(const container *at, const vtable *mods)
{
  uint32_t k;
  const vtable *own = at && at->terrain ? at->terrain->mods : NULL;
  for (k = 0; mods && k < mods->count; k++) {
    const str *key = mods->e[k].key.as.s;
    const value *v = vtable_get(own, key->data, key->len);
    if (!v || !val_same(v, &mods->e[k].val)) return 0;
  }
  return 1;
}

static err do_location(importing *im, const block *b, const location *at, const symbol *y)
{
  world *w = im->s->w;
  object *floor = object_named(w, y->things[0].object), *region = b->region ? object_named(w, b->region) : NULL;
  chunk *c;
  counts *n = &im->c;
  err e = chunk_get(w, at, &c);
  if (e != ERR_OK) return e;
  if (c->broken) return ERR_CORRUPT;
  if (n->locs++ == 0) n->low = n->high = *at;
  if (at->x < n->low.x) n->low.x = at->x;
  if (at->y < n->low.y) n->low.y = at->y;
  if (at->z < n->low.z) n->low.z = at->z;
  if (at->x > n->high.x) n->high.x = at->x;
  if (at->y > n->high.y) n->high.y = at->y;
  if (at->z > n->high.z) n->high.z = at->z;
  if (location_terrain(w, c, chunk_index(at)) != floor || !has_values(c->at[chunk_index(at)], y->things[0].mods)) {
    n->terrain++;
    if (im->doing) e = location_set_terrain(w, at, floor, y->things[0].mods);
  }
  if (e == ERR_OK && region && location_region(w, c, chunk_index(at)) != region) {
    n->regions++;
    if (im->doing) e = location_set_region(w, at, region);
  }
  return e == ERR_OK ? place(im, at, y) : e;
}

static err walk(void *ctx)
{
  importing *im = ctx;
  size_t i;
  uint32_t row;
  err e = ERR_OK;
  memset(&im->c, 0, sizeof im->c);
  for (i = 0; i < im->plan->count; i++) {
    const block *b = im->plan->v[i];
    for (row = 0; row < b->row_count; row++) {
      const char *p = b->rows[row]->data;
      size_t left = b->rows[row]->len;
      location at = b->origin;
      at.y += (int32_t)row;
      for (; left > 0; at.x++) {
        uint32_t cp;
        size_t n = utf8_next(p, left, &cp, NULL);
        p += n;
        left -= n;
        if (cp == ' ') continue;
        e = do_location(im, b, &at, symbol_of(b, cp));
        if (e != ERR_OK) return e;
        if (world_tired(im->s->w, 500)) return ERR_TIMEOUT;
      }
    }
  }
  return ERR_OK;
}

/* Returns how many of the objects of a symbol do not exist. */
static size_t check_things(script *s, const char *path, const char *where, const symbol *y)
{
  uint32_t t;
  size_t bad = 0;
  char text[200];
  for (t = 0; t < y->count; t++) {
    const object *o = object_named(s->w, y->things[t].object);
    if (o && o->has_def) continue;
    (void)snprintf(text, sizeof text, "%s: there is no object '%.60s'", where, y->things[t].object->data);
    add_problem(s, path, text);
    bad++;
  }
  return bad;
}

/* Everything that would make an import fail and can be known now. */
static err check_plan(script *s, const char *path, const map_plan *plan)
{
  size_t i, bad = 0;
  uint32_t k;
  char text[200], where[40];
  if (plan->count == 0) { add_problem(s, path, "there is no map { } in this file"); return ERR_SCRIPT; }
  for (i = 0; i < plan->count && bad < PROBLEMS_MAX; i++) {
    const block *b = plan->v[i];
    const object *o = b->region ? object_named(s->w, b->region) : NULL;
    if (b->region && (!o || !o->has_def)) { (void)snprintf(text, sizeof text, "there is no region '%.60s'", b->region->data); add_problem(s, path, text); bad++; }
    for (k = 0; k < b->row_count && bad < PROBLEMS_MAX; k++) {
      const char *p = b->rows[k]->data;
      size_t left = b->rows[k]->len;
      location at = b->origin;
      at.y += (int32_t)k;
      for (; left > 0 && bad < PROBLEMS_MAX; at.x++) {
        uint32_t cp;
        size_t n = utf8_next(p, left, &cp, NULL);
        symbol *y = cp == ' ' ? NULL : symbol_of(b, cp);
        (void)snprintf(where, sizeof where, "row %u, column %u", (unsigned)k + 1, (unsigned)(at.x - b->origin.x) + 1);
        if (cp != ' ' && !y) {
          (void)snprintf(text, sizeof text, "%s: '%.*s' is not in the legend", where, (int)n, p);
          add_problem(s, path, text);
          bad++;
        } else if (y && !location_valid(&at)) {
          (void)snprintf(text, sizeof text, "%s: the map goes over the edge of the world", where);
          add_problem(s, path, text);
          bad++;
          break;
        } else if (y && !y->checked) { y->checked = 1; bad += check_things(s, path, where, y); }
        p += n;
        left -= n;
      }
    }
    for (k = 0; k < b->symbol_count && bad < PROBLEMS_MAX; k++)
      if (!b->symbols[k].checked) bad += check_things(s, path, "the legend, not used in any row", &b->symbols[k]);
  }
  return bad ? ERR_SCRIPT : ERR_OK;
}

static void add_report(buffer *out, const importing *im)
{
  const counts *c = &im->c;
  buf_addf(out, "%s: %lu locations from (%ld, %ld, %ld) to (%ld, %ld, %ld)\n", im->name, UL(c->locs), (long)c->low.x, (long)c->low.y,
           (long)c->low.z, (long)c->high.x, (long)c->high.y, (long)c->high.z);
  buf_addf(out, "terrain %s: %lu, regions %s: %lu, objects placed: %lu, placed before: %lu\n", im->doing ? "changed" : "to change", UL(c->terrain),
           im->doing ? "changed" : "to change", UL(c->regions), UL(c->placed), UL(c->before));
}

err script_map(script *s, const char *file, int import, const map_hooks *hooks, buffer *report)
{
  map_plan *plan;
  importing im;
  const char *name = path_name(file);
  char path[MAP_PATH_MAX];
  err e;
  if (!content_path_valid(file, strlen(file))) { buf_add_z(report, "that is not the name of a map\n"); return ERR_ARG; }
  plan = mem_zalloc(MEM_GENERAL, sizeof *plan);
  if (!plan) return ERR_NOMEM;
  (void)snprintf(path, sizeof path, "maps/%s.lua", file);
  s->problems = report;
  s->staging = 1;
  s->plan = plan;
  e = load_with_limits(s, path, FILE_MAP);
  s->plan = NULL;
  free_files(s, &s->staged);
  s->staging = 0;
  if (e == ERR_OK) e = check_plan(s, path, plan);
  s->problems = NULL;
  memset(&im, 0, sizeof im);
  im.s = s;
  im.plan = plan;
  im.hooks = hooks;
  im.name = name;
  if (e == ERR_OK) {
    e = walk(&im);                                        /* counts, and loads the chunks */
    if (e == ERR_OK && import) {
      im.doing = 1;
      limits_begin(s);
      s->deadline_us += 2000000u;                         /* it is rare, and the size of a map is known */
      s->left_command *= 10;
      s->w->facts_extra = (unsigned)(im.c.locs * 2 + im.c.placed * 8);
      e = world_command(s->w, 0, 0, walk, &im);
      s->w->facts_extra = 0;
      limits_end(s);
    }
    if (e == ERR_OK) add_report(report, &im);
    else if (e == ERR_NOMEM) buf_addf(report, "%s: nothing was changed: it is too large to import at once, or memory is short; split the file\n", name);
    else buf_addf(report, "%s: nothing was changed: %s\n", name, err_text(e));
  }
  free_plan(plan);
  mem_free(plan);
  return e;
}

/* Finding them ------------------------------------------------------------- */

typedef struct finding { map_list *list; buffer *problems; int bad; } finding;

static void map_problem(finding *f, const char *file, const char *text)
{
  buf_add_z(f->problems, "maps/");
  log_escape(f->problems, file, strlen(file));
  buf_addf(f->problems, ": %s\n", text);
  f->bad = 1;
}

static err take_map(void *ctx, const char *file)
{
  finding *f = ctx;
  map_list *l = f->list;
  size_t n = strlen(file) - 4;
  if (!content_path_valid(file, n)) { map_problem(f, file, content_path_problem(n)); return ERR_OK; }
  if (strcmp(path_name(file), "all.lua") == 0) { map_problem(f, file, "no map may be called 'all', because that means every map"); return ERR_OK; }
  if (l->count == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 32;
    str **grown = mem_resize(MEM_GENERAL, l->v, cap * sizeof *grown);
    if (!grown) return ERR_NOMEM;
    l->v = grown;
    l->cap = cap;
  }
  l->v[l->count] = str_in(MEM_GENERAL, file, n);
  return l->v[l->count] ? (l->count++, ERR_OK) : ERR_NOMEM;
}

static int by_map_name(const void *a, const void *b)
{
  const str *x = *(const str *const *)a, *y = *(const str *const *)b;
  int d = strcmp(path_name(x->data), path_name(y->data));
  return d ? d : strcmp(x->data, y->data);
}

void script_maps_free(map_list *l)
{
  while (l->count) str_unref(l->v[--l->count]);
  mem_free(l->v);
  memset(l, 0, sizeof *l);
}

const char *script_map_name(const char *path) { return path_name(path); }

err script_maps(script *s, map_list *out, buffer *problems)
{
  char dir[PATH_TEXT_MAX * 2 + 8], text[200];
  finding f;
  size_t i;
  err e;
  memset(out, 0, sizeof *out);
  f.list = out;
  f.problems = problems;
  f.bad = 0;
  config_path(s->cfg, s->cfg->content_dir, "maps", dir, sizeof dir);
  e = dir_tree(dir, ".lua", take_map, &f);
  if (e == ERR_NOT_FOUND) e = ERR_OK;
  if (e != ERR_OK) {
    script_maps_free(out);
    buf_addf(problems, "maps: %s\n", e == ERR_LIMIT ? FOLDERS_PROBLEM : err_text(e));
    return e;
  }
  if (out->count > 1) qsort(out->v, out->count, sizeof *out->v, by_map_name);
  for (i = 1; i < out->count; i++) {
    const char *a = out->v[i - 1]->data, *b = out->v[i]->data;
    if (strcmp(path_name(a), path_name(b)) != 0) continue;
    (void)snprintf(text, sizeof text, "maps/%s.lua is called '%s' too", a, path_name(a));
    (void)snprintf(dir, sizeof dir, "%s.lua", b);
    map_problem(&f, dir, text);
  }
  return f.bad ? ERR_ARG : ERR_OK;
}

err script_map_find(script *s, const char *name, char path[MAP_PATH_MAX], buffer *problems)
{
  map_list l;
  buffer others;                                          /* nobody asked about those */
  size_t i;
  int found = 0;
  err e;
  if (!content_path_valid(name, strlen(name))) { buf_add_z(problems, "that is not the name of a map\n"); return ERR_ARG; }
  (void)snprintf(path, MAP_PATH_MAX, "%s", name);         /* if there is none, the import says so */
  buf_init(&others, MEM_GENERAL, 0);
  e = script_maps(s, &l, &others);
  if (e != ERR_OK && e != ERR_ARG) buf_add(problems, others.data ? others.data : "", others.len); else e = ERR_OK;
  buf_free(&others);
  for (i = 0; e == ERR_OK && i < l.count; i++) {
    const char *it = l.v[i]->data;
    if (strcmp(path_name(it), path_name(name)) != 0) continue;
    if (found++) buf_addf(problems, "maps/%s.lua and maps/%s.lua have the same name\n", l.v[i - 1]->data, it);
    if (found == 1 && !strchr(name, '/')) (void)snprintf(path, MAP_PATH_MAX, "%s", it);
  }
  script_maps_free(&l);
  return e == ERR_OK && found > 1 ? ERR_ARG : e;
}

/* The first start of a server saves everything, and unloads it, when memory gets short. */
static void empty_world(world *w)
{
  idnode *n;
  while ((n = idmap_next(&w->chunks, NULL)) != NULL) chunk_discard(w, (chunk *)(void *)n);
}

err script_maps_try(script *s, buffer *problems)
{
  map_list l;
  size_t i;
  err first = script_maps(s, &l, problems);
  for (i = 0; i < l.count && problems->len < TRY_BYTES; i++) {
    buffer report;
    err e;
    buf_init(&report, MEM_GENERAL, 0);
    if (mem_limit(MEM_WORLD) && mem_used(MEM_WORLD) > mem_limit(MEM_WORLD) / 4 * 3) empty_world(s->w);
    e = script_map(s, l.v[i]->data, 1, NULL, &report);
    if (e == ERR_NOMEM) { buf_clear(&report); empty_world(s->w); e = script_map(s, l.v[i]->data, 1, NULL, &report); }
    if (e != ERR_OK) buf_add(problems, report.data ? report.data : "", report.len);
    if (e != ERR_OK && report.len == 0) buf_addf(problems, "maps/%s.lua: %s\n", l.v[i]->data, err_text(e));
    if (buf_err(&report) != ERR_OK) e = ERR_NOMEM;
    buf_free(&report);
    if (first == ERR_OK) first = e;
  }
  if (i < l.count) buf_add_z(problems, "The other maps were not looked at.\n");
  script_maps_free(&l);
  return first;
}
