/* SPDX-License-Identifier: GPL-2.0-only */
/* Map files, and what a character sees of the map. */
#include "stage.h"

#include <stdlib.h>

#include "platform_time.h"

/* Remembers placements, as the database will. */
typedef struct memory_of { location at[64]; const str *what[64]; unsigned count, asked; } memory_of;

static int was_placed(void *ctx, const char *map, const location *at, const str *object)
{
  memory_of *m = ctx;
  unsigned i;
  (void)map;
  m->asked++;
  for (i = 0; i < m->count; i++) if (location_same(&m->at[i], at) && str_is(m->what[i], object->data, object->len)) return 1;
  return 0;
}

static err place_it(void *ctx, const char *map, const location *at, const str *object)
{
  memory_of *m = ctx;
  (void)map;
  if (m->count == 64) return ERR_FULL;
  m->at[m->count] = *at;
  m->what[m->count++] = str_ref((str *)object);
  return ERR_OK;
}

static void forget_all(memory_of *m) { while (m->count) str_unref((str *)m->what[--m->count]); }

static void basic_content(stage *g)
{
  static const char *const things[] = {
    "object { id = 'floor', name = 'floor', glyph = '.' }",
    "object { id = 'wall', name = 'wall', glyph = '#', blocks_move = true, blocks_actions = true }",
    "object { id = 'inn', name = 'Inn' }",
    "object { id = 'cup', name = 'cup', tags = { 'item' }, glyph = 'u' }",
    "object { id = 'den', name = 'den' }",
    "listen { activity = 'create', scope = 'self', handler = 'c' }",
    "function c(self) self:spawn('rat') end",
    "object { id = 'rat', name = 'rat', glyph = 'r', carries = { 'cup' } }", NULL
  };
  static const char *const files[] = { "floor", "wall", "inn", "cup", "den", "den", "den", "rat" };
  char path[64], text[400];
  unsigned i;
  text[0] = 0;
  for (i = 0; things[i]; i++) {
    strcat(text, things[i]);
    strcat(text, "\n");
    if (things[i + 1] && strcmp(files[i], files[i + 1]) == 0) continue;
    (void)snprintf(path, sizeof path, "objects/%s.lua", files[i]);
    stage_file(g, path, text);
    text[0] = 0;
  }
}

static err import_as(stage *g, const char *name, int import, memory_of *m, const char *want)
{
  map_hooks h;
  buffer b;
  err e;
  h.ctx = m;
  h.placed = was_placed;
  h.place = place_it;
  buf_init(&b, MEM_GENERAL, 0);
  e = script_map(g->s, name, import, m ? &h : NULL, &b);
  buf_add_c(&b, 0);
  if (want && b.data && !strstr(b.data, want)) fprintf(stderr, "  not seen: %s\n", want);
  if (want && b.data) CHECK_SEES(b.data, want);
  buf_free(&b);
  return e;
}

static object *terrain_at(stage *g, int x, int y, int z)
{
  location p;
  chunk *c;
  p.x = x;
  p.y = y;
  p.z = z;
  CHECK_OK(chunk_get(&g->w, &p, &c));
  return location_terrain(&g->w, c, chunk_index(&p));
}

static int is_named(const object *o, const char *z) { return o ? str_is(o->name, z, strlen(z)) : z[0] == 0; }

static unsigned things_at(stage *g, int x, int y, int z)
{
  location p;
  chunk *c;
  const ref *r;
  unsigned n = 0;
  p.x = x;
  p.y = y;
  p.z = z;
  CHECK_OK(chunk_get(&g->w, &p, &c));
  if (!c->at[chunk_index(&p)]) return 0;
  for (r = c->at[chunk_index(&p)]->first; r; r = r->next) n++;
  return n;
}

static void t_import(void)
{
  static const char *const files[] = {
    "map { origin = { x = 14, y = -2, z = -3 }, region = 'inn',",
    "  legend = { ['#'] = 'wall', ['.'] = 'floor', u = { 'floor', 'cup', { 'cup', { name = 'mug' }, count = 3 } }, d = { 'floor', 'den' } },",
    "  rows = { '#####', '#. d#', '#u..#', '#####' } }",
    "map { origin = { x = 0, y = 100 }, legend = { [ '\\u{e9}' ] = 'floor' }, rows = { '\\u{e9} \\u{e9}' } }", NULL
  };
  stage g;
  memory_of m;
  size_t refs;
  memset(&m, 0, sizeof m);
  CHECK_OK(stage_open(&g));
  basic_content(&g);
  stage_lines(&g, "maps/a.lua", files);
  stage_must_load(&g);
  refs = g.w.refs.count;
  CHECK_OK(import_as(&g, "a", 0, &m, "a: 21 locations from (0, -2, -3) to (18, 100, 0)\nterrain to change: 21, regions to change: 19, objects placed: 3"));
  CHECK_U(g.w.refs.count, refs);                          /* a check changes nothing */
  CHECK(m.count == 0 && is_named(terrain_at(&g, 15, -1, -3), ""));
  CHECK_OK(import_as(&g, "a", 1, &m, "terrain changed: 21, regions changed: 19, objects placed: 3, placed before: 0"));
  /* Across a chunk corner at (16, 0), below ground, with a gap left alone. */
  CHECK(is_named(terrain_at(&g, 14, -2, -3), "wall") && is_named(terrain_at(&g, 18, 1, -3), "wall"));
  CHECK(is_named(terrain_at(&g, 15, -1, -3), "floor") && is_named(terrain_at(&g, 16, -1, -3), ""));
  CHECK(is_named(terrain_at(&g, 0, 100, 0), "floor") && is_named(terrain_at(&g, 1, 100, 0), "") && is_named(terrain_at(&g, 2, 100, 0), "floor"));
  CHECK_U(things_at(&g, 15, 0, -3), 2);
  CHECK_U(things_at(&g, 17, -1, -3), 2);                  /* the den, and the rat its handler made */
  refs = g.w.refs.count;
  CHECK_OK(import_as(&g, "a", 1, &m, "terrain changed: 0, regions changed: 0, objects placed: 0, placed before: 3"));
  CHECK_U(g.w.refs.count, refs);
  /* What somebody dug away comes back; what was placed and taken does not. */
  stage_file(&g, "maps/a.lua", "map { origin = { x = 14, y = -2, z = -3 }, legend = { ['.'] = { 'floor', 'cup' } }, rows = { '.....' } }");
  CHECK_OK(import_as(&g, "a", 1, &m, "terrain changed: 5, regions changed: 0, objects placed: 5"));
  CHECK_OK(import_as(&g, "a", 1, &m, "terrain changed: 0, regions changed: 0, objects placed: 0, placed before: 5"));
  forget_all(&m);
  stage_close(&g);
}

/* None of these may change anything, and each says what is wrong. */
static void t_bad_maps(void)
{
  static const char *const bad[][2] = {
    { "", "there is no map" },
    { "map(1)", "table expected" },
    { "map { }", "origin" },
    { "map { origin = { x = 1 }, legend = {}, rows = { '' } }", "origin.y must be a whole number" },
    { "map { origin = { x = 1.5, y = 1 }, legend = {}, rows = { '' } }", "whole number" },
    { "map { origin = { x = 1e300, y = 1 }, legend = {}, rows = { '' } }", "whole number" },
    { "map { origin = { x = math.maxinteger, y = 1 }, legend = {}, rows = { '' } }", "outside the world" },
    { "map { origin = { x = 0, y = 0, z = 1 << 30 }, legend = {}, rows = { '' } }", "outside the world" },
    { "map { origin = { x = 0, y = 0 }, rows = { '.' } }", "legend" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['..'] = 'floor' }, rows = { '.' } }", "one character" },
    { "map { origin = { x = 0, y = 0 }, legend = { [' '] = 'floor' }, rows = { '.' } }", "one character" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['\\xff'] = 'floor' }, rows = { '.' } }", "one character" },
    { "map { origin = { x = 0, y = 0 }, legend = { [1] = 'floor' }, rows = { '.' } }", "one character" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = {} }, rows = { '.' } }", "needs a terrain" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', { 'cup', count = -1 } } }, rows = { '.' } }", "legend '.'" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', { 'cup', { [{}] = 1 } } } }, rows = { '.' } }", "legend '.'" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'nowhere' }, rows = { '.' } }", "there is no object 'nowhere'" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', 'unicorn' } }, rows = { '.' } }", "there is no object 'unicorn'" },
    { "map { origin = { x = 0, y = 0 }, region = 'atlantis', legend = { ['.'] = 'floor' }, rows = { '.' } }", "there is no region 'atlantis'" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '..', '.{x' } }", "row 2, column 2: '{' is not in the legend" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.\\0.' } }", "not in the legend" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = '...' }", "rows" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { } }", "rows" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { 12 } }", "row 1 is not text" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.' }, colour = 1 }", "map has no 'colour'" },
    { "map { origin = { x = 8388608 - 2, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '....' } }", "edge of the world" },
    { "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = setmetatable({}, { __len = function() return 1 << 40 end }) }", "1 to 4096 rows" },
    { "for i = 1, 300 do map { origin = { x = 0, y = i }, legend = { ['.'] = 'floor' }, rows = { '.' } } end", "at most 256" },
    { "local t = {} for i = 1, 1e9 do t[i] = ('x'):rep(1000) end", "" },
    { "while true do end", "" },
    { "object { id = 'sneaky' }", "" },
    { "command { }", "" },
    { "map {", "expected" }
  };
  stage g;
  size_t i, refs, objects;
  CHECK_OK(stage_open(&g));
  basic_content(&g);
  stage_must_load(&g);
  refs = g.w.refs.count;
  objects = g.w.containers.count;
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    err e;
    stage_file(&g, "maps/bad.lua", bad[i][0]);
    e = import_as(&g, "bad", 1, NULL, bad[i][1]);
    if (e == ERR_OK || g.w.refs.count != refs || g.w.containers.count != objects) { fprintf(stderr, "  map %lu: %s\n", UL(i), bad[i][0]); CHECK(0); }
  }
  CHECK(import_as(&g, "missing", 1, NULL, "") != ERR_OK);
  CHECK(import_as(&g, "../objects/floor", 1, NULL, "not the name of a map") != ERR_OK);
  CHECK(import_as(&g, "", 1, NULL, "not the name") != ERR_OK);
  /* A player's command cannot reach the importer. */
  stage_file(&g, "commands/m.lua", "command {} function cmd_m() map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'wall' }, rows = { '.' } } end");
  stage_must_load(&g);
  (void)type(&g, "m");
  CHECK(is_named(terrain_at(&g, 0, 0, 0), "floor"));
  CHECK_SEES(type(&g, "m"), "went wrong");
  /* A handler that hangs while things are placed is undone alone. */
  stage_file(&g, "objects/trap.lua", "object { id = 'trap' } listen { activity = 'create', scope = 'self', handler = 'c' } function c(self) while true do end end");
  stage_file(&g, "maps/bad.lua", "map { origin = { x = 50, y = 0 }, legend = { ['.'] = 'floor', t = { 'floor', 'trap' } }, rows = { '....t' } }");
  CHECK_OK(script_load(g.s, NULL, 1, &g.problems));
  CHECK_OK(import_as(&g, "bad", 1, NULL, "objects placed: 1"));
  CHECK_U(things_at(&g, 54, 0, 0), 1);
  refs = g.w.refs.count;
  /* One that never comes to an end takes the whole map back. */
  stage_file(&g, "objects/trap.lua", "object { id = 'trap' } listen { activity = 'create', scope = 'self', handler = 'c' } function c(self) self.container:create('trap') end");
  stage_file(&g, "maps/bad.lua", "map { origin = { x = 60, y = 0 }, legend = { ['.'] = 'floor', t = { 'floor', 'trap' } }, rows = { '....t' } }");
  CHECK_OK(script_load(g.s, NULL, 1, &g.problems));
  CHECK(import_as(&g, "bad", 1, NULL, "nothing was changed") != ERR_OK);
  CHECK(is_named(terrain_at(&g, 60, 0, 0), "") && g.w.refs.count == refs);
  stage_close(&g);
}

/* A large map is one command too. */
static void t_large_map(void)
{
  stage g;
  uint64_t from;
  CHECK_OK(stage_open(&g));
  basic_content(&g);
  stage_file(&g, "maps/big.lua", "local r = {} for i = 1, 200 do r[i] = ('.'):rep(198) .. (i % 20 == 0 and 'd' or '.') .. '#' end "
    "map { origin = { x = -100, y = 100 }, region = 'inn', legend = { ['.'] = 'floor', ['#'] = 'wall', d = { 'floor', 'den' } }, rows = r }");
  stage_must_load(&g);
  from = time_mono_ms();
  CHECK_OK(import_as(&g, "big", 1, NULL, "terrain changed: 40000, regions changed: 40000, objects placed: 10"));
  test_note("milliseconds for 40,000 locations", (unsigned long)(time_mono_ms() - from), 0);
  CHECK_OK(import_as(&g, "big", 1, NULL, "terrain changed: 0"));
  stage_close(&g);
}

static void t_sweep_import(void)
{
  stage g;
  memory_of m;
  err e;
  size_t refs;
  memset(&m, 0, sizeof m);
  TRY(stage_open(&g), done);
  basic_content(&g);
  stage_file(&g, "maps/a.lua", "map { origin = { x = 14, y = 10 }, region = 'inn', legend = { ['.'] = 'floor', d = { 'floor', 'den', 'cup' } }, rows = { '..d.', '....' } }");
  TRY(stage_load(&g), done);
  refs = g.w.refs.count;
  e = import_as(&g, "a", 1, &m, NULL);
  if (e == ERR_OK) CHECK(g.w.refs.count > refs);
  else { CHECK_U(g.w.refs.count, refs); if (test_sweeping()) CHECK(1); else CHECK_OK(e); }
  (void)type(&g, "x");
done:
  forget_all(&m);
  stage_close(&g);
}

/* Drawing ------------------------------------------------------------------ */

static void draw_content(stage *g)
{
  basic_content(g);
  stage_file(g, "commands/m.lua", "command {} function cmd_m(pc, args) pc:draw_map{ distance = math.tointeger(tonumber(args.text)) or 2 } end");
  stage_file(g, "maps/room.lua", "map { origin = { x = -2, y = -2 }, legend = { ['.'] = 'floor', ['#'] = 'wall' }, rows = { '#####', '#...#', '#...#', '#...#', '#####' } }");
}

static void put(stage *g, const char *object, const char *mods, int x, int y)
{
  char path[200];
  (void)mods;
  (void)snprintf(path, sizeof path, "world.location(%d, %d):create('%s', %s)", x, y, object, mods);
  stage_file(g, "commands/put.lua", "command {} function cmd_put() end");
  {
    char text[300];
    (void)snprintf(text, sizeof text, "command {} function cmd_put() %s end", path);
    stage_file(g, "commands/put.lua", text);
  }
  stage_must_load(g);
  CHECK_TEXT(type(g, "put"), "");
}

static void t_draw(void)
{
  stage g;
  CHECK_OK(stage_open(&g));
  draw_content(&g);
  stage_must_load(&g);
  CHECK_OK(import_as(&g, "room", 1, NULL, NULL));
  /* Alice at (0, 0), Bob at (1, 0). Walls have no gaps, rooms do. */
  CHECK_TEXT(type(&g, "m 3"), "  #########\n  # . . . #\n  # . @ @ #\n  # . . . #\n  #########");
  CHECK_TEXT(type(&g, "m"), "  #####\n# . . . #\n# . @ @ #\n# . . . #\n  #####");   /* corners are farther */
  /* Walls hide what is behind them, however far one looks. */
  CHECK_SEES(type(&g, "m 5"), "      #########\n      # . . . #\n      # . @ @ #\n");
  /* An item hides terrain, a creature hides an item, a player hides both. */
  put(&g, "cup", "nil", -1, 0);
  CHECK_SEES(type(&g, "m"), "# u @ @ #");
  put(&g, "rat", "nil", -1, 0);
  CHECK_SEES(type(&g, "m"), "# r @ @ #");
  put(&g, "rat", "nil", 1, 0);
  CHECK_SEES(type(&g, "m"), "# r @ @ #");
  /* Wide characters fill both columns, but only with UTF-8. */
  put(&g, "cup", "{ glyph_wide = '\\u{1f37a}' }", 0, 1);
  CHECK_SEES(type(&g, "m"), "# . \xf0\x9f\x8d\xba. #");
  g.at[0].tn.caps.utf8 = 0;
  session_refresh_caps(&g.at[0]);
  CHECK_SEES(type(&g, "m"), "# . u . #");
  stage_close(&g);
}

/* Whatever a glyph is, the picture keeps its shape and nothing escapes. */
static void t_bad_glyphs(void)
{
  static const char *const bad[] = {
    "{ glyph = '' }", "{ glyph = '\\27[2J' }", "{ glyph = '\\n' }", "{ glyph = '\\xff\\xfb' }", "{ glyph = '\\u{301}' }",
    "{ glyph = '\\u{1f37a}' }", "{ glyph = 7 }", "{ glyph = false }", "{ glyph_wide = '\\u{200d}' }", "{ glyph_wide = '\\0' }", "{ glyph = '\\127' }",
    "{ glyph = 'ab' }", "{ glyph = ' u' }", "{ glyph = 'e\\u{301}' }", "{ glyph = '{red}' }", "{ glyph_wide = 'ab' }", "{ glyph_wide = '\\u{1f37a}\\u{1f37a}' }", "{ glyph_wide = '\\u{1f37a} ' }"
  };
  stage g;
  size_t i;
  CHECK_OK(stage_open(&g));
  draw_content(&g);
  stage_must_load(&g);
  CHECK_OK(import_as(&g, "room", 1, NULL, NULL));
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    char text[300];
    const char *t;
    int falls_back = strstr(bad[i], "wide") != NULL;
    put(&g, "cup", bad[i], 0, 1);
    (void)snprintf(text, sizeof text, "  #####\n# . . . #\n# . @ @ #\n# . %c . #\n  #####", falls_back ? 'u' : '.');
    t = type(&g, "m");
    if (strcmp(t, text) != 0) fprintf(stderr, "  glyph %s\n", bad[i]);
    CHECK_TEXT(t, text);
    stage_file(&g, "commands/put.lua", "command {} function cmd_put() for _, r in ipairs(world.location(0, 1):find()) do r:delete() end end");
    stage_must_load(&g);
    (void)type(&g, "put");
  }
  put(&g, "cup", "{ glyph = '{', color = 'nonsense} {clear' }", 0, 1);
  CHECK_SEES(type(&g, "m"), "# . { . #");
  g.at[0].tn.caps.colors = 16777216;
  session_refresh_caps(&g.at[0]);
  put(&g, "cup", "{ color = '#ff0000' }", -1, 1);
  CHECK_SEES(type(&g, "m"), "\033[0;38;2;255;0;0mu\033[0m { . ");
  stage_close(&g);
}

/* Two locations in one character, in the colors of what is there. */
#define UP "\xe2\x96\x80"
#define LOW "\xe2\x96\x84"
static void t_pixels(void)
{
  /* What the script gets, with < for the braces. Alice is at (0, 0) and Bob at (1, 0). */
  static const struct { const char *opts, *want; } shown[] = {
    /* A name, a number, its own shade; a background is a color too; with neither, the one of its kind. */
    { "distance = 1", "<1 on_#606060}" UP "</}<#0000ff on_15}" UP "</}<2 on_14}" UP "</}\n<200}" UP "</} <#606060}" UP "</}" },
    /* The same color goes on, and nothing is drawn where nothing is. */
    { "distance = 1, at = world.location(20, 21)", "<1 on_1}" UP UP "</}\n<1}" UP UP UP "</}" },
    { "distance = 1, at = world.location(20, 20)", "<1 on_1}" UP UP "</}" },                          /* no empty rows */
    { "distance = 1, at = world.location(20, 22)", "<1 on_1}" UP UP "</}<1}" LOW "</}" },             /* only the lower half */
    { "distance = 1, at = world.location(500, 500)", "" },
    /* Marks are pixels as well, with and without a color, and one that is far away stays at the edge. */
    { "distance = 1, marks = { { at = world.location(-1, -1), color = 'gold' }, { at = world.location(0, 1) }, { at = world.location(-900, 0), edge = true, color = 'on_#010203' } }",
      "<#ffd700 on_#010203}" UP "</}<#0000ff on_15}" UP "</}<2 on_14}" UP "</}\n<200}" UP "</}<11}" UP "</}<#606060}" UP "</}" },
    { "distance = 1, locations = { pc }", " <15}" UP "</}" },
    { "distance = 1, locations = {}", "" },
    { "distance = 1, locations = {}, marks = { { at = pc, color = 'black' } }", " <0}" UP "</}" },
    { "distance = 1, locations = {}, marks = { { at = pc, color = 'dim' } }", " <#ff4040}" UP "</}" }
  };
  static const char *const plain[] = {
    "pc:set_screen{ colors = 16 }", "pc:set_screen{ colors = 0 }", "pc:set_screen{ utf8 = false }", "pc:set_screen{ reader = true }"
  };
  size_t i;
  char code[600];
  stage g;
  CHECK_OK(stage_open(&g));
  stage_file(&g, "objects/n.lua", "object { id = 'n', tags = { 'terrain' }, glyph = '.', color = 'red' }");
  stage_file(&g, "objects/s.lua", "object { id = 's', tags = { 'terrain' }, glyph = '.', color = 'bold #00f' }");
  stage_file(&g, "objects/b.lua", "object { id = 'b', tags = { 'terrain' }, glyph = '.', color = 'on_green' }");
  stage_file(&g, "objects/d.lua", "object { id = 'd', tags = { 'terrain' }, glyph = '.' }");
  stage_file(&g, "objects/w.lua", "object { id = 'w', tags = { 'terrain' }, glyph = '.', color = 'dim' }");
  stage_file(&g, "objects/i.lua", "object { id = 'i', tags = { 'terrain' }, glyph = '.', color = '200' }");
  stage_file(&g, "objects/cup.lua", "object { id = 'cup', glyph = 'u' }");
  stage_file(&g, "maps/room.lua", "map { origin = { x = -1, y = -1 }, legend = { n = 'n', s = 's', b = 'b', d = 'd', w = 'w', i = 'i' }, rows = { 'nsb', 'ddd', 'i w' } }");
  stage_file(&g, "maps/field.lua", "map { origin = { x = 19, y = 20 }, legend = { n = 'n' }, rows = { 'nn', 'nn', 'nnn' } }");
  stage_must_load(&g);
  CHECK_OK(import_as(&g, "room", 1, NULL, NULL));
  CHECK_OK(import_as(&g, "field", 1, NULL, NULL));
  g.at[0].tn.caps.colors = 256;
  g.at[0].tn.caps.utf8 = 1;
  session_refresh_caps(&g.at[0]);
  for (i = 0; i < ARRAY_LEN(shown); i++) {
    (void)snprintf(code, sizeof code, "pc:tell((pc.text.minimap{ sight = false, pixels = true, %s }:gsub('{', '<')))", shown[i].opts);
    fprintf(stderr, "  %s\n", shown[i].opts);
    CHECK_TEXT(stage_run(&g, code), shown[i].want);
  }
  /* A single thing may say nonsense; then it looks like any thing. */
  (void)stage_run(&g, "world.location(500, 500):create('cup', { color = 'red} {clear' }) world.location(501, 500):create('cup', { color = 'on_' }) world.location(502, 500):create('cup', { color = 7 })");
  CHECK_TEXT(stage_run(&g, "pc:tell((pc.text.minimap{ sight = false, pixels = true, distance = 1, at = world.location(501, 500) }:gsub('{', '<')))"), "<#c0c0c0}" UP UP UP "</}");
  /* On the screen itself: the upper location is the letter, the lower one what is behind it. */
  CHECK_SEES(stage_run(&g, "pc:minimap{ distance = 1, sight = false, pixels = true }"), "\033[0;31;48;5;");
  /* Who cannot see pixels gets the letters, exactly as without the option. */
  for (i = 0; i < ARRAY_LEN(plain); i++) {
    fprintf(stderr, "  %s\n", plain[i]);
    (void)stage_run(&g, "pc:set_screen{ colors = 256, utf8 = true, reader = false }");
    (void)stage_run(&g, plain[i]);
    CHECK_TEXT(stage_run(&g, "local o = { distance = 1, sight = false } local a = pc.text.minimap(o) o.pixels = true pc:tell(tostring(a == pc.text.minimap(o) and #a > 5))"), "true");
  }
  stage_close(&g);
}

/* Every problem has its place, each thing that is missing is told once, and
 * nothing has changed. */
static void t_where_wrong(void)
{
  static const char *const maps[][3] = {
    { "map { origin = { x = 65, y = 65 }, legend = { ['.'] = 'floor', ['#'] = 'marble' }, rows = { '....', '..##', '##..' } }", "row 2, column 3: there is no object 'marble'", "row 3" },
    { "map { origin = { x = 65, y = 65 }, legend = { ['.'] = 'floor', ['o'] = { 'floor', 'ghost' } }, rows = { '....', '...o' } }", "row 2, column 4: there is no object 'ghost'", "row 1" },
    { "map { origin = { x = 65, y = 65 }, legend = { ['.'] = 'floor', ['o'] = 'ghost' }, rows = { '....' } }", "the legend, not used in any row: there is no object 'ghost'", "row " },
    { "map { origin = { x = 65, y = 65 }, legend = { ['.'] = 'floor' }, rows = { '....', '  ?.' } }", "row 2, column 3: '?' is not in the legend", "row 1" },
    { "map { origin = { x = 8388606, y = 5 }, legend = { ['.'] = 'floor' }, rows = { '..', ' ..' } }", "row 2, column 3: the map goes over the edge of the world", "row 1" },
    { "map { origin = { x = 5, y = 8388607 }, legend = { ['.'] = 'floor' }, rows = { '..', ' ..' } }", "row 2, column 2: the map goes over the edge of the world", "column 3" },
    { "map { origin = { x = 65, y = 65 }, legend = { ['\xc3\xa9'] = 'ghost' }, rows = { '\xc3\xa9' } }", "row 1, column 1: there is no object 'ghost'", "row 2" }
  };
  stage g;
  size_t i, before;
  CHECK_OK(stage_open(&g));
  stage_file(&g, "objects/floor.lua", "object { id = 'floor' }");
  stage_must_load(&g);
  before = g.w.refs.count;
  for (i = 0; i < ARRAY_LEN(maps); i++) {
    int import;
    for (import = 0; import < 2; import++) {
      buffer b;
      buf_init(&b, MEM_GENERAL, 0);
      stage_file(&g, "maps/a.lua", maps[i][0]);
      CHECK(script_map(g.s, "a", import, NULL, &b) != ERR_OK);
      buf_add_c(&b, 0);
      CHECK_SEES(b.data, maps[i][1]);
      if (strstr(b.data, maps[i][2])) { fprintf(stderr, "  %s\n  has: %s\n", b.data, maps[i][2]); CHECK(0); }
      buf_free(&b);
      CHECK_U(g.w.refs.count, before);
      CHECK(is_named(terrain_at(&g, 65, 65, 0), ""));
    }
  }
  stage_close(&g);
}

/* A map that gives terrain other values than before changes just that. */
static void t_again_values(void)
{
  stage g;
  CHECK_OK(stage_open(&g));
  stage_file(&g, "objects/floor.lua", "object { id = 'floor', depth = 0 }");
  stage_file(&g, "maps/a.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor', ['~'] = { { 'floor', { depth = 3, color = 'blue' } } } }, rows = { '.~~' } }");
  stage_file(&g, "commands/look.lua", "command {} function cmd_look(pc) local t = {} for x = 0, 2 do local f = world.location(x, 0).terrain t[#t + 1] = f.depth .. (f.color or '-') .. (f.wet or '') end pc:tell(table.concat(t, ' ')) end");
  stage_file(&g, "commands/wet.lua", "command {} function cmd_wet() world.location(1, 0).terrain.wet = 'w' world.location(0, 0).terrain.wet = 'w' end");
  stage_file(&g, "commands/dry.lua", "command {} function cmd_dry() world.location(2, 0).terrain.depth = 0 end");
  stage_must_load(&g);
  CHECK_OK(import_as(&g, "a", 1, NULL, "terrain changed: 2"));      /* one is floor already */
  CHECK_TEXT(type(&g, "look"), "0- 3blue 3blue");
  CHECK_OK(import_as(&g, "a", 1, NULL, "terrain changed: 0"));
  (void)type(&g, "wet");
  CHECK_OK(import_as(&g, "a", 1, NULL, "terrain changed: 0"));                /* a value the map says nothing about */
  CHECK_TEXT(type(&g, "look"), "0-w 3bluew 3blue");
  (void)type(&g, "dry");
  CHECK_OK(import_as(&g, "a", 0, NULL, "terrain to change: 1"));
  CHECK_TEXT(type(&g, "look"), "0-w 3bluew 0blue");
  CHECK_OK(import_as(&g, "a", 1, NULL, "terrain changed: 1"));
  CHECK_TEXT(type(&g, "look"), "0-w 3bluew 3blue");
  stage_file(&g, "maps/a.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor', ['~'] = { { 'floor', { depth = 5, color = 'blue' } } } }, rows = { '.~~' } }");
  CHECK_OK(import_as(&g, "a", 1, NULL, "terrain changed: 2"));
  CHECK_TEXT(type(&g, "look"), "0-w 5blue 5blue");
  CHECK_OK(import_as(&g, "a", 1, NULL, "terrain changed: 0"));
  stage_close(&g);
}

static void t_small_screens(void)
{
  stage g;
  unsigned w, h, d;
  CHECK_OK(stage_open(&g));
  draw_content(&g);
  stage_must_load(&g);
  for (w = 40; w <= 250; w += 35) for (h = 10; h <= 100; h += 18) for (d = 1; d <= 20; d += 6) {
    char line[16];
    const char *t, *nl;
    size_t lines = 0;
    g.at[0].tn.caps.width = (uint16_t)w;
    g.at[0].tn.caps.height = (uint16_t)h;
    session_refresh_caps(&g.at[0]);
    (void)snprintf(line, sizeof line, "m %u", d);
    for (t = type(&g, line); *t; t = *nl ? nl + 1 : nl) {
      nl = strchr(t, '\n');
      if (!nl) nl = t + strlen(t);
      CHECK((size_t)(nl - t) <= w);
      lines++;
    }
    CHECK(lines >= 1 && lines <= h);
  }
  stage_close(&g);
}

static void t_in_words(void)
{
  stage g;
  CHECK_OK(stage_open(&g));
  draw_content(&g);
  stage_file(&g, "commands/off.lua", "command {} function cmd_off(pc) pc:set_screen{ map = false } end");
  stage_file(&g, "commands/far.lua", "command {} function cmd_far(pc) pc:draw_map{ at = world.location(900, 900), distance = 3 } end");
  stage_must_load(&g);
  CHECK_OK(import_as(&g, "room", 1, NULL, NULL));
  put(&g, "cup", "nil, 3", -1, -1);
  put(&g, "rat", "{ name = '{red}owl' }", 0, 0);
  put(&g, "cup", "{ name = 'secret', glyph = false }", 0, 0);
  g.at[0].tn.caps.reader = 1;
  session_refresh_caps(&g.at[0]);
  CHECK_TEXT(type(&g, "m"), "Nearby: an owl here, 3 cups 1 northwest and Bob 1 east. Ways: north, northeast,\neast, southeast, south, southwest, west, northwest.");
  g.at[0].tn.caps.reader = 0;
  session_refresh_caps(&g.at[0]);
  CHECK_SEES(type(&g, "m"), "@");
  (void)type(&g, "off");
  CHECK_SEES(type(&g, "m"), "Nearby: ");
  CHECK_TEXT(type(&g, "far"), "There is nothing of note nearby.");
  stage_close(&g);
}

/* Things a script may try with draw_map. */
static void t_draw_abuse(void)
{
  static const char *const bad[] = {
    "pc:draw_map(5)", "pc:draw_map{ distance = 0 }", "pc:draw_map{ distance = -1 }", "pc:draw_map{ distance = 1.5 }", "pc:draw_map{ distance = 'x' }",
    "pc:draw_map{ at = 5 }", "pc:draw_map{ at = {} }", "pc:draw_map{ at = pc.text }", "pc:minimap{ distance = 0 }", "pc:minimap{ marks = 5 }", "pc:minimap{ marks = { 5 } }", "pc:minimap{ marks = { { at = pc, color = 5 } } }",
    "pc:minimap{ marks = { { at = pc, edge = 1 } } }", "pc:minimap{ marks = { { at = pc, glyph = '' } } }", "pc:minimap{ marks = { { at = pc, glyph = '\\n' } } }", "pc:minimap{ locations = { pc.location, {} } }", "pc:minimap{ pixels = 1 }",
    "local t = {} for i = 1, 1001 do t[i] = pc end pc:draw_map{ marks = t }", "local t = setmetatable({}, { __len = function() return 1 << 40 end }) pc:draw_map{ locations = t }",
    "local r = pc:create('floor') local m = setmetatable({}, { __index = function(_, k) if k == 1 then r:delete() return r end end, __len = function() return 1 end }) pc:draw_map{ marks = m }",
    "pc.draw_map(nil)", "pc.draw_map(pc.location)"
  };
  stage g;
  size_t i;
  char text[300];
  CHECK_OK(stage_open(&g));
  draw_content(&g);
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    (void)snprintf(text, sizeof text, "command {} function cmd_x(pc) %s end", bad[i]);
    fprintf(stderr, "  %s\n", bad[i]);
    stage_file(&g, "commands/x.lua", text);
    stage_must_load(&g);
    CHECK_SEES(type(&g, "x"), "went wrong");
  }
  /* The largest map, again and again: a limit ends it, and nothing is sent. */
  stage_file(&g, "commands/x.lua", "command {} function cmd_x(pc) while true do pc:draw_map{ distance = 1 << 40 } end end");
  stage_must_load(&g);
  CHECK_SEES(type(&g, "x"), "went wrong");
  stage_close(&g);
}

const test_case suite_map[] = {
  { "import", t_import, T_PLAIN },
  { "bad_maps", t_bad_maps, T_PLAIN },
  { "large_map", t_large_map, T_PLAIN },
  { "import_sweep", t_sweep_import, T_SWEEP },
  { "draw", t_draw, T_PLAIN },
  { "pixels", t_pixels, T_PLAIN },
  { "bad_glyphs", t_bad_glyphs, T_PLAIN },
  { "small_screens", t_small_screens, T_PLAIN },
  { "in_words", t_in_words, T_PLAIN },
  { "where_wrong", t_where_wrong, T_PLAIN },
  { "again_values", t_again_values, T_PLAIN },
  { "draw_abuse", t_draw_abuse, T_PLAIN },
  { NULL, NULL, 0 }
};
