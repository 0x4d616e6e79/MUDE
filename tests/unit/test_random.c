/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Programs that nobody would write. A grammar of the whole script API makes
 * them, mostly sensible and never quite, with handlers that answer every change
 * by making more. Each row makes others, and --seed makes them again.
 *
 * What fails must leave the world exactly as it was, whether it fails by itself,
 * at its end, or wherever its instructions run out. What works must leave a
 * world that holds together, and that is the same after a restart.
 */
#include "stage.h"

#include <stdlib.h>

#include "dump.h"
#include "game.h"
#include "log.h"
#include "platform_time.h"

typedef struct maker { buffer *out; int depth, tasks; } maker;

/* In a template, % and a letter ask for something of that class. The first
 * three of each class need nothing further, so that every program has an end. */
static const char *const numbers[] = {
  "1", "0", "2", "3", "-1", "5", "20", "0.5", "1e15", "math.huge", "-math.huge", "(0/0)", "math.maxinteger", "math.mininteger", "0x7fffffff", "1000000", "%n + %n", "%n * %n", "%n - %n",
  "%n // 2", "#%t", "random(1, 6)", "%c:count(%q)", "%c:get(%o)", "world.time()", "world.distance(%l, %l)", "(tonumber(%e) or 1)", "text.width(%s)", "%r.count", "%r.value", "clamp(%n, 1, 9)",
  "round(%n)", "dice('2d6')", "#%s", "%r.timer", "%h.level", NULL };
static const char *const strings[] = {
  "'value'", "''", "'north'", "'thing'", "'{red}x{/}'", "'{'", "'\\0\\27[31m\\n'", "'\\xff\\xfe'", "'\xc3\xa4\xe2\x82\xac'", "('x'):rep(%n)", "(%s .. %s)", "tostring(%e)", "%r.id", "text.cut(%s, %n)",
  "text.wrap(%s, %n)", "text.box(%s)", "text.table({ %t })", "text.bar(%n, %n)", "(%s):upper()", "%h.name", "text.escape(%s)", "text.pad(%s, 5)", "(%s):sub(%n, %n)", "('%d'):format(3)", "type(%e)",
  "(%s):gsub('.', %f)", "world.direction(%l, %l)", NULL };
static const char *const refs[] = {
  "thing()", "rat", "bag", "thing()", "rat", "bag", "thing()", "pc:create('thing', nil, 3)", "v1", "v2", "v3", "%c:create(%o, %m)", "%c:find_one(%q)", "%r:split(%n)", "%r:replace(%o, %m)", "world.ref(%s)", "world.data", "%r.link", "%r:spawn(%o)", "pick(%c:find(%q))", "%h.owner",
  "%l.terrain", "%l.region", NULL };
static const char *const containers[] = { "pc", "here", "npc", "there", "bag.contents", "%h", "%l", "%r.contents", "%r.container", "%r.holder", "v4", NULL };
static const char *const places[] = { "here", "there", "pc.location", "npc.location", "%h.location", "%r.location", "%l:neighbor(%d)", "world.location(%n, %n, 0)", "world.location(random(-6, 6), random(-6, 6), 0)", "v4", NULL };
static const char *const people[] = { "pc", "npc", "pc", "world.find_pc('Bob')", "%r.contents", "%r.holder", "pick(world.pcs())", "pick(%l:characters())", "v4", NULL };
static const char *const tables[] = { "{}", "{ 1, 2, 3 }", "{ 'a', 'b' }", "{ %e, %e }", "{ { %e }, { %e, %e } }", "{ %k = %e }", "{ %k = { %k = %e } }", "%c:find(%q)", "%r:values()", "%r:tags()", "%m", "world.pcs()",
  "world.path(%l, %l, 20)", "world.cells_in_range(%l, %n)", "shuffle(%t)", "{ [%n] = %e }", "{ [%s] = %e }", "%l:exits()", "setmetatable({}, { __index = %f, __len = %f })", NULL };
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
  "%h:step(%d)", "%h:step(%d)", "%h:move_to(%l)", "%h:tell(%s)", "%h:write(%s)", "%h:box(%s)", "%h:table(%t)", "%h:rule(%s)", "%h:bar(%n, %n)", "%h:draw_map{ distance = %n }", "%h:page(%s)", "world.data.%k = %e",
  "world.tell_all(%s)", "log(%e)", "string.gsub(%s, '.', %f)", "table.sort(%t, %f)", "table.insert(%t, %e)", "table.concat(%t, %s)", "local x <close> = setmetatable({}, { __close = %f }) %S", "pcall(error, %e)", "assert(%e)",
  "error(%e)", "xpcall(%f, %f)", "print(%e, %e)", "v5 = %e", "v6 = %t v6[%n] = %e", "do goto on ::on:: end",
  /* From here on only where something may go on after the command. */
  "start(%f, %e)", "start(function() wait(0.3) %S %S end)", "wait(0.2)", "pc:run(%s)", "v5 = pc:ask(%s, { timeout = 1 })", "v5 = pc:menu(%s, %t, { timeout = 1 })", "v5 = pc:confirm(%s, true)", NULL };
#define TASKS 7

static void make(maker *m, const char *template);

static void any_of(maker *m, const char *const *list)
{
  size_t n = 0;
  while (list[n]) n++;
  if (list == statements && !m->tasks) n -= TASKS;
  make(m, list[test_below(m->depth > 5 || m->out->len > 9000 ? 3 : n)]);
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
static void make_lines(buffer *out, unsigned n, int tasks)
{
  maker m;
  m.out = out;
  m.depth = 0;
  m.tasks = tasks;
  while (n--) make(&m, test_below(8) ? "try(function() %S end)\n" : "do %S end\n");
}

#define PRELUDE "local here = pc.location local there = here:neighbor('east') or here\n" \
  "local rat = here:find_one{ object = 'rat' } or here:create('rat') local npc = rat.contents\n" \
  "local bag = pc:find_one{ object = 'bag' } or pc:create('bag')\nlocal v1, v2, v3, v4, v5, v6\n" \
  "local function thing() return pc:find_one{ object = 'thing' } or pc:create('thing') end\n" \
  "local function try(f, ...) local ok, a = pcall(f, ...) if ok then return a end end\n"

/* An object that answers everything that happens to it, at random. */
static void make_object(buffer *out, const char *head, int tasks)
{
  static const char *const heard[] = { "create", "delete", "enter", "leave", "update", "timer", "poke" };
  size_t i;
  buf_clear(out);
  buf_add_z(out, head);
  buf_add_z(out, "\nlocal function setup(self, event) local pc = event.actor or self.holder or world.find_pc('Alice') return pc, self.location or pc.location end\n");
  for (i = 0; i < ARRAY_LEN(heard); i++) {
    if (test_below(3) == 0) continue;
    buf_addf(out, "listen { activity = '%s', handler = 'on_%s'%s }\nfunction on_%s(self, event)\n", heard[i], heard[i], test_below(4) ? "" : ", scope = 'here'", heard[i]);
    buf_add_z(out, "local pc = event.actor or world.find_pc('Alice') local here = pc.location local there = here local rat, bag = self, self local npc = pc local v1, v2, v3, v4, v5, v6 = self\n"
                   "local function thing() return pc:find_one{ object = 'thing' } or self end\n"
                   "local function try(f, ...) local ok, a = pcall(f, ...) if ok then return a end end\n");
    make_lines(out, 1 + (unsigned)test_below(4), tasks);
    buf_add_z(out, "end\n");
  }
  buf_add_c(out, 0);
}

static const char *const heads[][2] = {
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

static void check_whole(const world *w, const char *code)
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

static void programs(int tasks)
{
  stage g;
  buffer code, before, after;
  int64_t usual;
  unsigned i;
  size_t k;
  buf_init(&code, MEM_GENERAL, 0);
  buf_init(&before, MEM_GENERAL, 0);
  buf_init(&after, MEM_GENERAL, 0);
  stage_basic(&g);
  if (test_below(5)) for (k = 0; k < ARRAY_LEN(heads); k++) { make_object(&code, heads[k][1], tasks); stage_file(&g, heads[k][0], code.data); }
  else for (k = 0; k < ARRAY_LEN(heads); k++) stage_file(&g, heads[k][0], heads[k][1]);
  buf_clear(&g.problems);
  if (script_load(g.s, NULL, 1, &g.problems) != ERR_OK) { buf_add_c(&g.problems, 0); fprintf(stderr, "%s\n%s\n", code.data, g.problems.data); CHECK(0); }
  g.w.now_ms += 1000;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 50;
  usual = g.cfg.v[CFG_SCRIPT_COMMAND_INSTR];
  for (i = 0; i < 20; i++) {
    const char *said;
    int cut = test_below(3) == 0, at_end = !cut && test_below(3) == 0;
    uint64_t began;
    buf_clear(&code);
    buf_add_z(&code, PRELUDE);
    make_lines(&code, 2 + (unsigned)test_below(12), tasks);
    if (at_end) buf_add_z(&code, "error('the end')\n");
    buf_add_c(&code, 0);
    CHECK_OK(buf_err(&code));
    buf_clear(&before);
    world_dump(&g.w, 1, &before);
    g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = cut ? 1000 * (1 + (int64_t)test_below(30)) : usual;
    g.cfg.v[CFG_SCRIPT_HANDLER_INSTR] = g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] / 4 + 1;
    began = time_mono_ms();
    said = stage_run(&g, code.data);
    if (strstr(said, "Enter for more")) said = type(&g, "q");
    if (time_mono_ms() - began > 5000) { fprintf(stderr, "%s\n  took %lu ms\n", code.data, UL(time_mono_ms() - began)); CHECK(0); }
    if (strstr(said, "commands/go.lua:")) { fprintf(stderr, "%s\n  %s\n", code.data, said); CHECK(0); }     /* it does not load */
    is_text(said, code.data);
    if (strstr(said, "wrong")) {
      if (!tasks) {
        buf_clear(&after);
        world_dump(&g.w, 1, &after);
        if (!same_dump(&before, &after)) { fprintf(stderr, "%s\n  after a failure\n", code.data); script_said(); CHECK(0); }
      }
    } else if (at_end && !tasks) { fprintf(stderr, "%s\n  did not fail: %s\n", code.data, said); CHECK(0); }
    check_whole(&g.w, code.data);
    ticks(&g, 1 + (unsigned)test_below(10));
    is_text(seen_by(&g, ALICE), code.data);
    is_text(seen_by(&g, BOB), code.data);
    check_whole(&g.w, code.data);
  }
  CHECK(mem_used(MEM_LUA) < 64u << 20);
  buf_free(&code);
  buf_free(&before);
  buf_free(&after);
  stage_close(&g);
}

/* A whole server: what the programs did is the same after a restart. */
static void t_stored(void)
{
  game g;
  client c;
  buffer code, before, after, places;
  const idnode *n;
  unsigned i;
  size_t k;
  buf_init(&code, MEM_GENERAL, 0);
  buf_init(&before, MEM_GENERAL, 0);
  buf_init(&after, MEM_GENERAL, 0);
  buf_init(&places, MEM_GENERAL, 0);
  bag_content(&g);
  for (k = 0; k < ARRAY_LEN(heads); k++) write_file(&g, heads[k][0], heads[k][1]);
  write_file(&g, "commands/go.lua", "command {} function cmd_go(pc) pc:tell('Nothing.') end");
  write_file(&g, "chargen.lua", "function chargen(session) return { name = 'Alice', start = { x = 0, y = 0, z = 0 }, carries = { 'bag', 'thing', { 'thing', count = 3 } } } end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "alice");
  expect(&g, &c, "1", "Here you are.");
  for (i = 0; i < 12; i++) {
    buf_clear(&code);
    buf_add_z(&code, "command {}\nfunction cmd_go(pc, args)\n" PRELUDE);
    make_lines(&code, 3 + (unsigned)test_below(12), 0);
    buf_add_z(&code, "pc:tell('Finished.')\nend\n");
    buf_add_c(&code, 0);
    write_file(&g, "commands/go.lua", code.data);
    buf_clear(&after);
    if (script_load(server_admin(g.v)->scripts, "commands/go.lua", 1, &after) != ERR_OK) { fprintf(stderr, "%s\n%.*s\n", code.data, (int)after.len, after.data); CHECK(0); }
    buf_clear(&c.in);
    SEND(&c, "go\r\n");
    for (k = 0; k < 1500 && !c.eof && !client_saw(&c, "Finished.") && !client_saw(&c, "wrong"); k++) {
      client_read(&c);
      if (!client_saw(&c, "Finished.") && client_saw(&c, "for more")) { buf_clear(&c.in); SEND(&c, "q\r\n"); }
      server_round(g.v, 2);
    }
    if (client_saw(&c, "for more")) SEND(&c, "q\r\n");
    if (c.eof) {                               /* too much to send: cut off, and may come back */
      client_close(&c);
      sign_in(&g, &c, "alice");
      SEND(&c, "1\r\n");
      CHECK(wait_either(&g, &c, "Here you are.", "Unknown command."));      /* the second if Alice is still there */
    } else if (!client_saw(&c, "Finished.") && !client_saw(&c, "wrong")) { fprintf(stderr, "%s\n  no answer: %.*s\n", code.data, (int)c.in.len, c.in.data); CHECK(0); }
    seconds(&g, 1);
    check_whole(server_world(g.v), code.data);
  }
  settle(&g);
  buf_clear(&before);
  world_dump(server_world(g.v), 0, &before);
  for (n = idmap_next(&server_world(g.v)->chunks, NULL); n; n = idmap_next(&server_world(g.v)->chunks, n)) {
    const chunk *ch = (const chunk *)(const void *)n;
    cellpos p = chunk_cell(ch, 0);
    buf_add(&places, (const char *)&p, sizeof p);
  }
  client_close(&c);
  game_close(&g);
  CHECK_OK(game_open(&g));
  write_file(&g, "commands/go.lua", "command {} function cmd_go(pc) end");
  sign_in(&g, &c, "alice");
  expect(&g, &c, "1", "Here you are.");
  for (k = 0; k < places.len; k += sizeof(cellpos)) {
    chunk *ch;
    cellpos p;
    memcpy(&p, places.data + k, sizeof p);
    CHECK_OK(chunk_get(server_world(g.v), &p, &ch));
    CHECK(!ch->broken);
  }
  buf_clear(&after);
  world_dump(server_world(g.v), 0, &after);
  CHECK(same_dump(&before, &after));
  client_close(&c);
  game_close(&g);
  buf_free(&code);
  buf_free(&before);
  buf_free(&after);
  buf_free(&places);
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
  "  same('bar width', text.width(text.bar(n, other, { width = n })) - text.width(text.bar(n, other, { width = n + 1 })), -1, n, other)\n",
  "end\n",
  NULL
};

static void random_text(buffer *b)
{
  static const char *const pieces[] = { "{red}", "{/}", "{bold}", "{{", "{", "}", "{none}", "{on blue}", "{#ff8800}", " ", " ", "  ", "a", "word", "longerword", "x-y", "tab\there", "\xe6\x97\xa5\xe6\x9c\xac",
    "\xc3\xa4", "e\xcc\x81", "\xf0\x9f\x98\x80", "\xff", "\xe2\x82", "\r", "\033[31m", "\177", "\n", "\n\n", ".", "'", "\"", "\\", "{style name}", "{b", "\xe2\x80\x8b", "\xe2\x80\xae", "\xc2\xa0" };
  size_t n = (size_t)test_below(test_below(4) ? 12 : 80);
  while (n--) buf_add_z(b, pieces[test_below(test_below(3) ? 20 : ARRAY_LEN(pieces))]);
}

static void t_layout(void)
{
  stage g;
  buffer code, words;
  size_t i, k;
  const char *said;
  buf_init(&code, MEM_GENERAL, 0);
  buf_init(&words, MEM_GENERAL, 0);
  stage_basic(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 10000;
  for (i = 0; checks[i]; i++) buf_add_z(&code, checks[i]);
  for (i = 0; i < 12; i++) {
    buf_clear(&words);
    random_text(&words);
    buf_add_z(&code, "check('");
    for (k = 0; k < words.len; k++) buf_addf(&code, "\\%03u", (unsigned)(unsigned char)words.data[k]);
    buf_addf(&code, "', %lu, %lu)\n", UL(1 + test_below(test_below(3) ? 30 : 100)), UL(test_below(12)));
  }
  buf_add_z(&code, "pc:tell('Finished.')\n");
  buf_add_c(&code, 0);
  said = stage_run(&g, code.data);
  if (!strstr(said, "Finished.")) { fprintf(stderr, "%s\n", said); script_said(); CHECK(0); }
  buf_free(&code);
  buf_free(&words);
  stage_close(&g);
}

static void t_programs(void) { programs(0); }
static void t_tasks(void) { programs(1); }

const test_case suite_random[] = {
  { "programs", t_programs, T_ROWS(300) },
  { "tasks", t_tasks, T_ROWS(200) },
  { "stored", t_stored, T_ROWS(150) },
  { "layout", t_layout, T_ROWS(200) },
  { NULL, NULL, 0 }
};
