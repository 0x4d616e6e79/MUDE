/* SPDX-License-Identifier: GPL-2.0-only */
#include "program.h"

#include "console.h"
#include "dump.h"
#include "platform_time.h"

static const uint8_t *from;
static size_t left;

void choose_from(const uint8_t *p, size_t n) { from = p; left = n; }

/* The first is always harmless, so what ends early makes a short program. */
static size_t chosen(size_t n)
{
  size_t v;
  if (!from) return (size_t)test_below(n);
  if (left == 0) return 0;
  v = *from++;
  left--;
  return v % n;
}

typedef struct maker { buffer *out; int depth, tasks; } maker;

/* In a template, % and a letter ask for something of that class. The first
 * three of each class need nothing further, so that every program has an end. */
static const char *const numbers[] = {
  "1", "0", "2", "3", "-1", "5", "20", "0.5", "1e15", "math.huge", "-math.huge", "(0/0)", "math.maxinteger", "math.mininteger", "0x7fffffff", "1000000", "%n + %n", "%n * %n", "%n - %n",
  "%n // 2", "#%t", "random(1, 6)", "%c:count(%q)", "%c:get(%o)", "world.time()", "world.distance(%l, %l)", "(tonumber(%e) or 1)", "text.width(%s)", "%r.count", "%r.value", "clamp(%n, 1, 9)",
  "round(%n)", "dice('2d6')", "#%s", "%r.timer", "%h.level", NULL };
static const char *const strings[] = {
  "'value'", "''", "'north'", "'thing'", "'{red}x{/}'", "'{'", "'\\0\\27[31m\\n'", "'\\xff\\xfe'", "'\xc3\xa4\xe2\x82\xac'", "('x'):rep(%n)", "(%s .. %s)", "tostring(%e)", "%r.id", "text.cut(%s, %n)",
  "text.wrap(%s, %n)", "text.box(%s)", "text.table({ %t })", "text.bar(%n, %n)", "text.spark(%t)", "text.graph(%t, { height = %n })", "text.grid({ %s, %t }, { marks = { { x = %n, y = %n } }, labels = true, wide = %e })", "text.panels({ %s, { %s, title = %s, width = %n } })",
  "text.tree(%t)", "text.checklist(%t)", "text.bars({ { %s, %n, %n } }, { width = %n })", "text.compass(%t)", "%h.text.minimap{ at = %l, distance = %n }", "(%s):upper()", "%h.name", "text.escape(%s)", "text.pad(%s, 5)", "(%s):sub(%n, %n)", "('%d'):format(3)", "type(%e)",
  "(%s):gsub('.', %f)", "world.direction(%l, %l)", NULL };
static const char *const refs[] = {
  "thing()", "rat", "bag", "thing()", "rat", "bag", "thing()", "pc:create('thing', nil, 3)", "v1", "v2", "v3", "%c:create(%o, %m)", "%c:find_one(%q)", "%r:split(%n)", "%r:replace(%o, %m)", "world.ref(%s)", "world.data", "%r.link", "%r:spawn(%o)", "pick(%c:find(%q))", "%h.owner",
  "%l.terrain", "%l.region", NULL };
static const char *const containers[] = { "pc", "here", "npc", "there", "bag.contents", "%h", "%l", "%r.contents", "%r.container", "%r.holder", "v4", NULL };
static const char *const places[] = { "here", "there", "pc.location", "npc.location", "%h.location", "%r.location", "%l:neighbor(%d)", "world.location(%n, %n, 0)", "world.location(random(-6, 6), random(-6, 6), 0)", "v4", NULL };
static const char *const people[] = { "pc", "npc", "pc", "world.find_pc('Bob')", "%r.contents", "%r.holder", "pick(world.pcs())", "pick(%l:characters())", "v4", NULL };
static const char *const tables[] = { "{}", "{ 1, 2, 3 }", "{ 'a', 'b' }", "{ %e, %e }", "{ { %e }, { %e, %e } }", "{ %k = %e }", "{ %k = { %k = %e } }", "%c:find(%q)", "%r:values()", "%r:tags()", "%m", "world.pcs()",
  "world.path(%l, %l, 20)", "world.locations_in_range(%l, %n)", "shuffle(%t)", "{ [%n] = %e }", "{ [%s] = %e }", "%l:exits()", "setmetatable({}, { __index = %f, __len = %f })", NULL };
static const char *const keys[] = { "value", "x", "y", "z", "name", "link", "list", "poked", "blocks_move", "blocks_actions", "is_muted", "glyph", NULL };
static const char *const objects[] = { "'thing'", "'thing'", "'thing'", "'bag'", "'rat'", "'floor'", "'gem'", "'none'", "%s", NULL };
static const char *const mods[] = { "{}", "{ value = 1 }", "nil", "{ %k = %e }", "{ %k = %e, %k = %e }", "{ value = %n }", "{ link = %r }", NULL };
static const char *const searches[] = { "{}", "{ object = 'thing' }", "{ tag = 'item' }", "{ object = %o }", "{ match = %s }", "{ where = %f }", "{ value = %n }", "{ tag = %s, limit = %n }", NULL };
static const char *const functions[] = { "function() end", "function() return 1 end", "function(a) return a end", "function(a, b) %S return %e end", "function(...) return ... end", "function() error(%e) end", "tostring", "pc.tell",
  "print", NULL };
static const char *const directions[] = { "'north'", "'east'", "'south'", "'west'", "'ne'", "'up'", "'all'", "%s", NULL };
static const char *const anything[] = { "1", "nil", "true", "%n", "%s", "%s", "%r", "%c", "%l", "%h", "%t", "%m", "%f", "v1", "v5", "v6", "not %e", "%e == %e", "(%e and %e)", "(%e or %e)", "try(%f)", "world.ref(%e)",
  "%r.%k", "%r[%e]", "%r.base.%k", "%r:has_tag(%s)", "world.can_see(%l, %l)", "chance(50)", "select('#', %e, %e)", "next(%t)", "world.object(%o)", NULL };
static const char *const statements[] = {
  "v1 = %r", "v5 = %e", "%r.%k = %e", "v2 = %r", "v3 = %c:create(%o, %m, %n)", "v4 = %c", "v6 = %t",
  "try(function() %S end)", "try(function() %S %S %S end)", "if %e then %S else %S end", "for i = 1, 4 do %S end", "for _, x in ipairs(%c:find(%q)) do v1 = x %S end",
  "for x in %c:each(%q) do v2 = x %S break end", "for k, v in pairs(%t) do %S end", "while chance(50) do %S end",
  "%r.%k = %e", "%r.value = %n", "%r.link = %r", "%r:set(%m)", "%r:delete()", "%r:move_to(%c)", "%r:move_to(%c)", "v1 = %r:split(%n)", "v1 = %r:replace(%o, %m)", "%r:after(%n)", "%r:after(0.5)", "%r:cancel_timer()",
  "%r:emit('poke', %n, %e)", "v2 = %r:spawn(%o, %m)", "world.object('thing').%k = %e", "world.object(%o):set(%m)", "%c:create(%o, %m, %n)", "%c:create('thing', nil, 3)", "%c:set(%o, %n)", "%c:add(%o, %n)",
  "%c:emit('poke', %n, %e)", "%l:set_terrain(%o, %m)", "%l:set_region(%o)", "%l:tell(%s, %h)", "%h:act{ action = 'poke', target = %r, distance = %n, data = %e }", "%h:act('poke', { distance = 3, direction = %d })",
  "%h:step(%d)", "%h:step(%d)", "%h:move_to(%l)", "%h:tell(%s)", "%h:write(%s)", "%h:box(%s)", "%h:table(%t)", "%h:rule(%s)", "%h:bar(%n, %n)", "%h:draw_map{ distance = %n }", "%h:draw_map{ at = %l, marks = { %l, { at = %r, name = %s, edge = %e } } }", "%h:minimap{ locations = %t, sight = %e, title = %s }", "%h:minimap{ pixels = true, distance = %n, at = %r }",
  "%h:grid({ %s, %s }, { legend = { x = %s }, key = true, border = true })", "%h:graph({ %n, %n, %n })", "%h:spark({ %n, %n })", "%h:panels({ %s, %s })", "%h:tree({ %s, { %s, %s } })", "%h:checklist({ %s, { %s, %e } })", "%h:compass()", "%h:bars({ { %s, %n } })", "%h:page(%s)", "world.data.%k = %e",
  "world.tell_all(%s)", "log(%e)", "string.gsub(%s, '.', %f)", "table.sort(%t, %f)", "table.insert(%t, %e)", "table.concat(%t, %s)", "local x <close> = setmetatable({}, { __close = %f }) %S", "pcall(error, %e)", "assert(%e)",
  "error(%e)", "xpcall(%f, %f)", "print(%e, %e)", "v5 = %e", "v6 = %t v6[%n] = %e", "do goto on ::on:: end",
  /* From here on only where something may go on after the command. */
  "start(%f, %e)", "start(function() wait(0.3) %S %S end)", "wait(0.2)", "v5 = %h:progress(%s, 0.5, { stop = %f })", "start(function() %h:progress(%s, 0.7) %S end)", "pc:run(%s)", "v5 = pc:ask(%s, { timeout = 1 })", "v5 = pc:menu(%s, %t, { timeout = 1 })", "v5 = pc:confirm(%s, true)", NULL };
#define TASKS 9

static void make(maker *m, const char *template);

static void any_of(maker *m, const char *const *list)
{
  size_t n = 0;
  while (list[n]) n++;
  if (list == statements && !m->tasks) n -= TASKS;
  make(m, list[chosen(m->depth > 5 || m->out->len > 9000 ? 3 : n)]);
}

static void make(maker *m, const char *z)
{
  m->depth++;
  for (; *z; z++) {
    if (*z != '%' || (z[1] == 'd' && z[2] == '\'')) { buf_add_c(m->out, *z); continue; }
    switch (*++z) {
      case 'n': any_of(m, numbers); break;
      case 's': any_of(m, strings); break;
      case 'r': any_of(m, refs); break;
      case 'c': any_of(m, containers); break;
      case 'l': any_of(m, places); break;
      case 'h': any_of(m, people); break;
      case 't': any_of(m, tables); break;
      case 'k': any_of(m, keys); break;
      case 'o': any_of(m, objects); break;
      case 'm': any_of(m, mods); break;
      case 'q': any_of(m, searches); break;
      case 'f': any_of(m, functions); break;
      case 'd': any_of(m, directions); break;
      case 'e': any_of(m, anything); break;
      default: CHECK(*z == 'S'); any_of(m, statements); buf_add_c(m->out, ' '); break;
    }
  }
  m->depth--;
}

/* Statements, most of them protected, so that the next ones run too. */
void make_lines(buffer *out, unsigned n, int tasks)
{
  maker m;
  m.out = out;
  m.depth = 0;
  m.tasks = tasks;
  while (n--) make(&m, chosen(8) ? "try(function() %S end)\n" : "do %S end\n");
}

/* An object that answers everything that happens to it, at random. */
void make_object(buffer *out, const char *head, int tasks)
{
  static const char *const heard[] = { "create", "delete", "enter", "leave", "update", "timer", "poke" };
  size_t i;
  buf_clear(out);
  buf_add_z(out, head);
  buf_add_z(out, "\nlocal function setup(self, event) local pc = event.actor or self.holder or world.find_pc('Alice') return pc, self.location or pc.location end\n");
  for (i = 0; i < ARRAY_LEN(heard); i++) {
    if (chosen(3) == 0) continue;
    buf_addf(out, "listen { activity = '%s', handler = 'on_%s'%s }\nfunction on_%s(self, event)\n", heard[i], heard[i], chosen(4) ? "" : ", scope = 'here'", heard[i]);
    buf_add_z(out, "local pc = event.actor or world.find_pc('Alice') local here = pc.location local there = here local rat, bag = self, self local npc = pc local v1, v2, v3, v4, v5, v6 = self\n"
                   "local function thing() return pc:find_one{ object = 'thing' } or self end\n"
                   "local function try(f, ...) local ok, a = pcall(f, ...) if ok then return a end end\n");
    make_lines(out, 1 + (unsigned)chosen(4), tasks);
    buf_add_z(out, "end\n");
  }
  buf_add_c(out, 0);
}

const char *const program_objects[3][2] = {
  { "objects/rat.lua", "object { id = 'rat', name = 'rat', tags = { 'creature' }, value = 1, carries = { { 'thing' } } }" },
  { "objects/thing.lua", "object { id = 'thing', name = 'red thing', tags = { 'item' }, value = 3, list = { 1, 2, { a = 'b' } } }" },
  { "objects/gem.lua", "object { id = 'gem', name = 'gem', tags = { 'item' }, value = 3, max_copies = 5 }" }
};

/* What a player is shown is text, whatever a script does. */
static void is_text(const char *z, const char *code)
{
  size_t i;
  for (i = 0; z[i]; i++) if (((unsigned char)z[i] < 32 && z[i] != '\n' && z[i] != 7) || z[i] == 127) { fprintf(stderr, "%s\n  byte %d at %lu of: %s\n", code, z[i], UL(i), z); CHECK(0); }
}

void check_whole(const world *w, const char *code)
{
  char why[200];
  if (world_check(w, why, sizeof why)) return;
  fprintf(stderr, "%s\n  broken: %s\n", code, why);
  script_said();
  CHECK(0);
}

/* As the server lets time pass: timers get a slice of each tick, however many there are. */
static void ticks(stage *g, unsigned n)
{
  while (n--) {
    g->w.now_ms += 100;
    (void)script_run_timers(g->s, 20000);
    script_tick(g->s);
    (void)script_run_ready(g->s, 50000);
  }
}

void program_try(stage *g, buffer *code, unsigned lines, int cut, int at_end, int tasks)
{
  static buffer before, after;
  const int64_t usual = g->cfg.v[CFG_SCRIPT_COMMAND_INSTR], handler = g->cfg.v[CFG_SCRIPT_HANDLER_INSTR];
  const char *said;
  uint64_t began;
  int wrong, pages;
  buf_init(&before, MEM_GENERAL, 0);
  buf_init(&after, MEM_GENERAL, 0);
  buf_clear(code);
  buf_add_z(code, PRELUDE);
  make_lines(code, lines, tasks);
  if (at_end) buf_add_z(code, "error('the end')\n");
  buf_add_c(code, 0);
  CHECK_OK(buf_err(code));
  world_dump(&g->w, 1, &before);
  if (cut) g->cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 1000 * (int64_t)cut;
  g->cfg.v[CFG_SCRIPT_HANDLER_INSTR] = g->cfg.v[CFG_SCRIPT_COMMAND_INSTR] / 4 + 1;
  began = time_mono_ms();
  said = stage_run(g, code->data);
  wrong = strstr(said, "wrong") != NULL;
  for (pages = 0; strstr(said, "Enter for more"); pages++) {        /* the answer may be on the last page */
    is_text(said, code->data);
    said = type(g, pages < 300 ? "" : "q");
    if (strstr(said, "wrong")) wrong = 1;
  }
  if (time_mono_ms() - began > 5000) { fprintf(stderr, "%s\n  took %lu ms\n", code->data, UL(time_mono_ms() - began)); CHECK(0); }
  if (strstr(said, "commands/go.lua:")) { fprintf(stderr, "%s\n  %s\n", code->data, said); CHECK(0); }     /* it does not load */
  is_text(said, code->data);
  if (wrong) {
    if (!tasks) {
      world_dump(&g->w, 1, &after);
      if (!same_dump(&before, &after)) { fprintf(stderr, "%s\n  after a failure\n", code->data); script_said(); CHECK(0); }
    }
  } else if (at_end && !tasks && pages <= 300) { fprintf(stderr, "%s\n  did not fail: %s\n", code->data, said); CHECK(0); }
  check_whole(&g->w, code->data);
  ticks(g, 1 + (unsigned)chosen(10));
  is_text(seen_by(g, ALICE), code->data);
  /* A timer may have shown her a long text, and that would swallow the next command. */
  for (pages = 0; !tasks && console_waiting(&g->at[ALICE]) && pages < 100; pages++) (void)type(g, "q");
  is_text(seen_by(g, BOB), code->data);
  check_whole(&g->w, code->data);
  g->cfg.v[CFG_SCRIPT_COMMAND_INSTR] = usual;
  g->cfg.v[CFG_SCRIPT_HANDLER_INSTR] = handler;
  buf_free(&before);
  buf_free(&after);
}

/* Whatever a text holds, laying it out keeps its words, and nothing sticks out. */
static const char *const checks[] = {
  "local function lines(t) local l = {} for one in (t .. '\\n'):gmatch('([^\\n]*)\\n') do l[#l + 1] = one end return l end\n",
  "local function squeeze(t) return (text.strip(t):gsub('%s', '')) end\n",
  "local function must(ok, what, ...) if not ok then local t = { what } for i = 1, select('#', ...) do t[#t + 1] = ('%q'):format((select(i, ...))) end error(table.concat(t, ' '), 0) end end\n",
  "local function same(what, a, b, ...) must(a == b, what, a, b, ...) end\n",
  "local function widest(t) local m = 0 for _, l in ipairs(lines(t)) do m = math.max(m, text.width(l)) end return m end\n",
  "local function straight(what, t, ...) local l = lines(t) for i = 2, #l do must(text.width(l[i]) == text.width(l[1]), what, t, ...) end end\n",
  "local function check(s, n, other)\n",
  "  local flat = s:gsub('\\n', ' ')\n",
  "  local e = text.escape(s)\n",
  "  local plain = text.strip(e)\n",
  "  same('escape twice', text.strip(text.escape(plain)), plain, s)\n",
  "  same('escape width', text.width(e), text.width(text.escape(plain)), s)\n",
  "  same('strip twice', text.strip(text.escape(text.strip(s))), text.strip(s), s)\n",
  "  same('strip width', text.width(text.escape(text.strip(s))), text.width(s), s)\n",
  "  local w = text.wrap(s, n)\n",
  "  must(widest(w) <= math.max(n, 2), 'wrap width', w, n, s)\n",
  "  same('wrap words', squeeze(w), squeeze(s), n)\n",
  "  local inner = math.min(other, n - 1)\n",
  "  local hung = text.wrap(s, n, inner)\n",
  "  must(widest(hung) <= math.max(n, inner + 2), 'hanging width', hung, n, inner, s)\n",
  "  same('hanging words', squeeze(hung), squeeze(s), n)\n",
  "  same('wrap twice', (text.wrap(w, n):gsub(' +\\n', '\\n')), (w:gsub(' +\\n', '\\n')), n, s)\n",
  "  local c = text.cut(flat, n)\n",
  "  must(text.width(c) <= n, 'cut width', c, n, flat)\n",
  "  if text.width(flat) <= n then same('cut nothing', text.strip(c), text.strip(flat), n) end\n",
  "  for _, side in ipairs{ 'left', 'right', 'center' } do\n",
  "    local p = text.pad(flat, n, side)\n",
  "    same('pad width', text.width(p), math.max(n, text.width(flat)), n, flat, side)\n",
  "    same('pad words', squeeze(p), squeeze(flat), n, side)\n",
  "  end\n",
  "  same('style', text.strip(text.style(s, 'bold red')), text.strip(s))\n",
  "  same('gradient', text.strip(text.gradient(e, 'red', 'blue')), plain, s)\n",
  "  for _, border in ipairs{ 'ascii', 'line', 'double', 'none' } do\n",
  "    if border ~= 'none' then\n",
  "      straight('box', text.box(s, { border = border }), s)\n",
  "      local b = text.box(s, { border = border, width = n + 6, title = flat })\n",
  "      straight('box', b, n, s)\n",
  "      must(widest(b) <= n + 6, 'box width', b, n, s)\n",
  "      straight('table', text.table({ { flat, n }, { n, flat }, { flat } }, { border = border }), flat)\n",
  "    end\n",
  "    local t = text.table({ { flat, n }, { flat, flat } }, { border = border, headers = { flat, 'n' } })\n",
  "    same('table words', #squeeze(t) >= 4 * #squeeze(flat), true, t, n)\n",
  "  end\n",
  "  local col = text.columns({ flat, 'b', flat, n }, { width = n })\n",
  "  must(widest(col) <= math.max(n, 1), 'columns width', col, n)\n",
  "  if text.width(flat) <= n then same('columns', #squeeze(col), 2 * #squeeze(flat) + 1 + #tostring(n), col, n) end\n",
  "  same('rule width', text.width(text.rule(flat, { width = n + 4 })), n + 4, n, flat)\n",
  "  straight('bars', text.bars({ { flat, other, n } }, { width = n, border = true, title = flat }), flat, n)\n",
  "  local boxes = text.panels({ { s, title = flat }, s, { flat, width = n } }, { border = 'line' })\n",
  "  must(widest(boxes) <= 80, 'panels width', boxes, n, s)\n",
  "  same('panel words', #squeeze(boxes) >= 2 * #squeeze(s) + #squeeze(flat), true, boxes, n, s)\n",
  "  local tree = text.tree({ s, { flat, s } }, { width = n })\n",
  "  must(widest(tree) <= math.max(n, 11), 'tree width', tree, n, s)\n",
  "  same('tree words', #squeeze(tree) >= 2 * #squeeze(s) + #squeeze(flat), true, tree, n, s)\n",
  "  local list = text.checklist({ s, { flat, true } }, { width = n })\n",
  "  must(widest(list) <= math.max(n, 9), 'checklist width', list, n, s)\n",
  "  local chars = {} for _, c in utf8.codes(plain, true) do local z = utf8.char(c) if c < 0x110000 and text.width(z) == 1 and not z:find('[%c{}]') then chars[#chars + 1] = z end end\n",
  "  local ok, grid = pcall(text.grid, { chars, table.concat(chars) }, { border = true, labels = true })\n",
  "  if ok then straight('grid', grid, n, s) must(widest(grid) <= 80, 'grid width', grid, s) end\n",
  "  local curve = {} for i = 1, #s do curve[i] = s:byte(i) end\n",
  "  same('spark width', text.width(text.spark(curve, { width = n })), #s == 0 and 0 or math.min(n, 80), n, s)\n",
  "  if #s > 0 then local g = text.graph(curve, { width = n, height = other + 1, border = true }) straight('graph', g, n, other, s) must(widest(g) <= 80, 'graph width', g) end\n",
  "  same('bar width', text.width(text.bar(n, other, { width = n })) - text.width(text.bar(n, other, { width = n + 1 })), -1, n, other)\n",
  "end\n",
  NULL
};

void layout_start(buffer *code)
{
  size_t i;
  buf_clear(code);
  for (i = 0; checks[i]; i++) buf_add_z(code, checks[i]);
}

void layout_line(buffer *code, const char *p, size_t n, unsigned width, unsigned other)
{
  size_t i;
  buf_add_z(code, "check('");
  for (i = 0; i < n; i++) buf_addf(code, "\\%03u", (unsigned)(unsigned char)p[i]);
  buf_addf(code, "', %u, %u)\n", width, other);
}

void layout_try(stage *g, buffer *code)
{
  const char *said;
  buf_add_z(code, "pc:tell('Finished.')\n");
  buf_add_c(code, 0);
  CHECK_OK(buf_err(code));
  said = stage_run(g, code->data);
  if (!strstr(said, "Finished.")) { fprintf(stderr, "%s\n", said); script_said(); CHECK(0); }
}
