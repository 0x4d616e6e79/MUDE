/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Every function a script can call, with everything a script could give it.
 * Whatever happens, the server goes on, a command that failed has changed
 * nothing, and the person who wrote the script is told what was wrong.
 */
#include "stage.h"

#include <stdlib.h>

#include "blob.h"
#include "codec.h"
#include "console.h"
#include "platform_file.h"
#include "platform_time.h"
#include "random.h"
#include "utf8.h"

/* good are arguments that work; options are the names its table takes. */
typedef struct api { const char *f, *good, *options; } api;

#define SEARCH "tag object ref match where limit value x"

static const api apis[] = {
  /* Containers. */
  { "pc.find", "pc, { tag = 'item' }", SEARCH },
  { "pc.find_one", "pc, { tag = 'item' }", SEARCH },
  { "pc.count", "pc, { object = 'thing' }", SEARCH },
  { "here.find", "here, { object = 'rat' }", SEARCH },
  { "here.find_one", "here, { match = 'rat' }", SEARCH },
  { "here.count", "here, { tag = 'creature' }", SEARCH },
  { "pc.each", "pc", NULL },
  { "here.each", "here, { tag = 'creature' }", SEARCH },
  { "pc.create", "pc, 'thing', { value = 2 }, 3", "value name x holds tag count" },
  { "here.create", "here, 'bag', { value = 2 }, 1", "value name x holds tag count" },
  { "pc.get", "pc, 'thing'", NULL },
  { "pc.set", "pc, 'thing', 4", NULL },
  { "pc.add", "pc, 'thing', 2", NULL },
  { "here.get", "here, 'thing'", NULL },
  { "here.set", "here, 'thing', 4", NULL },
  { "here.add", "here, 'thing', 2", NULL },
  { "pc.emit", "pc, 'poke', 2, { a = 1 }", "a" },
  { "here.emit", "here, 'poke', 2, { a = 1 }", "a" },
  /* Locations. */
  { "here.tell", "here, 'hello', pc", NULL },
  { "here.set_terrain", "here, 'floor', { value = 1 }", "value name glyph" },
  { "here.set_region", "here, 'thing'", NULL },
  { "here.characters", "here", NULL },
  { "here.neighbor", "here, 'north'", NULL },
  { "here.exits", "here", NULL },
  /* Characters. */
  { "pc.act", "pc, { action = 'poke', target = rat, data = { 1 } }", "action target distance direction data x" },
  { "pc.act", "pc, 'poke', { distance = 1 }", "target distance direction data" },
  { "pc.step", "pc, 'east'", NULL },
  { "pc.move_to", "pc, there", NULL },
  { "pc.run", "pc, 'go 0'", NULL },
  { "pc.leave_game", "pc", NULL },
  { "npc.step", "npc, 'west'", NULL },
  { "npc.move_to", "npc, there", NULL },
  { "npc.act", "npc, { action = 'poke' }", "action target distance direction data" },
  { "npc.tell", "npc, 'hello'", NULL },
  /* References and objects. */
  { "rat.has_tag", "thing(), 'item'", NULL },
  { "rat.tags", "thing()", NULL },
  { "rat.values", "thing()", NULL },
  { "rat.set", "thing(), { value = 5, x = { 1 } }", "value name x list count holds" },
  { "rat.split", "pc:create('thing', nil, 5), 2", NULL },
  { "rat.move_to", "thing(), here", NULL },
  { "rat.replace", "thing(), 'bag', { value = 1 }", "value name x" },
  { "rat.delete", "thing()", NULL },
  { "rat.after", "thing(), 5", NULL },
  { "rat.cancel_timer", "thing()", NULL },
  { "rat.emit", "rat, 'poke', 1, 'data'", NULL },
  { "rat.spawn", "rat, 'thing', { value = 1 }", "value name x" },
  { "base.has_tag", "base, 'item'", NULL },
  { "base.tags", "base", NULL },
  { "base.values", "base", NULL },
  { "base.set", "base, { value = 5 }", "value name x list" },
  /* The world. */
  { "world.location", "0, 1, 0", NULL },
  { "world.object", "'thing'", NULL },
  { "world.objects", "'item'", NULL },
  { "world.find", "{ tag = 'item', limit = 5 }", SEARCH },
  { "world.ref", "rat.id", NULL },
  { "world.pcs", "", NULL },
  { "world.find_pc", "'Bob'", NULL },
  { "world.pcs_in_range", "here, 3", NULL },
  { "world.locations_in_range", "here, 3", NULL },
  { "world.can_see", "pc, there", NULL },
  { "world.distance", "pc, there", NULL },
  { "world.direction", "pc, there", NULL },
  { "world.path", "pc, there, 20", NULL },
  { "world.tell_all", "'hello', pc", NULL },
  { "world.time", "", NULL },
  { "world.date", "", NULL },
  { "world.commands", "pc", NULL },
  /* Global functions. */
  { "random", "1, 6", NULL },
  { "chance", "50", NULL },
  { "pick", "{ 1, 2, 3 }", NULL },
  { "pick_weighted", "{ a = 1, b = 2 }", "a c" },
  { "shuffle", "{ 1, 2, 3 }", NULL },
  { "dice", "'2d6+1'", NULL },
  { "clamp", "5, 1, 9", NULL },
  { "round", "2.55, 1", NULL },
  { "log", "'a line'", NULL },
  { "print", "'a', 1, true", NULL },
  { "warn", "'careful'", NULL },
  { "use", "'lib/tools'", NULL },
  { "start", "function(a, b) return a end, 1, 2", NULL },
  { "wait", "0.1", NULL },
  /* Writing. */
  { "pc.tell", "pc, 'hello'", NULL },
  { "pc.write", "pc, 'hello'", NULL },
  { "pc.box", "pc, 'hello', { title = 't', width = 20 }", "title color width border align x" },
  { "pc.table", "pc, { { 'a', 1 }, { 'b', 2 } }, { headers = { 'h', 'i' } }", "title headers align color border x" },
  { "pc.columns", "pc, { 'a', 'b', 'c' }, { width = 30 }", "width x" },
  { "pc.bar", "pc, 5, 10, { width = 20, colors = { 'red', 'green' } }", "width color label colors show glyphs x" },
  { "pc.bars", "pc, { { 'HP', 5, 10, color = 'red' }, { 'MP', 3 } }, { title = 't', border = true }", "width color colors show glyphs title border x" },
  { "pc.spark", "pc, { 1, 3, 2 }, { color = 'red' }", "color min max width x" },
  { "pc.graph", "pc, { 1, 3, 2 }, { height = 4 }", "height width min max color title border x" },
  { "pc.grid", "pc, { '#.#', { 'a', false, 'b' } }, { legend = { a = 'red', b = { name = 'b' } }, marks = { { x = 1, y = 2 } }, key = true, labels = true }", "legend marks wide key labels width height x y alt title border color z" },
  { "pc.panels", "pc, { 'one', { 'two', title = 't' } }, { gap = 1 }", "gap border color align width x" },
  { "pc.compass", "pc, { 'north', 'up' }, { color = 'red' }", "color x" },
  { "pc.tree", "pc, { 'a', { 'b', 'c', { 'd', 'e' } } }, { width = 30 }", "width x" },
  { "pc.checklist", "pc, { 'a', { 'b', true } }, { width = 30 }", "width x" },
  { "pc.minimap", "pc, { distance = 3, at = here, locations = { here, there }, pixels = true }", "distance at marks sight locations title border color pixels x" },
  { "pc.progress", "pc, 'Dig', 0.3, { width = 5, stop = function() return false end }", "width color stop x" },
  { "pc.rule", "pc, 'title', { color = 'red' }", "color width x" },
  { "pc.page", "pc, 'hello'", NULL },
  { "pc.clear", "pc", NULL },
  { "pc.bell", "pc", NULL },
  { "pc.draw_map", "pc, { distance = 3, at = here, marks = { { at = there, name = 'n', edge = true }, here } }", "distance at marks sight locations title border color x" },
  { "pc.set_screen", "pc, { width = 60 }", "width height colors utf8 reader map x" },
  /* Reading. */
  { "pc.ask", "pc, 'What? ', { max = 20 }", "default max timeout secret x" },
  { "pc.ask_number", "pc, 'How many? ', { min = 1, max = 5 }", "min max default timeout secret x" },
  { "pc.confirm", "pc, 'Sure?', true", NULL },
  { "pc.menu", "pc, 'Which?', { 'a', { 'b', 2 } }, { cancel = 'none' }", "cancel timeout x" },
  { "pc.ask_lines", "pc, 'Write:', { max = 3 }", "max x" },
  { "pc.pause", "pc, 'Go on'", NULL },
  { "pc.ask_name", "pc, 'Name? '", NULL },
  /* Building text. */
  { "text.box", "'hello', { title = 't', width = 20 }", "title color width border align x" },
  { "text.table", "{ { 'a', 1 }, { 'b', 2 } }, { headers = { 'h', 'i' } }", "title headers align color border x" },
  { "text.columns", "{ 'a', 'b', 'c' }, { width = 30 }", "width x" },
  { "text.bar", "5, 10, { width = 20 }", "width color label colors show glyphs x" },
  { "text.bars", "{ { 'HP', 5, 10, color = 'red' }, { 'MP', 3 } }, { title = 't', border = true }", "width color colors show glyphs title border x" },
  { "text.spark", "{ 1, 3, 2 }, { color = 'red' }", "color min max width x" },
  { "text.graph", "{ 1, 3, 2 }, { height = 4 }", "height width min max color title border x" },
  { "text.grid", "{ '#.#', { 'a', false, 'b' } }, { legend = { a = 'red', b = { name = 'b' } }, marks = { { x = 1, y = 2 } }, key = true, labels = true }", "legend marks wide key labels width height x y alt title border color z" },
  { "text.panels", "{ 'one', { 'two', title = 't' } }, { gap = 1 }", "gap border color align width x" },
  { "text.compass", "{ 'north', 'up' }, { color = 'red' }", "color x" },
  { "text.tree", "{ 'a', { 'b', 'c', { 'd', 'e' } } }, { width = 30 }", "width x" },
  { "text.checklist", "{ 'a', { 'b', true } }, { width = 30 }", "width x" },
  { "text.draw_map", "{ distance = 3, at = here, marks = { { at = there, name = 'n', edge = true }, here } }", "distance at marks sight locations title border color x" },
  { "text.minimap", "{ distance = 3, at = here, locations = { here, there }, pixels = true }", "distance at marks sight locations title border color pixels x" },
  { "pc.text.bars", "{ { 'HP', 5, 10, color = 'red' }, { 'MP', 3 } }, { title = 't', border = true }", "width color colors show glyphs title border x" },
  { "pc.text.spark", "{ 1, 3, 2 }, { color = 'red' }", "color min max width x" },
  { "pc.text.graph", "{ 1, 3, 2 }, { height = 4 }", "height width min max color title border x" },
  { "pc.text.grid", "{ '#.#', { 'a', false, 'b' } }, { legend = { a = 'red', b = { name = 'b' } }, marks = { { x = 1, y = 2 } }, key = true, labels = true }", "legend marks wide key labels width height x y alt title border color z" },
  { "pc.text.panels", "{ 'one', { 'two', title = 't' } }, { gap = 1 }", "gap border color align width x" },
  { "pc.text.compass", "{ 'north', 'up' }, { color = 'red' }", "color x" },
  { "pc.text.tree", "{ 'a', { 'b', 'c', { 'd', 'e' } } }, { width = 30 }", "width x" },
  { "pc.text.checklist", "{ 'a', { 'b', true } }, { width = 30 }", "width x" },
  { "pc.text.draw_map", "{ distance = 3, at = here, marks = { { at = there, name = 'n', edge = true }, here } }", "distance at marks sight locations title border color x" },
  { "pc.text.minimap", "{ distance = 3, at = here, locations = { here, there }, pixels = true }", "distance at marks sight locations title border color pixels x" },
  { "pc.text.bar", "5, 10, { width = 20 }", "width color label colors show glyphs x" },
  { "pc.text.box", "'hello', { title = 't' }", "title color width border align x" },
  { "pc.text.table", "{ { 'a', 1 } }, { headers = { 'h', 'i' } }", "title headers align color border x" },
  { "pc.text.columns", "{ 'a', 'b' }, { width = 30 }", "width x" },
  { "pc.text.rule", "'title', { width = 30 }", "color width x" },
  { "pc.text.wrap", "'some words to wrap', 10, 2", NULL },
  { "pc.text.style", "'abc', 'bold red'", NULL },
  { "text.rule", "'title', { width = 30 }", "color width x" },
  { "text.wrap", "'some words to wrap', 10, 2", NULL },
  { "text.pad", "'a', 10, 'center'", NULL },
  { "text.cut", "'a long line', 5", NULL },
  { "text.width", "'abc'", NULL },
  { "text.strip", "'{red}abc{/}'", NULL },
  { "text.escape", "'{red}abc{/}'", NULL },
  { "text.style", "'abc', 'bold red'", NULL },
  { "text.gradient", "'abcdef', '#ff0000', '#0000ff'", NULL },
  { "text.list", "{ 'a', 'b', 'c' }", NULL },
  { "text.plural", "2, 'goblin'", NULL },
  { "text.article", "'apple'", NULL },
  { "text.capital", "'apple'", NULL },
  /* The libraries of Lua, as far as they are there. */
  { "string.byte", "'abc', 1, 2", NULL },
  { "string.char", "65, 66", NULL },
  { "string.find", "'abc', 'b', 1, true", NULL },
  { "string.format", "'%s %d %5.1f %q %x', 'a', 1, 2.5, 'q', 255", NULL },
  { "string.gmatch", "'a b c', '%a', 1", NULL },
  { "string.gsub", "'abc', '%a', 'x', 2", NULL },
  { "string.len", "'abc'", NULL },
  { "string.lower", "'ABC'", NULL },
  { "string.upper", "'abc'", NULL },
  { "string.match", "'abc', '(b)(c)', 1", NULL },
  { "string.rep", "'ab', 3, ','", NULL },
  { "string.reverse", "'abc'", NULL },
  { "string.sub", "'abc', 2, 3", NULL },
  { "string.pack", "'i4z', 5, 'abc'", NULL },
  { "string.packsize", "'i4i8'", NULL },
  { "string.unpack", "'i4', 'abcdef', 1", NULL },
  { "table.concat", "{ 'a', 'b' }, ',', 1, 2", NULL },
  { "table.insert", "{ 1, 2 }, 1, 3", NULL },
  { "table.move", "{ 1, 2, 3 }, 1, 2, 2, {}", NULL },
  { "table.pack", "1, 2", NULL },
  { "table.remove", "{ 1, 2, 3 }, 2", NULL },
  { "table.sort", "{ 3, 1, 2 }, function(a, b) return a < b end", NULL },
  { "table.unpack", "{ 1, 2, 3 }, 1, 2", NULL },
  { "utf8.char", "228, 8364", NULL },
  { "utf8.codepoint", "'abc', 1, 2, true", NULL },
  { "utf8.codes", "'abc', true", NULL },
  { "utf8.len", "'abc', 1, 2, true", NULL },
  { "utf8.offset", "'abc', 1, 1", NULL },
  { "math.abs", "1", NULL }, { "math.ceil", "1.5", NULL }, { "math.floor", "1.5", NULL },
  { "math.fmod", "7, 3", NULL }, { "math.modf", "1.5", NULL }, { "math.tointeger", "3.0", NULL },
  { "math.type", "1", NULL }, { "math.ult", "1, 2", NULL }, { "math.max", "1, 2", NULL }, { "math.min", "1, 2", NULL },
  { "math.sqrt", "4", NULL }, { "math.exp", "1", NULL }, { "math.log", "8, 2", NULL }, { "math.sin", "1", NULL },
  { "math.cos", "1", NULL }, { "math.tan", "1", NULL }, { "math.asin", "1", NULL }, { "math.acos", "1", NULL },
  { "math.atan", "1, 2", NULL }, { "math.deg", "1", NULL }, { "math.rad", "1", NULL },
  { "assert", "1, 'message'", NULL },
  { "error", "'a mistake', 1", NULL },
  { "ipairs", "{ 1 }", NULL },
  { "pairs", "{ 1 }", NULL },
  { "next", "{ 1, 2 }, 1", NULL },
  { "select", "2, 'a', 'b'", NULL },
  { "tonumber", "'10', 16", NULL },
  { "tostring", "1", NULL },
  { "type", "1", NULL },
  { "getmetatable", "setmetatable({}, {})", NULL },
  { "setmetatable", "{}, { __index = {} }", "__index __newindex __gc __close __metatable __mode __name" },
  { "rawequal", "1, 1", NULL },
  { "rawget", "{ 1 }, 1", NULL },
  { "rawset", "{}, 1, 2", NULL },
  { "rawlen", "{ 1 }", NULL },
  { "pcall", "function(a) return a end, 1", NULL },
  { "xpcall", "function(a) return a end, function(e) return e end, 1", NULL }
};
#define APIS ((int)ARRAY_LEN(apis))

/* What a careless or a hostile script gives. Four make a group, and a group a
 * row for each function. */
#define GROUP 4
static const char *const values[][GROUP] = {
  { "nil", "true", "false", "''" },
  { "0", "-1", "1.5", "2^31" },
  { "math.maxinteger", "math.mininteger", "2^53", "-0.0" },
  { "1e300", "-1e300", "math.huge", "0/0" },
  { "'\\0'", "'\\27[2J\\r\\n\\7'", "'\\xff\\xfe\\x80'", "'\\u{200f}\\u{0301}\\u{1f600}'" },
  { "'{red'", "'{/}{/}{reset}{{{on_#12}'", "'%n%s%d%99999999d'", "'../../../etc/passwd'" },
  { "('x'):rep(100000)", "('{red}x'):rep(9000)", "('\\u{e4}'):rep(33000)", "('\\n'):rep(5000)" },
  { "{}", "{ 1, 'two', { 3 } }", "{ [0] = 1, [-1] = 2, [1.5] = 3, x = 4 }", "{ [{}] = {}, [pc] = pc }" },
  { "cycle()", "many()", "deep()", "setmetatable({}, { __len = function() return math.maxinteger end, __index = function(_, i) return i end })" },
  { "setmetatable({}, { __index = function() error('no') end, __tostring = function() error({}) end, __pairs = function() error() end })",
    "setmetatable({}, { __tostring = function() return 5 end, __name = 7, __len = function() return 'x' end })",
    "setmetatable({ 1 }, { __index = function(t, k) return t[k] end })", "readonly" },
  { "function() end", "function(...) error('from inside', 0) end", "function() while true do end end", "print" },
  { "pc", "npc", "here", "there" },
  { "rat", "gone()", "base", "world.data" },
  { "npc_gone()", "world.location(8388607, 8388607, 8191)", "world", "pc.find" },
  { "liar(-1)", "liar(-5)", "liar(0, 1)", "liar(3, -1)" },                  /* of no length, and of another one each time */
  { "liar(2, 1e15)", "liar(3, 'x')", "{ liar(-1), liar(1, 5) }", "liar(2, 2^40)" }
};
#define GROUPS ((int)ARRAY_LEN(values))

/* The state of the whole world as one number. A chunk may be read in without
 * anything having changed. */
static uint64_t world_sum(const world *w)
{
  uint64_t sum = 0;
  buffer b;
  const idnode *n;
  const link *l;
  buf_init(&b, MEM_GENERAL, 0);
  for (n = NULL; (n = idmap_next(&w->containers, n)) != NULL;) {
    const container *c = (const container *)(const void *)((const char *)n - offsetof(container, by_id));
    if (c->home && c->refs == 0) continue;
    buf_clear(&b);
    CHECK_OK(blob_put_container(c, &b));
    sum += hash_bytes(b.data, b.len) * (n->id | 1) + c->refs;
  }
  for (n = NULL; (n = idmap_next(&w->chunks, n)) != NULL;) {
    const chunk *c = (const chunk *)(const void *)((const char *)n - offsetof(chunk, by_id));
    unsigned i;
    for (i = 0; i < CHUNK_LOCATIONS; i++)
      if (c->terrain[i] || c->region[i]) sum += hash_u64(c->terrain[i] + ((uint64_t)c->region[i] << 32)) * ((n->id ^ i) | 1);
  }
  for (n = NULL; (n = idmap_next(&w->refs, n)) != NULL;) {
    const ref *r = (const ref *)(const void *)((const char *)n - offsetof(ref, by_id));
    sum += hash_u64(r->by_id.id) * (r->count + 3u * r->spawned + 7u * r->due_ms + (r->in ? r->in->by_id.id * 11u : 0));
  }
  for (n = NULL; (n = idmap_next(&w->objects, n)) != NULL;) {
    const object *o = (const object *)(const void *)((const char *)n - offsetof(object, by_id));
    enc e;
    buf_clear(&b);
    enc_init(&e);
    enc_table(&e, o->def.base);
    CHECK_OK(enc_finish(&e, 1, &b));
    enc_free(&e);
    sum += hash_u64(n->id + (o->ref_total << 20)) + hash_bytes(b.data, b.len);
  }
  for (l = w->all_pcs.next; l != &w->all_pcs; l = l->next) {
    const pc *p = LINK_OWNER(const pc, all, l);
    sum += hash_u64(location_id(ID_LOCATION, &p->at)) * p->by_id.id;
  }
  buf_free(&b);
  return sum;
}

/* What the player's terminal received can do no harm to it. */
static int harmless(const char *z)
{
  size_t i, n;
  if (strncmp(z, "\xff\xfb\x01", 3) == 0 || strncmp(z, "\xff\xfc\x01", 3) == 0) z += 3;      /* typing is hidden, or shown again */
  n = strlen(z);
  for (i = 0; i < n; i++) if (((unsigned char)z[i] < 32 && z[i] != '\n') || z[i] == 127) return 0;
  return utf8_valid(z, n);
}

/* Everything a row of apis may use. */
static void add_names(buffer *b)
{
  buf_add_z(b, " local here = pc.location\n local rat = here:find_one{ object = 'rat' }\n local npc = rat.contents\n"
               " local there, base = world.location(2, 1), world.object('thing')\n"
               " local function thing() return pc:create('thing') end\n");
}

static void load_all(stage *g)
{
  buf_clear(&g->problems);
  if (script_load(g->s, NULL, 1, &g->problems) == ERR_OK) return;
  buf_add_c(&g->problems, 0);
  fprintf(stderr, "  %s\n", g->problems.data);
  CHECK(0);
}

/* "go" alone shows that commands still run, "go 2 1" gives the second value as
 * the first argument, and "go 2 tag" as an option. */
static void write_script(stage *g, const api *a, const char *const *group)
{
  buffer b;
  int i;
  buf_init(&b, MEM_GENERAL, 0);
  buf_add_z(&b, "local readonly = {}\nfunction cmd_go(pc, args)\n"
                " if args.text == '' then pc:tell('fine') return end\n");
  add_names(&b);
  buf_add_z(&b, " local function gone() local r = thing() r:delete() return r end\n"
                " local function npc_gone() local r = here:create('rat') local c = r.contents r:delete() return c end\n"
                " local function cycle() local t = { 1 } t.t = t t[2] = { t } return t end\n"
                " local function many() local t = {} for i = 1, 20000 do t[i] = i end return t end\n"
                " local function deep() local t = {} for i = 1, 150 do t = { t } end return t end\n");
  buf_add_z(&b, " local function liar(first, later)\n  local asked = 0\n"
                "  return setmetatable({ 'a', { 'b' }, 'c' }, { __len = function()\n"
                "   asked = asked + 1 return asked > 1 and later or first end })\n end\n"
                " local values = {\n");
  for (i = 0; i < GROUP; i++) buf_addf(&b, "  function() return %s end,\n", group[i]);
  buf_addf(&b, " }\n local f = %s\n local a = table.pack(%s)\n", a->f, a->good);
  buf_add_z(&b, " local which, where = values[tonumber(args.words[1])], tonumber(args.words[2])\n"
                " if where then a[where] = which() a.n = math.max(a.n, where)\n"
                " else\n"
                "  local i = a.n\n"
                "  while type(a[i]) ~= 'table' do i = i - 1 end\n"
                "  a[i][args.words[2]] = which()\n"
                " end\n"
                " f(table.unpack(a, 1, a.n))\n pc:tell('it returned')\nend\n");
  buf_add_c(&b, 0);
  CHECK_OK(buf_err(&b));
  stage_file(g, "commands/go.lua", b.data);
  buf_free(&b);
  load_all(g);
}

static void open_api_stage(stage *g)
{
  stage_basic(g);
  stage_file(g, "lib/tools.lua", "function tool() return 1 end");
  (void)stage_run(g, "pc.location:create('rat') pc:create('thing', { value = 1 })");
}

/* An error a script author can do something with. */
static void check_message(stage *g, const char *line)
{
  static const char *const bad[] = { "bad proxy", "(null)", "argument #-", "lua_", "luaL_", "userdata", ": 0x" };
  buffer b;
  const char *text, *p;
  size_t i;
  buf_init(&b, MEM_GENERAL, 0);
  script_errors(g->s, NULL, &b);
  buf_add_c(&b, 0);
  for (text = b.data; (p = strstr(text, "  during ")) != NULL;) text = p + 1;
  text = strchr(text, '\n');
  CHECK(text != NULL);
  text++;
  if (getenv("MUD_MESSAGES")) {
    FILE *f = fopen(getenv("MUD_MESSAGES"), "a");
    if (f) { (void)fprintf(f, "%s\t%s\t%s", apis[test_row() / (size_t)GROUPS].f, line, text); (void)fclose(f); }
  }
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    if (!strstr(text, bad[i])) continue;
    fprintf(stderr, "  %s: %s\n", line, text);
    test_failed(__FILE__, __LINE__, "the message is of use");
  }
  CHECK(strlen(text) > 10 && strlen(text) < 17000);
  buf_free(&b);
}

/* One command, and answers to whatever it asks in the next ms. */
static void attack(stage *g, const char *line, int terminal, uint64_t ms)
{
  static const char *const answers[] = { "1", "", "yes", "Zed", ".", "2", "x", "." };
  uint64_t before = world_sum(&g->w), errors = script_error_count(g->s), t = time_mono_ms(), took;
  const char *seen = type(g, line);
  size_t i;
  int asked = 0, failed, sorry = strstr(seen, "Something went wrong with that.") != NULL;
  if (!terminal && !harmless(seen)) { fprintf(stderr, "  %s\n", line); test_failed(__FILE__, __LINE__, "only text is written"); }
  for (i = 0; i < ARRAY_LEN(answers) && (console_waiting(&g->at[ALICE]) || ms); i++) {
    asked = 1;
    if (console_waiting(&g->at[ALICE])) seen = type(g, answers[i]);
    else { pass_time(g, ms); ms = 0; seen = seen_by(g, ALICE); }
    CHECK(terminal || harmless(seen));
  }
  took = time_since(time_mono_ms(), t);
  failed = script_error_count(g->s) != errors;
  if (took > 5000) { fprintf(stderr, "  %s took %lu ms\n", line, UL(took)); test_failed(__FILE__, __LINE__, "it does not take long"); }
  if (failed) check_message(g, line);
  CHECK(failed || !sorry);
  if (sorry && !asked && world_sum(&g->w) != before) {
    fprintf(stderr, "  %s\n", line);
    script_said();
    test_failed(__FILE__, __LINE__, "a command that failed changed nothing");
  }
  console_end(&g->at[ALICE]);
  script_player_left(g->s, g->who[ALICE].by_id.id);
  (void)seen_by(g, ALICE);
}

static void check_fine(stage *g)
{
  char why[200];
  if (!world_check(&g->w, why, sizeof why)) { fprintf(stderr, "  broken: %s\n", why); CHECK(0); }
  CHECK_TEXT(type(g, "go"), "fine");
}

static void t_hostile(void)
{
  stage g;
  const api *a = &apis[test_row() / (size_t)GROUPS];
  const char *const *group = values[test_row() % (size_t)GROUPS];
  int terminal = strstr(a->f, ".clear") || strstr(a->f, ".bell");
  char line[80];
  int v, at;
  open_api_stage(&g);
  write_script(&g, a, group);
  for (v = 1; v <= GROUP; v++) {
    const char *o = a->options;
    for (at = 1; at <= 5; at++) {
      (void)snprintf(line, sizeof line, "go %d %d", v, at);
      attack(&g, line, terminal, 0);
    }
    while (o && *o) {
      int n = (int)strcspn(o, " ");
      (void)snprintf(line, sizeof line, "go %d %.*s", v, n, o);
      attack(&g, line, terminal, 0);
      o += n + (o[n] == ' ');
    }
    check_fine(&g);
  }
  stage_close(&g);
}

/* Every function from every place where a script can be running, most of them
 * in the middle of something that the function may change. */
typedef struct place { const char *code; int waits; } place;

static const place places[] = {
  { "attack()", 1 },
  { "pcall(attack) pc:tell('on')", 1 },
  { "xpcall(attack, function(e) attack() return e end)", 1 },
  { "xpcall(function() error('x') end, attack)", 1 },     /* what goes wrong in there is lost */
  { "pc.location:count{ where = function() attack() return true end }", 0 },
  { "for r in pc.location:each() do attack() end", 1 },
  { "for r in pc:each{ object = 'thing' } do attack() r:delete() end", 1 },
  { "world.find{ where = function(r) attack() return true end, limit = 3 }", 0 },
  { "table.sort({ 3, 2, 1 }, function(a, b) attack() return a < b end)", 0 },
  { "('ab'):gsub('.', function() attack() end)", 0 },
  { "local x = setmetatable({}, { __index = function() attack() end }).x", 1 },
  { "tostring(setmetatable({}, { __tostring = function() attack() return 'x' end }))", 0 },
  { "text.table(setmetatable({}, { __len = function() attack() return 1 end, __index = function() attack() return {} end }))", 0 },
  { "pc:menu('?', setmetatable({}, { __len = function() attack() return 1 end, __index = function() attack() return 'x' end }))", 0 },
  { "do local x <close> = setmetatable({}, { __close = function() attack() end }) end", 1 },
  { "do local x <close> = setmetatable({}, { __close = function() attack() end }) error('boom') end", 1 },
  { "pc:act{ action = 'attack' }", 0 },
  { "pc.location:emit('attack')", 0 },
  { "pc.location:create('host'):after(0.05)", 0 },
  { "pc.location:create('host'):delete()", 0 },
  { "start(attack)", 1 },
  { "start(function() start(attack) attack() end)", 1 },
  { "wait(0.05) attack()", 1 }
};

/* What a handler gives away must be of no use to it later. */
#define HOST "object { id = 'host', name = 'host' }\nlocal attack = use('lib/attack').attack\n" \
  "listen { activity = 'attack', handler = 'on_any' }\nlisten { activity = 'create', scope = 'self', handler = 'on_any' }\n" \
  "listen { activity = 'delete', handler = 'on_delete' }\nlisten { activity = 'timer', scope = 'self', handler = 'on_any' }\n" \
  "function on_any(self, event) attack() end\nfunction on_delete(self, event) if event.key == 'host' then attack() end end\n"

static int may_wait(const char *f)
{
  static const char *const fns[] = { "wait", "pc.ask", "pc.ask_number", "pc.confirm", "pc.menu", "pc.ask_lines", "pc.pause", "pc.ask_name", "pc.progress" };
  size_t i;
  for (i = 0; i < ARRAY_LEN(fns); i++) if (strcmp(f, fns[i]) == 0) return 1;
  return 0;
}

static void t_inside(void)
{
  stage g;
  const api *a = &apis[test_row()];
  int terminal = strstr(a->f, ".clear") || strstr(a->f, ".bell");
  size_t i;
  buffer b, prompt;
  char line[40];
  int known;
  open_api_stage(&g);
  buf_init(&b, MEM_GENERAL, 0);
  buf_init(&prompt, MEM_GENERAL, 0);
  buf_add_z(&b, "function attack()\n local pc = world.find_pc('Alice')\n world.data.runs = (world.data.runs or 0) + 1\n"
                " pc:move_to(world.location(0, 0))\n local rat = world.find{ object = 'rat', limit = 1 }[1]\n"
                " if not rat then rat = pc.location:create('rat') end\n if rat.location ~= pc.location then rat:move_to(pc.location) end\n");
  add_names(&b);
  buf_addf(&b, " local f = %s\n local a = table.pack(%s)\n f(table.unpack(a, 1, a.n))\nend\n", a->f, a->good);
  buf_add_c(&b, 0);
  stage_file(&g, "lib/attack.lua", b.data);
  stage_file(&g, "objects/host.lua", HOST);
  stage_file(&g, "prompt.lua", "local attack = use('lib/attack').attack\nfunction prompt(pc) attack() return '> ' end");
  buf_clear(&b);
  buf_add_z(&b, "local attack = use('lib/attack').attack\nlocal places = {\n");
  for (i = 0; i < ARRAY_LEN(places); i++) buf_addf(&b, " function(pc) %s end,\n", places[i].code);
  buf_add_z(&b, "}\nfunction cmd_go(pc, args)\n if args.text == '' then pc:tell('fine') return end\n"
                " if args.text == 'runs' then pc:tell((world.data.runs or 0) .. '') return end\n pc:move_to(world.location(0, 0))\n"
                " if args.text == 'host' then pc.location:create('host') return end\n places[tonumber(args.text)](pc)\nend\n");
  buf_add_c(&b, 0);
  CHECK_OK(buf_err(&b));
  stage_file(&g, "commands/go.lua", b.data);
  buf_free(&b);
  load_all(&g);
  /* One is there from the start, to hear what happens. */
  (void)script_command(g.s, g.who[ALICE].by_id.id, "go host", 7, &known);
  (void)seen_by(&g, ALICE);
  script_player_left(g.s, g.who[ALICE].by_id.id);
  for (i = 0; i < ARRAY_LEN(places); i++) {
    uint64_t errors = script_error_count(g.s);
    long runs = atol(type(&g, "go runs"));
    (void)snprintf(line, sizeof line, "go %lu", UL(i + 1));
    attack(&g, line, terminal, 200);
    if (may_wait(a->f) && !places[i].waits && script_error_count(g.s) == errors) {
      fprintf(stderr, "  %s\n", places[i].code);
      test_failed(__FILE__, __LINE__, "nothing waits in there");
    }
    script_player_left(g.s, g.who[ALICE].by_id.id);
    console_end(&g.at[ALICE]);
    (void)seen_by(&g, ALICE);
    check_fine(&g);
    if (script_error_count(g.s) == errors && atol(type(&g, "go runs")) <= runs) {
      fprintf(stderr, "  %s: %s\n", a->f, places[i].code);
      script_said();
      test_failed(__FILE__, __LINE__, "it was called at all");
    }
    buf_clear(&prompt);
    (void)script_prompt(g.s, g.who[ALICE].by_id.id, &prompt);
    (void)script_run_ready(g.s, 10000000);
    (void)seen_by(&g, ALICE);
    check_fine(&g);
  }
  buf_free(&prompt);
  stage_close(&g);
}

const test_case suite_api[] = {
  { "inside", t_inside, T_ROWS(APIS) },
  { "hostile", t_hostile, T_ROWS(APIS * GROUPS) },
  { NULL, NULL, 0 }
};
