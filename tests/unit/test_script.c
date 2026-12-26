/* SPDX-License-Identifier: GPL-2.0-only */
#include "stage.h"

#include "console.h"
#include "fault.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

#define run stage_run
#define open_basic stage_basic

static void t_values(void)
{
  stage g;
  open_basic(&g);
  CHECK_TEXT(run(&g, "local t = pc:create('thing') t.x = 5 t.n = 1.5 t.s = 'a{red}b' t.b = false t.t = { 1, { 2 }, k = 'v' }\n"
                     "pc:tell(t.x .. ' ' .. t.n .. ' ' .. text.escape(t.s) .. ' ' .. tostring(t.b) .. ' ' .. t.t[2][1] .. t.t.k)"),
             "5 1.5 a{red}b false 2v");
  CHECK_TEXT(run(&g, "local t = pc:find_one{ object = 'thing', x = 5 } pc:tell(tostring(t.missing) .. t.value .. t.base.value .. t.list[3].a)"), "nil33b");
  CHECK_TEXT(run(&g, "local t = pc:find_one{ x = 5 } t.value = nil t.x = nil pc:tell(tostring(t.x) .. t.value)"), "nil3");
  CHECK_TEXT(run(&g, "local t = pc:find_one{ n = 1.5 } t.friend = pc t.where = pc.location pc:tell(t.friend.name .. t.where.x)"), "Alice0");
  CHECK_TEXT(run(&g, "local n = {} for k, v in pairs(pc:find_one{ n = 1.5 }) do n[#n + 1] = k end table.sort(n) pc:tell(table.concat(n, ' '))"),
             "b friend list n name s t value where");
  /* What cannot be stored. */
  CHECK_SEES(run(&g, "local t = pc:create('thing') pc:tell(tostring(pcall(function() t.f = print end)) .. tostring(t.f))"), "falsenil");
  CHECK_SEES(run(&g, "local t, c = pc:create('thing'), {} c.c = c pc:tell(tostring(pcall(function() t.c = c end)))"), "false");
  CHECK_SEES(run(&g, "local t = pc:create('thing') pc:tell(tostring(pcall(function() t.x = 0/0 end)))"), "false");
  CHECK_SEES(run(&g, "local t = pc:create('thing') pc:tell(tostring(pcall(function() t.x = ('x'):rep(4097) end)))"), "false");
  CHECK_SEES(run(&g, "local t = pc:create('thing') pc:tell(tostring(pcall(function() t.x = { [1.5] = 1 } end)))"), "false");
  CHECK_SEES(run(&g, "local t = pc:create('thing') pc:tell(tostring(pcall(function() t.count = 9 end)))"), "false");
  CHECK_SEES(run(&g, "local t = pc:create('thing') pc:tell(tostring(pcall(function() for i = 1, 100 do t['k' .. i] = i end end)) .. #t:values())"), "false0");
  CHECK_SEES(run(&g, "pc:tell(tostring(pcall(pc.create, pc, 'thing', { split = 1 })))"), "false");
  stage_close(&g);
}

static void t_stacks(void)
{
  stage g;
  open_basic(&g);
  CHECK_TEXT(run(&g, "local t = pc:create('thing', nil, 10) local rest = pc:find_one{ object = 'thing' } t.value = 9\n"
                     "pc:tell(t.count .. ' ' .. rest.count .. ' ' .. tostring(t == rest) .. ' ' .. pc:count{ tag = 'item' })"), "1 9 false 10");
  CHECK_TEXT(run(&g, "local t = pc:find_one{ value = 9 } t.value = 3 pc:tell(#pc:find{} .. '')"), "2");
  CHECK_TEXT(run(&g, "pc:tell(#pc:find{} .. ' ' .. pc:find_one{}.count)"), "1 10");             /* merged when it was over */
  CHECK_TEXT(run(&g, "local t = pc:find_one{}:split(4) t:move_to(pc.location) pc:tell(t.count .. ' ' .. pc:count{} .. ' ' .. pc.location:count{})"), "4 6 4");
  CHECK_SEES(run(&g, "pc:tell(tostring(pcall(function() pc:find_one{}:split(99) end)))"), "false");
  CHECK_SEES(run(&g, "local t = pc:find_one{} t:delete() pc:tell(tostring(pcall(function() return t.value end)))"), "false");
  CHECK_SEES(run(&g, "local b = pc:create('bag') pc:tell(tostring(pcall(function() b:move_to(b) end)) .. b.contents:count{})"), "false2");
  CHECK_SEES(run(&g, "local b = pc:find_one{ object = 'bag' } pc:tell(b.contents.owner == b and b.holder.name .. b.location.x)"), "Alice0");
  stage_close(&g);
}

static void t_api_tour(void)
{
  stage g;
  open_basic(&g);
  CHECK_TEXT(run(&g, "pc:tell(args.verb .. '|' .. args.text .. '|' .. #args.words .. '|' .. args.dir)"), "go|north fast|2|north");
  CHECK_TEXT(run(&g, "pc:set('thing', 7) pc:add('thing', -2) pc:tell(pc:get('thing') .. tostring(pc:get('rat')) .. pc:count{})"), "5nil1");
  CHECK_TEXT(run(&g, "local r = pc.location:create('rat') r.name = 'fat brown rat' pc:tell(pc.location:find_one{ match = 'br RA' }.name)"), "fat brown rat");
  CHECK_TEXT(run(&g, "pc:tell(tostring(pc.location:find_one{ match = 'bro ox' }) .. tostring(pc.location:find_one{ match = '' }))"), "nilnil");
  CHECK_TEXT(run(&g, "pc:tell(#pc.location:find{ where = function(r) return r.contents ~= nil end } .. '')"), "1");
  CHECK_TEXT(run(&g, "local ok = pc:act{ action = 'poke' } pc:tell(tostring(ok) .. pc.location:find_one{ object = 'rat' }.poked)"), "true1");
  CHECK_TEXT(run(&g, "pc:tell(pc.location:characters()[2].owner.poked .. ' ' .. #pc.location:characters())"), "1 2");
  CHECK_TEXT(run(&g, "pc:tell(table.concat(pc.location:exits(), ' '))"), "north northeast east southeast south southwest west northwest");
  CHECK_TEXT(run(&g, "pc:tell(tostring(pc:step('east')) .. pc.location.x .. tostring(pc:step('up')))"), "true1false");
  CHECK_TEXT(run(&g, "local p = world.path(pc, world.location(4, 2)) for _, d in ipairs(p) do pc:step(d) end pc:tell(#p .. ' ' .. pc.location.x .. pc.location.y) pc:move_to(world.location(1, 0))"), "3 42");
  CHECK_TEXT(run(&g, "pc:tell(world.distance(pc, world.location(4, 4)) .. world.direction(pc, world.location(1, -5)) .. tostring(world.can_see(pc, world.location(1, -5))))"), "5northtrue");
  CHECK_TEXT(run(&g, "pc:move_to(world.location(0, 0)) pc:tell(#world.pcs() .. #world.pcs_in_range(pc, 0) .. #world.pcs_in_range(pc, 1) .. world.find_pc('Bob').name)"), "212Bob");
  CHECK_TEXT(run(&g, "world.data.season = 'winter' pc:tell(world.data.season .. #world.objects('item') .. world.object('bag').name)"), "winter2bag");
  CHECK_TEXT(run(&g, "local r = pc.location:find_one{ object = 'rat' } pc:tell(tostring(world.ref(r.id) == r) .. tostring(world.ref('9')) .. tostring(world.ref('x')))"), "truenilnil");
  CHECK_TEXT(run(&g, "local r = pc.location:find_one{ object = 'rat' }.contents pc:tell(tostring(r:step('west')) .. r.location.x .. r.name .. tostring(r.is_pc))"), "true-1fat brown ratfalse");
  CHECK_TEXT(run(&g, "local l = pc.location l:set_terrain('thing', { value = 8 }) pc:tell(l.terrain.name .. l.terrain.value .. l.terrain.location.x)"), "red thing80");
  CHECK_TEXT(run(&g, "local d = dice('3d1+4-2') pc:tell(d .. ' ' .. clamp(9, 1, 5) .. round(2.5) .. pick{ 'a' } .. #shuffle{ 1, 2, 3 } .. pick_weighted{ z = 1, y = 0 })"), "5 53a3z");
  CHECK_SEES(run(&g, "pc:tell(world.date().weekday .. type(world.time()))"), "daynumber");
  CHECK_TEXT(run(&g, "pc:tell(world.commands(pc)[1].name)"), "go");
  CHECK_TEXT(run(&g, "local t = pc:create('thing') t:after(2) pc:tell(t.timer .. '') t:cancel_timer() pc:tell(tostring(t.timer))"), "2.0\nnil");
  CHECK_TEXT(run(&g, "local r = pc:create('bag') local t = r:replace('thing', { value = 1 }) pc:tell(t.object .. r.object .. tostring(r == t))"), "thingthingtrue");
  /* Mistakes are explained. */
  CHECK_SEES(run(&g, "local _, e = pcall(function() return pc.foo end) pc:tell(e)"), "a character has no 'foo'");
  CHECK_SEES(run(&g, "local _, e = pcall(function() pc.foo = 1 end) pc:tell(e)"), "nothing can be stored in a character");
  CHECK_SEES(run(&g, "local _, e = pcall(function() pc:create('dragon') end) pc:tell(e)"), "there is no object 'dragon'");
  CHECK_SEES(run(&g, "local _, e = pcall(function() pc:step('sideways') end) pc:tell(e)"), "not a direction");
  CHECK_SEES(run(&g, "local _, e = pcall(function() pc:act{ action = 'timer' } end) pc:tell(e)"), "emitted by the server");
  stage_close(&g);
}

/* What authors mistype is found at once, and the message says what is right. */
static void t_mistyped(void)
{
  static const char *const wrong[][2] = {
    { "pc:box('x', { colour = 'red' })", "box has no 'colour', only: title, color, width, border, align" },
    { "pc:box('x', { 'red' })", "box has no '1'" },
    { "pc:box('x', { border = 'thick' })", "'thick' is not a border, only: none, line" },
    { "pc:box('x', { border = {} })", "border must be text" },
    { "pc:box('x', { align = 'middle' })", "'middle' is not an alignment, only: left, right, center" },
    { "pc:box('x', 'red')", "table expected" },
    { "text.box('x', { [pc] = 1 })", "box has no place for a character" },
    { "pc:table({ { 1 } }, { header = { 'a' } })", "table has no 'header', only: title, headers" },
    { "pc:table({ { 1 } }, { align = 'right' })", "align must be a list" },
    { "pc:table({ { 1 } }, { align = { 1 } })", "align must hold texts" },
    { "pc:columns({ 'a' }, { widht = 1 })", "columns has no 'widht', only: width" },
    { "pc:bar(1, 2, { colour = 'red' })", "bar has no 'colour'" },
    { "pc:bar(0/0, 1)", "a bar needs numbers, not 0/0" },
    { "pc:bar(1, 2, { show = 'all' })", "show must be value, percent or none, not 'all'" },
    { "pc:bar(1, 2, { colors = 'red' })", "colors must be a list of colors" },
    { "pc:bar(1, 2, { colors = { 'red', 'rde' } })", "'rde' is not a color or style" },
    { "pc:bar(1, 2, { glyphs = { '##', '.' } })", "glyph must be one character" },
    { "pc:bar(1, 2, { glyphs = { '#' } })", "glyph must be one character" },
    { "pc:bar(1, 2, { glyphs = { '\\u{4e00}', '.' } })", "equally wide" },
    { "pc:bars({ { 'HP' } })", "bar 1 needs a number after its label" },
    { "pc:bars({ 'HP' })", "bar 1 must be a list: { label, value, max }" },
    { "pc:bars({ { 'HP', 1, 2, 3 } })", "bar 1 has no '4'" },
    { "pc:bars({ { 'HP', 1, 'x' } })", "the largest value of bar 1 must be a number" },
    { "pc:bars({ { 'HP', 1, colour = 'red' } })", "bar 1 has no 'colour'" },
    { "pc:spark({ 1, 'x' })", "value 2 is not a number that can be drawn" },
    { "pc:spark({ 1, 1/0 })", "value 2 is not a number that can be drawn" },
    { "pc:spark({ 1 }, { min = 2, max = 2 })", "min must be less than max" },
    { "pc:graph({ 1 }, { min = 0/0 })", "min must be a number" },
    { "pc:graph({ 1 }, { hight = 3 })", "graph has no 'hight', only: height, width" },
    { "pc:grid({ 5 })", "row 1 of the grid must be text or a list of characters" },
    { "pc:grid({ 'a\\nb' })", "row 1 of the grid has something in it that is not a character to see" },
    { "pc:grid({ 'a\\u{301}' })", "is not a character to see" },
    { "pc:grid({ { 'ab' } })", "cell 1 of row 1 must be one character" },
    { "pc:grid({ 'a' }, { legend = { a = 5 } })", "legend 'a' must be a color or { glyph, color, name }" },
    { "pc:grid({ 'a' }, { legend = { a = { colour = 'red' } } })", "an entry of the legend has no 'colour'" },
    { "pc:grid({ 'a' }, { legend = { a = 'rde' } })", "'rde' is not a color or style" },
    { "pc:grid({ '\\u{4e00}' })", "is too wide for a cell of one column" },
    { "pc:grid({ 'a' }, { marks = { { x = 1 } } })", "mark 1 needs whole numbers as x and y" },
    { "pc:grid({ 'a' }, { marks = { 5 } })", "mark 1 must be a table" },
    { "pc:grid({ 'a' }, { labels = { cols = {} } })", "labels has no 'cols', only: columns, rows" },
    { "pc:grid({ 'a' }, { wide = 1 })", "wide must be true or false" },
    { "pc:grid({ ('x'):rep(1001) })", "a row can have at most 1000 cells" },
    { "local r = {} for i = 1, 1001 do r[i] = 'x' end pc:grid({ r })", "a row can have at most 1000 cells" },
    { "local t = {} for i = 1, 1001 do t[i] = 'x' end pc:grid(t)", "a grid can have at most 1000 entries" },
    { "local r, t = ('x'):rep(1000), {} for i = 1, 101 do t[i] = r end pc:grid(t)", "the text is too long" },
    { "local t = {} for y = 1, 5 do t[y] = {} for x = 1, 60 do t[y][x] = utf8.char(0x100 + y * 60 + x) end end pc:grid(t)", "a grid can have at most 256 different characters" },
    { "pc:panels({ { 'a', titel = 'x' } })", "panel 1 has no 'titel'" },
    { "pc:panels({ {} })", "the text of a panel must be text" },
    { "local t = {} for i = 1, 33 do t[i] = 'x' end pc:panels(t)", "panels can have at most 32 entries" },
    { "pc:compass({ 'nroth' })", "'nroth' is not a direction" },
    { "pc:compass({ 'all' })", "'all' is not a direction" },
    { "text.compass()", "compass needs a list of directions here" },
    { "pc:tree({ { 'a', 5, {} } })", "every branch of a tree must be text" },
    { "local t = { 'x' } t[2] = t pc:tree(t)", "a tree can have at most 16 levels" },
    { "pc:checklist({ {} })", "entry 1 of the checklist must be text or { text, done }" },
    { "pc:checklist({ { 'a', done = true } })", "entry 1 of the checklist has no 'done'" },
    { "pc:draw_map{ marks = { { glyph = 'x' } } }", "at must be a location, a character or a reference" },
    { "pc:draw_map{ marks = { { at = pc, icon = 'x' } } }", "a mark has no 'icon', only: at, glyph" },
    { "pc:draw_map{ marks = { { at = pc, glyph = 'xy' } } }", "glyph must be one character" },
    { "pc:draw_map{ locations = { 5 } }", "everything in locations must be a location" },
    { "pc:draw_map{ locations = pc.location }", "locations must be a list of locations" },
    { "pc:draw_map{ sight = 'no' }", "sight must be true or false" },
    { "pc:draw_map{ pixels = true }", "draw_map has no 'pixels'" },
    { "text.draw_map{}", "draw_map needs at = a location here" },
    { "text.minimap()", "minimap needs at = a location here" },
    { "pc:progress('x')", "number expected" },
    { "pc:progress('x', -1)", "must be 0 to 3600 seconds" },
    { "pc:progress('x', 0/0)", "must be 0 to 3600 seconds" },
    { "pc:progress('x', 1, { stop = true })", "stop must be a function that returns true to stop" },
    { "pc:progress('x', 1, { color = 'rde' })", "'rde' is not a color or style" },
    { "pc.text.nothing('x')", "nothing" },
    { "pc.text.bar = 1", "" },
    { "pc:rule('x', { title = 'y' })", "rule has no 'title'" },
    { "pc:ask('x', { hidden = true })", "ask has no 'hidden', only: default, max, timeout, secret" },
    { "pc:ask_number('x', { minimum = 1 })", "ask_number has no 'minimum'" },
    { "pc:menu('x', { 'a' }, { default = 1 })", "menu has no 'default'" },
    { "pc:ask_lines('x', { min = 1 })", "ask_lines has no 'min'" },
    { "pc:set_screen{ color = 16 }", "set_screen has no 'color'" },
    { "pc:draw_map{ radius = 3 }", "draw_map has no 'radius', only: distance, at" },
    { "pc:act{ action = 'x', range = 3 }", "act has no 'range'" },
    { "pc:act('x', { dir = 'n' })", "act has no 'dir'" }
  };
  stage g;
  size_t i;
  open_basic(&g);
  for (i = 0; i < ARRAY_LEN(wrong); i++) {
    char code[300];
    (void)snprintf(code, sizeof code, "local ok, e = pcall(function() %s end) pc:tell(tostring(ok) .. ' ' .. text.escape(tostring(e)))", wrong[i][0]);
    CHECK_SEES(run(&g, code), "false");
    { const char *seen = run(&g, code); char flat[600]; size_t k; for (k = 0; seen[k] && k + 1 < sizeof flat; k++) flat[k] = seen[k] == '\n' ? ' ' : seen[k]; flat[k] = 0; CHECK_SEES(flat, wrong[i][1]); }   /* long ones are wrapped */
  }
  /* The natural way to say yes and no, and nothing at all. */
  CHECK_SEES(run(&g, "pc:box('inside', { border = true })"), "inside");
  CHECK_TEXT(run(&g, "pc:table({ { 'a' } }, { title = 'You carry', border = 'ascii' })"), "You carry\n+---+\n| a |\n+---+");
  CHECK_SEES(run(&g, "pc:tell(tostring(text.box('x', { border = true }) == text.box('x', { border = 'line' })))"), "true");
  CHECK_SEES(run(&g, "pc:tell(tostring(text.table({ { 'x' } }, { border = false }) == text.table({ { 'x' } }, { border = 'none' })))"), "true");
  CHECK_SEES(run(&g, "pc:tell(tostring(text.box('x', {}) == text.box('x')))"), "true");
  stage_close(&g);
}

static void t_terminal(void)
{
  stage g;
  open_basic(&g);
  CHECK_TEXT(run(&g, "pc:tell('one'):write('two '):write('three')"), "one\ntwo three");
  CHECK_TEXT(run(&g, "pc:write('a  ') pc:write('b')"), "a  b");
  CHECK_TEXT(run(&g, "pc:box('hello', { title = 'T' })"), "┌─ T ───┐\n│ hello │\n└───────┘");
  CHECK_TEXT(run(&g, "pc:table({ { 'sword', 5 }, { 'axe', 12 } }, { headers = { 'Item', 'Cost' } })"),
             "┌───────┬──────┐\n│ Item  │ Cost │\n├───────┼──────┤\n│ sword │    5 │\n│ axe   │   12 │\n└───────┴──────┘");
  CHECK_TEXT(run(&g, "pc:bar(5, 10, { label = 'HP', width = 10 })"), "HP [█████░░░░░] 5/10");
  CHECK_TEXT(run(&g, "pc:set_screen{ reader = true, width = 30 } pc:tell(pc.screen.width .. tostring(pc.screen.reader))"), "80false");
  CHECK_TEXT(run(&g, "pc:box('hello') pc:rule('Part') pc:clear() pc:tell(pc.screen.width .. tostring(pc.screen.reader))"), "hello\nPart\n30true");
  CHECK_TEXT(run(&g, "pc:set_screen{ reader = 'auto', width = 'auto' }"), "");
  CHECK_TEXT(run(&g, "local r = pc.location:create('rat') pc.location:tell('all') pc.location:tell('not me', pc) world.tell_all('not bob', { world.find_pc('Bob') })"), "all\nnot bob");
  CHECK_TEXT(run(&g, "world.find_pc('Bob'):tell('secret')"), "");
  CHECK_TEXT(seen_by(&g, BOB), "secret");
  CHECK_SEES(run(&g, "local t = {} for i = 1, 30 do t[i] = 'line ' .. i end pc:page(table.concat(t, '\\n'))"), "line 22\n-- Enter for more, q to stop -- ");
  CHECK_TEXT(type(&g, ""), "line 23\nline 24\nline 25\nline 26\nline 27\nline 28\nline 29\nline 30");
  CHECK_SEES(run(&g, "pc:page(('line\\n'):rep(100)) pc:tell(pc:ask('Then? '))"), "-- Enter for more");
  CHECK_TEXT(type(&g, "q"), "Then? ");
  CHECK_TEXT(type(&g, "done"), "done");
  CHECK_SEES(run(&g, "pc:page(('line\\n'):rep(100)) pc:tell(pc:ask('Then? '))"), "-- Enter for more");
  CHECK_SEES(type(&g, "xq"), "-- Enter for more");
  CHECK_TEXT(type(&g, "Quit"), "Then? ");
  CHECK_TEXT(type(&g, "q"), "q");
  CHECK_TEXT(run(&g, "pc:tell(text.list{ 'a', 'b', 'c' } .. text.plural(2, 'wolf') .. text.article('owl') .. text.capital('x') .. text.width('{red}ab') .. text.strip('{red}ab') .. text.cut('abcdef', 3) .. text.pad('a', 3, 'right'))"), "a, b and c2 wolvesan owlX2abab…  a");
  stage_close(&g);
}

static void t_questions(void)
{
  stage g;
  open_basic(&g);
  CHECK_TEXT(run(&g, "local a = pc:ask('Name? ') pc:tell('Hello ' .. a)"), "Name? ");
  CHECK_TEXT(type(&g, "{red}Bob"), "Hello {red}Bob");
  CHECK_TEXT(run(&g, "pc:tell(pc:ask('Name?', { default = 'Zed' }))"), "Name? [Zed] ");
  CHECK_TEXT(type(&g, ""), "Zed");
  CHECK_TEXT(run(&g, "pc:tell(pc:ask_number('How many? ', { min = 1, max = 10, default = 4 }) + 1 .. '')"), "How many? [4] ");
  CHECK_TEXT(type(&g, "x"), "Please type a number.\nHow many? [4] ");
  CHECK_TEXT(type(&g, "0"), "It must be at least 1.\nHow many? [4] ");
  CHECK_TEXT(type(&g, "11"), "It must be at most 10.\nHow many? [4] ");
  CHECK_TEXT(type(&g, "nan"), "Please type a number.\nHow many? [4] ");
  CHECK_TEXT(type(&g, ""), "5");
  CHECK_TEXT(run(&g, "pc:tell(tostring(pc:confirm('Sure?')))"), "Sure? [y/n] ");
  CHECK_TEXT(type(&g, ""), "Please answer yes or no.\nSure? [y/n] ");
  CHECK_TEXT(type(&g, "Yes"), "true");
  CHECK_TEXT(run(&g, "local v, i = pc:menu('Pick:', { 'Red', { 'Blue', 42 }, 'Black' }) pc:tell(v .. ' ' .. i)"),
             "Pick:\n 1) Red\n 2) Blue\n 3) Black\nChoose 1-3: ");
  CHECK_TEXT(type(&g, "bl"), "Please choose one of the numbers.\nChoose 1-3: ");
  CHECK_TEXT(type(&g, "4"), "Please choose one of the numbers.\nChoose 1-3: ");
  CHECK_TEXT(type(&g, "blu"), "42 2");
  CHECK_TEXT(run(&g, "pc:tell(tostring(pc:menu('Pick:', {})))"), "nil");
  /* The way out is a line of its own, by number, by name, or with Enter; whatever else stands there. */
  CHECK_TEXT(run(&g, "local v, i = pc:menu('Pick:', { 'Red', 'North' }, { cancel = 'Nothing' }) pc:tell(tostring(v) .. tostring(i))"), "Pick:\n 1) Red\n 2) North\n 3) Nothing\nChoose 1-3: ");
  CHECK_TEXT(type(&g, "4"), "Please choose one of the numbers.\nChoose 1-3: ");
  CHECK_TEXT(type(&g, "no"), "Please choose one of the numbers.\nChoose 1-3: ");
  CHECK_TEXT(type(&g, "3"), "nilnil");
  CHECK_SEES(run(&g, "local v, i = pc:menu('Pick:', { 'Red', 'North' }, { cancel = 'Nothing' }) pc:tell(tostring(v) .. tostring(i))"), "Choose 1-3: ");
  CHECK_TEXT(type(&g, "noth"), "nilnil");
  CHECK_SEES(run(&g, "local v, i = pc:menu('Pick:', { 'Red', 'North' }, { cancel = true }) pc:tell(tostring(v) .. tostring(i))"), " 3) Nothing\n");
  CHECK_TEXT(type(&g, ""), "nilnil");
  CHECK_SEES(run(&g, "local v, i = pc:menu('Pick:', { 'Red', 'North' }, { cancel = 'Nothing' }) pc:tell(tostring(v) .. tostring(i))"), "Choose 1-3: ");
  CHECK_TEXT(type(&g, "2"), "North2");
  CHECK_SEES(run(&g, "local v, i = pc:menu('Pick:', { 'Red' }, { cancel = false }) pc:tell(tostring(v) .. tostring(i))"), "Choose 1-1: ");
  CHECK_TEXT(type(&g, ""), "Please choose one of the numbers.\nChoose 1-1: ");
  CHECK_TEXT(type(&g, "1"), "Red1");
  CHECK_TEXT(run(&g, "pc:tell(pc:ask_lines('Write:'))"), "Write:\n> ");
  CHECK_TEXT(type(&g, "one"), "> ");
  CHECK_TEXT(type(&g, "two"), "> ");
  CHECK_TEXT(type(&g, "."), "one\ntwo");
  CHECK_TEXT(run(&g, "local r = pc.location:create('rat') pc:tell(tostring(r.contents:ask('?'))) r.contents:tell('x'):box('y')"), "nil");
  CHECK_TEXT(run(&g, "wait(1) pc:tell('later')"), "");
  pass_time(&g, 900);
  CHECK_TEXT(seen_by(&g, ALICE), "");
  pass_time(&g, 200);
  CHECK_TEXT(seen_by(&g, ALICE), "later");
  CHECK_TEXT(run(&g, "pc:run('go2') start(function(a) wait() pc:tell(a) end, 'started') pc:tell('first')"), "first\nUnknown command.");
  pass_time(&g, 100);
  CHECK_TEXT(seen_by(&g, ALICE), "started");
  CHECK_TEXT(run(&g, "for p in pc.location:each{ tag = 'creature' } do p:delete() end pc:pause() pc:tell('on')"), "Press Enter to go on. ");
  CHECK_TEXT(type(&g, "whatever"), "on");
  stage_close(&g);
}

/* What changes something returns it; what somebody hears, they hear once. */
static void t_chains(void)
{
  stage g;
  open_basic(&g);
  CHECK_TEXT(run(&g, "local l = pc.location pc:tell(tostring(pc:move_to(l) == pc) .. tostring(l:set_terrain('floor') == l) .. tostring(l:tell('') == l))"), "\ntruetruetrue");
  CHECK_TEXT(run(&g, "local r = pc:create('thing') pc:tell(tostring(r:after(5) == r) .. tostring(r:cancel_timer() == r) .. tostring(r:set{ a = 1 } == r) .. tostring(pc:set('thing', 4) == pc))"), "truetruetruetrue");
  CHECK_TEXT(run(&g, "pc:tell(round(3.14159, 2) .. ' ' .. round(2.5) .. ' ' .. round(-1.25, 1) .. ' ' .. round(1234, -2) .. ' ' .. round(7, 3))"), "3.14 3 -1.2 1200 7");
  CHECK_TEXT(run(&g, "pc:tell(round(1e300, 2) .. ' ' .. round(5, 1e6) .. ' ' .. tostring(pcall(round, 'x')) .. ' ' .. round(1.5, -400))"), "1e+300 5 false 0");
  /* The rat owns the container the fact comes from, and it is what the fact is about. */
  CHECK_TEXT(run(&g, "local r = pc.location:create('rat') r.contents:emit('poke') r.contents:emit('poke', 3)"), "");
  CHECK_TEXT(run(&g, "pc:tell(pc.location:find_one{ object = 'rat' }.poked .. '')"), "2");
  CHECK_TEXT(run(&g, "local r = pc.location:find_one{ object = 'rat' } r.poked = nil r:emit('poke', 5) r:emit('poke')"), "");
  CHECK_TEXT(run(&g, "pc:tell(pc.location:find_one{ object = 'rat' }.poked .. '')"), "2");
  /* More changes than the queue of facts can hold, but nobody listens to them. */
  CHECK_TEXT(run(&g, "for i = 1, 3000 do world.data.x = i end pc:tell(world.data.x .. '')"), "3000");
  /* The log says why it ended, not what else went wrong at that moment. */
  CHECK_SEES(run(&g, "while true do pcall(error, 'mistake') end"), "Something went wrong");
  buf_clear(&g.problems);
  log_recent(LOG_SCRIPT, 1, "", 0, &g.problems);
  buf_add_c(&g.problems, 0);
  CHECK(strstr(g.problems.data, "stopped: ") && !strstr(g.problems.data, "mistake"));
  stage_close(&g);
}

/* An attack must fail because of a limit. Failing over a mistake in the
 * attack itself would prove nothing. */
static int by_a_limit(void)
{
  static const char *const reasons[] = {
    "stopped: ", "not enough memory", "limit reached", "out of memory", "timed out", "stack overflow", ": full", "nested too deep"
  };
  buffer b;
  size_t i;
  int found = 0;
  buf_init(&b, MEM_GENERAL, 0);
  log_recent(LOG_SCRIPT, 1, "", 0, &b);
  buf_add_c(&b, 0);
  for (i = 0; b.data && i < ARRAY_LEN(reasons); i++) found |= strstr(b.data, reasons[i]) != NULL;
  buf_free(&b);
  return found;
}

/* Each of these must be stopped, leave no trace, and hurt nobody else. */
static void attack(stage *g, const char *code)
{
  char body[7000];
  uint64_t count = script_error_count(g->s), from = time_mono_ms(), took;
  const char *text;
  fprintf(stderr, "  trying: %s\n", code);                /* shown only if the test fails */
  (void)snprintf(body, sizeof body, "pc:create('bag') pc:tell('trace') %s", code);
  text = run(g, body);
  took = time_mono_ms() - from;
  if (!strstr(text, "Something went wrong") || strstr(text, "trace") || script_error_count(g->s) == count || took > 3000 ||
      (strstr(code, "error(") == NULL && !by_a_limit())) {
    fprintf(stderr, "  attack: %s\n  seen: %s\n  took %lu ms\n", code, text, UL(took));
    script_said();
    CHECK(0);
  }
  CHECK_U(g->w.log.depth, 0);
  CHECK_TEXT(run(g, "pc:tell(pc:count{ object = 'bag' } .. '')"), "0");
}

static const char *const codes[] = {
    "while true do end",
    "while true do pcall(function() while true do end end) end",
    "while true do xpcall(function() while true do end end, function() while true do end end) end",
    "local function f() return pcall(f) end while true do f() end",
    "local function f() f() end f()",
    "local function f() return f() end f()",
    "string.find(('a'):rep(200), ('a-'):rep(4) .. 'b')",
    "string.gsub(('a'):rep(100000), '.-b', '')",
    "for i = 1, 1e9 do string.find(('a'):rep(3000), ('a?'):rep(30) .. ('a'):rep(30)) end",
    "table.concat(setmetatable({}, { __len = function() return 1e15 end, __index = function() return 'x' end }))",
    "table.sort(setmetatable({}, { __len = function() return 1e9 end, __index = function() return 1 end }))",
    "table.move({}, 1, 1e15, 2)",
    "local s = ('x'):rep(1000000) for i = 1, 1e9 do s:upper() end",
    "local s = ('x'):rep(1000000) for i = 1, 1e9 do s:reverse() end",
    "local s = ('x'):rep(4000000) while true do local t = s .. 'y' end",
    "local t = {} for i = 1, 1e9 do t[i] = {} end",
    "local t = {} while true do t = { t } end",
    "local s = 'x' while true do s = s .. s end",
    "for i = 1, 1e9 do world.find{} end",
    "for i = 1, 1e9 do pc:tell('spam') end",
    "for i = 1, 1e9 do pc:box(('spam '):rep(200)) end",
    "for i = 1, 1e9 do world.locations_in_range(pc, 20) end",
    "for i = 1, 1e9 do world.path(pc, world.location(1000, 1000), 1000) end",
    "for i = 1, 1e9 do start(function() end) end",
    "for i = 1, 1e9 do pc:run('go') end",
    "for i = 1, 1e9 do pc:create('bag') end",
    "local r = pc.location:create('rat') while true do pc:act{ action = 'poke' } end",
    "setmetatable({}, { __index = function(t, k) return t[k] end }).x()",
    "local t = setmetatable({}, { __tostring = function() while true do end end }) pc:tell(tostring(t))",
    "local t <close> = setmetatable({}, { __close = function() while true do end end }) error('x')",
    "local t <close> = setmetatable({}, { __close = function() error('again') end }) error('x')",
    "error(setmetatable({}, { __tostring = function() while true do end end }))",
    "error()",
    "error(nil)",
    "error({})",
    "table.sort({ 3, 2, 1, 5, 4 }, function() while true do end end)",
    "string.gsub('x', 'x', function() while true do end end)",
    "for i = 1, 1e9 do dice('1000d6') end",
    "for i = 1, 1e9 do pc:find{ where = function() return true end } end",
    "local s = ('{red}'):rep(13000) while true do text.wrap(s, 1) end",
    "while true do text.gradient(('x'):rep(65000), 'red', 'blue') end",
    "while true do select('#', table.unpack({}, 1, 1000)) end",
    "while true do utf8.len(('x'):rep(1000000)) end",
    "while true do string.format('%99.99f', 1e300) end",
    "local t = {} for i = 1, 200 do t[i] = i end while true do string.pack(('i4'):rep(200), table.unpack(t)) end",
    "local t = {} for i = 1, 200 do t[i] = i end while true do utf8.char(table.unpack(t)) end",
    "local p = {} for i = 1, 1e9 do p[i] = pc.location end",
    "for i = 1, 1e9 do pc.location:characters() end",
    "for i = 1, 1e9 do world.ref('5') end",
    "for i = 1, 1e9 do pc:emit('poke', 20) pc.location:create('rat') end",
    "local r = pc.location:create('rat') for i = 1, 1e9 do r.x = { i, { i } } end",
    "for i = 1, 1e9 do pcall(function() return pc.nothing end) end"
};

static void t_hang(void)
{
  stage g;
  open_basic(&g);
  attack(&g, codes[test_row()]);
  /* Bob has noticed nothing. */
  CHECK_TEXT(seen_by(&g, BOB), "");
  CHECK_TEXT(run(&g, "pc:tell('fine')"), "fine");
  stage_close(&g);
}

static void t_escapes(void)
{
  static const char *const globals[] = {
    "io", "os", "debug", "package", "require", "load", "loadfile", "dofile", "loadstring", "collectgarbage",
    "coroutine", "string.dump", "math.random", "math.randomseed", "_G", "newproxy", "getfenv", "setfenv"
  };
  static const char *const refused[] = {
    "string.rep = nil", "table.insert = print", "world.data = 1", "math.pi = 3", "text.box = nil", "pairs = nil world.x = 1",
    "rawset(string, 'rep', nil)", "rawset(world, 'x', 1)",
    "setmetatable(string, {})", "setmetatable(world, {})", "getmetatable('').__index = nil", "getmetatable(pc).x = 1",
    "setmetatable({}, { __gc = function() end })", "string.rep('x', -1).x.y = 1",
    "pc.name = 'Root'", "pc.level = 100", "pc:run('@shutdown')", "pc:run('  @shutdown 0')", "cmd_go = nil"
  };
  stage g;
  size_t i;
  char code[300];
  open_basic(&g);
  for (i = 0; i < ARRAY_LEN(globals); i++) {
    (void)snprintf(code, sizeof code, "pc:tell(tostring(%s))", globals[i]);
    CHECK_TEXT(run(&g, code), "nil");
  }
  for (i = 0; i < ARRAY_LEN(refused); i++) {
    (void)snprintf(code, sizeof code, "local ok = pcall(function() %s end) pc:tell(tostring(ok))", refused[i]);
    if (strcmp(run(&g, code), "false") != 0) { fprintf(stderr, "  allowed: %s\n", refused[i]); CHECK(0); }
  }
  CHECK_TEXT(run(&g, "pc:tell(tostring(getmetatable(pc)) .. tostring(getmetatable('x')) .. tostring(getmetatable(string)))"), "falsefalsefalse");
  CHECK_TEXT(run(&g, "pc:tell(('x'):rep(2) .. string.rep('y', 2) .. #rawget(string, 'format')('%d', 5))"), "xxyy1");
  /* Nothing in a file can be used to remember. */
  stage_file(&g, "lib/keep.lua", "store = { deep = {} } local hidden = { n = 0 } function count() hidden.n = hidden.n + 1 return hidden.n end\n"
                                 "function peek() return hidden.n end");
  CHECK_OK(script_load(g.s, "lib/keep.lua", 1, &g.problems));
  CHECK_SEES(run(&g, "local k = use('lib/keep') local ok = pcall(k.count) pc:tell(tostring(ok) .. k.peek())"), "false0");
  CHECK_SEES(run(&g, "local k = use('lib/keep') pc:tell(tostring(pcall(function() k.store.deep.x = 1 end)))"), "false");
  CHECK_SEES(run(&g, "local k = use('lib/keep') pc:tell(tostring(pcall(function() k.new = 1 end)))"), "false");
  stage_close(&g);
}

/* Waiting ------------------------------------------------------------------ */

static void t_waiting(void)
{
  stage g;
  size_t waiting, ready;
  int i;
  open_basic(&g);
  /* What was done before a wait is final. */
  CHECK_TEXT(run(&g, "pc:create('thing') wait(1) pc:create('bag') error('late')"), "");
  pass_time(&g, 1100);
  CHECK_SEES(seen_by(&g, ALICE), "Something went wrong");
  CHECK_TEXT(run(&g, "pc:tell(pc:count{ object = 'thing' } .. pc:count{ object = 'bag' }) for r in pc:each() do r:delete() end"), "10");
  /* A task of a command that is undone never starts. */
  CHECK_SEES(run(&g, "start(function() pc:tell('ghost') end) error('no')"), "Something went wrong");
  pass_time(&g, 200);
  CHECK_TEXT(seen_by(&g, ALICE), "");
  /* Two scripts asking one player take turns. */
  CHECK_TEXT(run(&g, "start(function() pc:tell('2:' .. pc:ask('second? ')) end) pc:tell('1:' .. pc:ask('first? '))"), "first? ");
  CHECK_TEXT(type(&g, "a"), "1:a\nsecond? ");
  CHECK_TEXT(type(&g, "b"), "2:b");
  /* Waiting is refused where the caller needs a result. */
  CHECK_SEES(run(&g, "table.sort({ 2, 1 }, function(a, b) wait(1) return a < b end)"), "Something went wrong");
  CHECK_SEES(run(&g, "pc:find{ where = function() return pc:confirm('?') end } pc:create('thing') pc:find{ where = function() return pc:confirm('?') end }"), "Something went wrong");
  CHECK_TEXT(run(&g, "local ok = pcall(function() wait(0.1) pc:tell('in pcall') error('x') end) pc:tell(tostring(ok))"), "");
  pass_time(&g, 200);
  CHECK_TEXT(seen_by(&g, ALICE), "in pcall\nfalse");
  /* No more than ten at once, and the answer to a question comes too late. */
  for (i = 0; i < 15; i++) (void)run(&g, "wait(1000)");
  script_task_counts(g.s, &waiting, &ready);
  CHECK_U(waiting, 10);
  CHECK_SEES(run(&g, "wait(1000)"), "too many things");
  script_player_left(g.s, g.who[ALICE].by_id.id);
  script_task_counts(g.s, &waiting, &ready);
  CHECK_U(waiting + ready, 0);
  CHECK_TEXT(run(&g, "local a = pc:ask('quick? ', { timeout = 1 }) pc:tell(tostring(a))"), "quick? ");
  console_tick(&g.at[ALICE], time_mono_ms() + 500);
  CHECK(console_waiting(&g.at[ALICE]));
  console_tick(&g.at[ALICE], time_mono_ms() + 1100);
  (void)script_run_ready(g.s, 1000000);
  CHECK_TEXT(type(&g, "slow"), "nil\nUnknown command.");
  /* The player leaves while a question is open. */
  CHECK_TEXT(run(&g, "pc:ask('here? ') pc:tell('gone')"), "here? ");
  console_end(&g.at[ALICE]);
  script_task_counts(g.s, &waiting, &ready);
  CHECK_U(waiting + ready, 0);
  CHECK_TEXT(run(&g, "local p = pc start(function() p:ask('?') p:tell('never') end) pc:leave_game() pc:tell('bye')"), "bye");
  CHECK_U(g.left, 1);
  script_task_counts(g.s, &waiting, &ready);
  CHECK_U(waiting + ready, 0);
  CHECK_TEXT(seen_by(&g, ALICE), "");
  stage_close(&g);
}

/* Handlers ----------------------------------------------------------------- */

static const char *const mine[] = {
  "object { id = 'mine', name = 'mine' }",
  "listen { activity = 'spin', handler = 'spin' } listen { activity = 'fail', handler = 'fail' }",
  "listen { activity = 'clear', handler = 'clear' } listen { activity = 'shove', handler = 'shove' }",
  "listen { activity = 'again', scope = 'self', handler = 'again' } listen { activity = 'sleep', handler = 'sleep' }",
  "listen { activity = 'keep', handler = 'keep' } listen { activity = 'nested', handler = 'nested' }",
  "function spin(self) self.spun = true pcall(function() while true do end end) self.after_spin = true end",
  "function fail(self) self.failed = true self.location:create('thing') error('broken lock') end",
  "function clear(self) for r in self.container:each() do r:delete() end end",
  "function shove(self, event) event.actor:step('north') self:move_to(event.actor) end",
  "function again(self) self.n = (self.n or 0) + 1 self:emit('again') end",
  "function sleep(self, event) self.said = select(2, pcall(wait, 1)) start(function() wait(1) event.actor:tell('x') end) end",
  "function keep(self, event) start(function(e) pcall(function() world.data.kept = e.activity end) world.data.ran = true end, event) end",
  "function nested(self, event) world.data.ok = event.actor:act{ action = 'spin' } end", NULL
};

static void t_handlers(void)
{
  stage g;
  open_basic(&g);
  stage_lines(&g, "objects/mine.lua", mine);
  stage_must_load(&g);
  /* One handler over its limit is undone; the command goes on, but is refused. */
  CHECK_TEXT(run(&g, "local m = pc.location:create('mine') pc:create('thing') pc:tell(tostring(pc:act{ action = 'spin' }) .. tostring(m.spun) .. pc:count{})"), "falsenil1");
  CHECK_TEXT(run(&g, "local m = pc.location:find_one{ object = 'mine' } pc:tell(tostring(pc:act('fail')) .. tostring(m.failed) .. pc.location:count{ object = 'thing' })"), "falsenil0");
  CHECK_TEXT(run(&g, "pc:act('nested') pc:tell(tostring(world.data.ok))"), "false");
  CHECK_TEXT(run(&g, "pc:tell(tostring(pc:act('sleep')) .. ' ' .. pc.location:find_one{ object = 'mine' }.said:sub(1, 20))"), "true nothing can wait her");
  pass_time(&g, 1100);
  CHECK_SEES(seen_by(&g, ALICE), "Something went wrong");             /* event.actor was used too late */
  (void)run(&g, "pc:act('keep')");
  CHECK_TEXT(run(&g, "pc:tell(tostring(world.data.ran) .. tostring(world.data.kept))"), "truenil");
  /* A handler that wakes itself for ever: all of the command is undone. */
  CHECK_SEES(run(&g, "local m = pc.location:find_one{ object = 'mine' } m.n = 0 m:emit('again')"), "Something went wrong");
  CHECK(by_a_limit());
  CHECK_TEXT(run(&g, "pc:tell(tostring(pc.location:find_one{ object = 'mine' }.n))"), "nil");
  /* The first of three deletes the others and itself. */
  CHECK_TEXT(run(&g, "for _ = 1, 3 do pc.location:create('mine', { k = random(1, 1000000) }) end pc:tell(tostring(pc:act('clear')) .. pc.location:count{})"), "true0");
  CHECK_TEXT(run(&g, "pc.location:create('mine') pc:act('shove') pc:tell(pc.location.y .. pc:count{ object = 'mine' })"), "-11");
  /* A switched off script does nothing. */
  CHECK_OK(script_disable(g.s, "objects/mine.lua", 1));
  CHECK_TEXT(run(&g, "pc:move_to(world.location(0, 0)) pc.location:create('mine') pc:tell(tostring(pc:act('fail')))"), "true");
  stage_close(&g);
}

static const char *const clock[] = {
  "object { id = 'clock', name = 'clock', ticks = 0 }",
  "listen { activity = 'create', scope = 'self', handler = 'on_create' } listen { activity = 'timer', scope = 'self', handler = 'on_timer' }",
  "function on_create(self) self:after(1) end",
  "function on_timer(self, event)",
  "  self.ticks = self.ticks + 1 self.late = event.late self:after(1)",
  "  if self.mode == 'fail' then error('x') end",
  "  if self.mode == 'hang' then while true do pcall(function() while true do end end) end end",
  "  if self.mode == 'flood' then while true do self:emit('timer2') self.container:create('clock') end end",
  "end", NULL
};

static void t_timers(void)
{
  stage g;
  open_basic(&g);
  stage_lines(&g, "objects/clock.lua", clock);
  stage_must_load(&g);
  CHECK_TEXT(run(&g, "pc:create('clock', { mode = 'fail' }) pc:create('clock', { mode = 'hang' }) pc.location:create('clock', { mode = 'flood' }) pc:create('clock')"), "");
  pass_time(&g, 5000);
  CHECK_TEXT(run(&g, "for _, m in ipairs{ 'fail', 'hang' } do local c = pc:find_one{ mode = m } pc:write(c.ticks .. tostring(c.timer) .. ' ') end"
                     " pc:tell(pc.location:count{} .. ' ' .. pc:find_one{ ticks = 5 }.ticks)"), "0nil 0nil 1 5");
  CHECK_TEXT(run(&g, "local c = pc:create('clock') c:delete() pc:tell('ok')"), "ok");
  /* Too large, too small, not a number. */
  CHECK_TEXT(run(&g, "local c = pc:create('thing') for _, n in ipairs{ -1, 1e300, 0/0, 'x' } do pc:write(tostring((pcall(c.after, c, n)))) end c:after(0) pc:tell(c.timer .. '')"), "falsefalsefalsefalse0.001");
  stage_close(&g);
}

/* Loading ------------------------------------------------------------------ */

static void refuses(stage *g, const char *path, const char *text, const char *why)
{
  buf_clear(&g->problems);
  stage_file(g, path, text);
  if (script_load(g->s, path, 1, &g->problems) == ERR_OK) { fprintf(stderr, "  loaded: %s\n", text); CHECK(0); }
  buf_add_c(&g->problems, 0);
  CHECK_SEES(g->problems.data, why);
}

static void t_loading(void)
{
  static const struct { const char *path, *text, *why; } bad[] = {
    { "objects/x.lua", "object { id = 'x' ", "'}' expected" },
    { "objects/x.lua", "", "must describe an object" },
    { "objects/x.lua", "object { id = 'y' }", "but the file is objects/x.lua" },
    { "objects/x.lua", "object { id = 'X y' }", "not a good id" },
    { "objects/x.lua", "object { name = 'x' }", "needs an id" },
    { "objects/x.lua", "object { id = 'x' } object { id = 'x' }", "only one object" },
    { "objects/x.lua", "object { id = 'x', count = 5 }", "already means something" },
    { "objects/x.lua", "object { id = 'x', fn = function() end }", "cannot be stored" },
    { "objects/x.lua", "object { id = 'x', glyph = 'ab' }", "one character" },
    { "objects/x.lua", "object { id = 'x', color = 'greenish' }", "color" },
    { "objects/x.lua", "object { id = 'x', max_copies = 0 }", "max_copies" },
    { "objects/x.lua", "object { id = 'x', carries = {}, holds = {} }", "not both" },
    { "objects/x.lua", "object { id = 'x', carries = { 5 } }", "carries must be a list" },
    { "objects/x.lua", "object { id = 'x', carries = { 'nothing' } }", "no object 'nothing'" },
    { "objects/x.lua", "object { id = 'x', carries = { 'x' } }", "holds itself" },
    { "objects/x.lua", "object { id = 'x' } listen { activity = 'a', handler = 'no' }", "must define function no" },
    { "objects/x.lua", "object { id = 'x' } listen { activity = 'a', handlr = 'no' }", "listen has no 'handlr'" },
    { "objects/x.lua", "object { id = 'x' } listen { activity = 'a', scope = 'far', handler = 'no' }", "scope must be self, here, reach or a number of locations" },
    { "objects/x.lua", "object { id = 'x' } listen { activity = 'a', scope = 99, handler = 'no' }", "scope" },
    { "objects/x.lua", "object { id = 'x' } while true do end", "stopped" },
    { "objects/x.lua", "object { id = 'x' } local t = {} while true do t[#t + 1] = ('x'):rep(100000) end", "objects/x.lua: " },
    { "objects/x.lua", "object { id = 'x' } local t = {} while true do t[#t + 1] = ('x'):rep(100000) .. #t end", "" },
    { "objects/x.lua", "object { id = 'x' } world.tell_all('hi')", "while a script loads" },
    { "objects/x.lua", "object { id = 'x' } wait(1)", "wait" },
    { "objects/x.lua", "command { }", "command can only be used" },
    { "objects/x.lua", "\033Lua", "binary chunk" },
    { "commands/x.lua", "function cmd_y() end", "must define function cmd_x" },
    { "commands/x.lua", "cmd_x = 5", "must define function cmd_x" },
    { "commands/x.lua", "command { aliases = { '@x' } } function cmd_x() end", "cannot be an alias" },
    { "commands/x.lua", "command { aliases = { 'Go' } } function cmd_x() end", "cannot be an alias" },
    { "commands/x.lua", "command { aliases = { 'go' } } function cmd_x() end", "already used by commands/go.lua" },
    { "lib/x.lua", "use('lib/x')", "use each other" },
    { "lib/x.lua", "use('../secret')", "use needs a path" },
    { "lib/x.lua", "use('lib/../../etc')", "not a good path" },
    { "lib/x.lua", "use('lib/missing')", "no such file" },
    { "chargen.lua", "function chargen() end version = 'one'", "version must be" },
    { "prompt.lua", "x = 1", "must define function prompt" }
  };
  stage g;
  size_t i;
  object *o;
  open_basic(&g);
  (void)run(&g, "pc:tell('')");
  for (i = 0; i < ARRAY_LEN(bad); i++) refuses(&g, bad[i].path, bad[i].text, bad[i].why);
  CHECK(!object_find(&g.w, "x", 1));
  /* The old version goes on, whatever happens to the new one. */
  CHECK_TEXT(run(&g, "pc:create('thing') pc:tell(pc:find_one{}.name)"), "red thing");
  refuses(&g, "objects/thing.lua", "object { id = 'thing', name = 'blue thing' } oops(", "");
  refuses(&g, "objects/thing.lua", "object { id = 'thing', name = 'blue thing' } listen { activity = 'x', handler = 'y' }", "");
  CHECK_TEXT(run(&g, "pc:tell(pc:find_one{}.name)"), "red thing");
  CHECK(script_load(g.s, NULL, 1, &g.problems) != ERR_OK);
  CHECK_TEXT(run(&g, "pc:tell(pc:find_one{}.name)"), "red thing");
  stage_file(&g, "objects/thing.lua", "object { id = 'thing', name = 'blue thing' }");
  buf_clear(&g.problems);
  CHECK_OK(script_load(g.s, "objects/thing.lua", 0, &g.problems));                /* only a check */
  CHECK_TEXT(run(&g, "pc:tell(pc:find_one{}.name)"), "red thing");
  CHECK_OK(script_load(g.s, "objects/thing.lua", 1, &g.problems));
  CHECK_TEXT(run(&g, "pc:tell(pc:find_one{}.name)"), "blue thing");
  /* A library is replaced in the files that use it. */
  stage_file(&g, "lib/x.lua", "function hi() return 'one' end");
  stage_file(&g, "commands/x.lua", "local x = use('lib/x') function cmd_x(pc) pc:tell(x.hi()) end");
  buf_clear(&g.problems);
  CHECK_OK(script_load(g.s, "commands/x.lua", 1, &g.problems));
  CHECK_TEXT(type(&g, "x"), "one");
  stage_file(&g, "lib/x.lua", "local M = {} function M.hi() return 'two' end return M");
  CHECK_OK(script_load(g.s, "lib/x.lua", 1, &g.problems));
  CHECK_TEXT(type(&g, "x"), "two");
  /* An object whose file is gone stays as a placeholder. */
  CHECK_OK(file_remove(test_path("content/objects/thing.lua")));
  refuses(&g, "objects/bag.lua", "object { id = 'bag', holds = { 'thing2' } }", "no object");
  stage_file(&g, "objects/bag.lua", "object { id = 'bag', holds = {} }");
  CHECK_OK(script_load(g.s, "objects/bag.lua", 1, &g.problems));
  stage_file(&g, "objects/rat.lua", "object { id = 'rat', carries = {} }");
  CHECK_OK(script_load(g.s, "objects/rat.lua", 1, &g.problems));
  CHECK_OK(script_load(g.s, "objects/thing.lua", 1, &g.problems));
  o = object_find(&g.w, "thing", 5);
  CHECK(o && !o->has_def);
  CHECK_SEES(run(&g, "pc:tell(tostring(pc:find_one{}.name) .. tostring(pcall(pc.create, pc, 'thing')))"), "nilfalse");
  CHECK(script_load(g.s, "../../etc/passwd", 1, &g.problems) != ERR_OK);
  CHECK(script_load(g.s, "objects/../lib/x.lua", 1, &g.problems) != ERR_OK);
  stage_close(&g);
}

static void t_reload_all(void)
{
  stage g;
  int i;
  uint64_t before = 0;
  open_basic(&g);
  CHECK_TEXT(run(&g, "for i = 1, 20 do pc.location:create('rat') end pc:create('thing', { v = 1 }) wait(3) pc:tell('still ' .. pc:find_one{ v = 1 }.name)"), "");
  for (i = 0; i < 20; i++) {
    CHECK_OK(script_load(g.s, NULL, 1, &g.problems));
    if (i == 9) { before = mem_used(MEM_LUA); }
  }
  CHECK(mem_used(MEM_LUA) < before * 2);                  /* old versions are given back */
  pass_time(&g, 3100);
  CHECK_TEXT(seen_by(&g, ALICE), "still red thing");
  CHECK_TEXT(run(&g, "pc:act('poke') pc:tell(pc.location:find_one{ object = 'rat' }.poked .. '')"), "1");
  /* A mistyped directory is no game without scripts, and the old ones stay. */
  { size_t n = strlen(g.cfg.content_dir);
    memcpy(g.cfg.content_dir + n, "x", 2);
    buf_clear(&g.problems);
    CHECK(script_load(g.s, NULL, 0, &g.problems) == ERR_NOT_FOUND && script_load(g.s, NULL, 1, &g.problems) == ERR_NOT_FOUND);
    buf_add_c(&g.problems, 0);
    CHECK(strstr(g.problems.data, "is dir.content right?") != NULL);
    buf_clear(&g.problems);
    g.cfg.content_dir[n] = 0;
    CHECK_TEXT(run(&g, "pc:act('poke') pc:tell(pc.location:find_one{ object = 'rat' }.poked .. '')"), "2");
    CHECK_OK(script_load(g.s, NULL, 1, &g.problems)); }
  stage_close(&g);
}

/* Commands ----------------------------------------------------------------- */

static void t_finding_commands(void)
{
  stage g;
  char longest[300];
  open_basic(&g);
  stage_file(&g, "commands/look.lua", "command { aliases = { 'l', 'examine' } } function cmd_look(pc, args) pc:tell('look:' .. args.text) end");
  stage_file(&g, "commands/lock.lua", "function cmd_lock(pc, args) pc:tell('lock') end");
  stage_file(&g, "commands/smite.lua", "command { level = 100, help = 'Boom.' } function cmd_smite(pc) pc:tell('boom') end");
  stage_file(&g, "commands/n.lua", "command { aliases = { 'southeast', 'north', 'south', 's', 'up' } } function cmd_n(pc, args) pc:tell(args.dir) end");
  stage_must_load(&g);
  CHECK_TEXT(type(&g, "look"), "look:");
  CHECK_TEXT(type(&g, "  LOOK   at  me  "), "look:at  me");
  CHECK_TEXT(type(&g, "l"), "look:");
  CHECK_TEXT(type(&g, "exa {red}x{{y"), "look:{red}x{{y");
  CHECK_TEXT(type(&g, "loo"), "look:");
  CHECK_TEXT(type(&g, "lo"), "Which one?");
  CHECK_TEXT(type(&g, "s"), "south");
  CHECK_TEXT(type(&g, "n sw"), "southwest");
  CHECK_TEXT(type(&g, "no"), "north");
  CHECK_TEXT(type(&g, "SOU"), "south");
  CHECK_TEXT(type(&g, "southe"), "southeast");
  CHECK_TEXT(type(&g, "so up"), "up");
  CHECK_TEXT(type(&g, ""), "Unknown command.");
  CHECK_TEXT(type(&g, "smite"), "Unknown command.");
  CHECK_TEXT(type(&g, "@smite"), "Unknown command.");
  CHECK_TEXT(type(&g, "\377\001"), "Unknown command.");
  g.who[ALICE].level = 100;
  CHECK_TEXT(type(&g, "smite"), "boom");
  CHECK_TEXT(run(&g, "pc:tell(world.commands(pc)[5].help .. #world.commands())"), "Boom.4");
  memset(longest, 'l', sizeof longest);
  longest[sizeof longest - 1] = 0;
  CHECK_TEXT(type(&g, longest), "Unknown command.");
  stage_close(&g);
}

static void t_prompt(void)
{
  stage g;
  buffer b;
  open_basic(&g);
  buf_init(&b, MEM_GENERAL, 0);
  CHECK(script_prompt(g.s, g.who[0].by_id.id, &b) == ERR_NOT_FOUND);
  stage_file(&g, "prompt.lua", "function prompt(pc) return '{green}' .. pc.name .. '{/}> ' end");
  CHECK_OK(script_load(g.s, "prompt.lua", 1, &g.problems));
  CHECK_OK(script_prompt(g.s, g.who[0].by_id.id, &b));
  CHECK_MEM(b.data, b.len, "{green}Alice{/}> ");
  buf_clear(&b);
  stage_file(&g, "prompt.lua", "function prompt(pc) pc:create('bag') return pc:ask('really?') end");
  CHECK_OK(script_load(g.s, "prompt.lua", 1, &g.problems));
  CHECK(script_prompt(g.s, g.who[0].by_id.id, &b) != ERR_OK);
  stage_file(&g, "prompt.lua", "function prompt(pc) pc:create('bag') while true do end end");
  CHECK_OK(script_load(g.s, "prompt.lua", 1, &g.problems));
  CHECK(script_prompt(g.s, g.who[0].by_id.id, &b) != ERR_OK);
  stage_file(&g, "prompt.lua", "function prompt(pc) pc:create('bag') return {} end");
  CHECK_OK(script_load(g.s, "prompt.lua", 1, &g.problems));
  CHECK(script_prompt(g.s, g.who[0].by_id.id, &b) != ERR_OK);
  CHECK_U(b.len, 0);
  CHECK_U(g.who[0].body->refs, 0);
  buf_free(&b);
  stage_close(&g);
}

/* Character generation ----------------------------------------------------- */

typedef struct made { int calls, good; char name[24]; uint32_t version, supplies; location at; } made;

static void on_made(void *ctx, uint64_t id, const chargen_result *m)
{
  made *d = ctx;
  CHECK_U(id, 1);
  d->calls++;
  if (!m) return;
  d->good++;
  memcpy(d->name, m->name->data, m->name->len);
  d->name[m->name->len] = 0;
  d->version = m->version;
  d->supplies = m->supply_count;
  d->at = m->start;
}

static void t_chargen(void)
{
  static const char *const bad[] = {
    "return nil", "return 5", "return {}", "return { name = 'root' }", "return { name = 'Zed' }", "return { name = 'Zed', start = { x = 1 } }",
    "return { name = 'Zed', start = { x = 1.5, y = 1 } }", "return { name = 'Zed', start = { x = 1e9, y = 1 } }",
    "return { name = 'Zed', start = { x = 1, y = 1 }, carries = { 'nothing' } }",
    "return { name = 'Zed', start = { x = 1, y = 1 }, carries = { { 'thing', { f = print } } } }",
    "return { name = 'Zed', start = { x = 1, y = 1 }, version = -1 }",
    "return setmetatable({}, { __index = function() while true do end end })", "error('x')", "while true do end"
  };
  static const char *const early[] = {
    "version = 3", "function chargen(session)",
    "  session:panels{ { session.text.bar(1, 2, { width = 4 }), color = 'red', title = 'You' }, session.text.spark({ 1, 2 }) }",
    "  session:checklist({ { 'Name', true }, 'Race' }) session:compass({ 'up' })",
    "  session:tell(tostring(session:progress('Rolling', 0, { width = 2 })))",
    "  for _, f in ipairs{ 'compass', 'minimap', 'draw_map' } do",
    "    local ok, why = pcall(session[f], session) session:tell(why) ok, why = pcall(session.text[f]) session:tell(why)",
    "  end",
    "  return { name = session:ask_name('Name? '), start = { x = 1, y = 2 } }", "end",
    "function migrate(char, from) char:set('thing', from) end", NULL
  };
  stage g;
  made d;
  size_t i;
  const char *text;
  open_basic(&g);
  memset(&d, 0, sizeof d);
  stage_file(&g, "chargen.lua",
    "version = 3\nfunction chargen(session)\n"
    "  local race = session:menu('Race?', { 'Human', 'Elf' })\n  local name = session:ask_name('Name? ')\n"
    "  return { name = name, start = { x = 1, y = 2 }, carries = { { 'thing', { race = race } }, 'bag' } }\nend\n"
    "function migrate(char, from) char:set('thing', from) end");
  CHECK_OK(script_load(g.s, "chargen.lua", 1, &g.problems));
  CHECK_U(script_char_version(g.s), 3);
  CHECK_OK(script_chargen(g.s, 1, on_made, &d));
  CHECK_TEXT(type(&g, "2"), "Race?\n 1) Human\n 2) Elf\nName? ");
  CHECK_TEXT(type(&g, "a"), "A name has 3 to 16 letters and nothing else.\nName? ");
  CHECK_TEXT(type(&g, "none"), "A name has 3 to 16 letters and nothing else.\nName? ");
  CHECK_TEXT(type(&g, "abcdefghijklmnopq"), "A name has 3 to 16 letters and nothing else.\nName? ");
  CHECK_TEXT(type(&g, "{red}"), "A name has 3 to 16 letters and nothing else.\nName? ");
  CHECK_TEXT(type(&g, "zARA"), "");
  CHECK_U(d.calls, 1);
  CHECK_U(d.good, 1);
  CHECK(strcmp(d.name, "Zara") == 0 && d.version == 3 && d.supplies == 2 && d.at.y == 2 && d.at.z == 0);
  /* Who has no character yet has a screen, and all that needs no place in the world. */
  stage_lines(&g, "chargen.lua", early);
  CHECK_OK(script_load(g.s, "chargen.lua", 1, &g.problems));
  CHECK_OK(script_chargen(g.s, 1, on_made, &d));
  text = type(&g, "zoe");
  CHECK_SEES(text, "\xe2\x94\x8c\xe2\x94\x80 You \xe2\x94\x80");
  CHECK_SEES(text, "] 1/2 \xe2\x94\x82 \xe2\x94\x82 \xe2\x96\x81\xe2\x96\x88 \xe2\x94\x82\n");
  CHECK_SEES(text, "\n[x] Name\n[ ] Race\n");
  CHECK_SEES(text, "Rolling [\xe2\x96\x88\xe2\x96\x88]\ntrue\n");
  CHECK_SEES(text, "compass needs a list of directions here");
  CHECK_SEES(text, "minimap needs at = a location here");
  CHECK_SEES(text, "draw_map needs at = a location here");
  CHECK(d.calls == 2 && d.good == 2 && strcmp(d.name, "Zoe") == 0);
  d.calls = d.good = 1;
  /* Gone in the middle: nothing is left, and nobody is told. */
  CHECK_OK(script_chargen(g.s, 1, on_made, &d));
  script_chargen_end(g.s, 1);
  CHECK(!console_waiting(&g.at[ALICE]));
  CHECK_OK(script_chargen(g.s, 1, on_made, &d));
  console_end(&g.at[ALICE]);
  CHECK_U(d.calls, 1);
  (void)seen_by(&g, ALICE);
  CHECK_OK(script_migrate(g.s, g.who[0].by_id.id, 1));
  CHECK_TEXT(run(&g, "pc:tell(pc:get('thing') .. '')"), "1");
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    char text[300];
    (void)snprintf(text, sizeof text, "function chargen(session) %s end", bad[i]);
    stage_file(&g, "chargen.lua", text);
    CHECK_OK(script_load(g.s, "chargen.lua", 1, &g.problems));
    CHECK_OK(script_chargen(g.s, 1, on_made, &d));
    CHECK_U(d.calls, i + 2);
    CHECK_U(d.good, 1);
    CHECK_SEES(seen_by(&g, ALICE), "Something went wrong");
  }
  CHECK_U(g.w.log.depth, 0);
  stage_close(&g);
}

/* Memory ------------------------------------------------------------------- */

static void t_little_memory(void)
{
  stage g;
  open_basic(&g);
  mem_set_limit(MEM_LUA, mem_used(MEM_LUA) + 3000000);
  attack(&g, "local t = {} for i = 1, 1e6 do t[i] = ('x'):rep(100) .. i end");
  attack(&g, "local t = {} while true do local ok = pcall(function() for i = 1, 1e6 do t[#t + 1] = ('x'):rep(100) .. i end end) end");
  attack(&g, "local function f(...) return f(1, ...) end f()");
  attack(&g, "local s = {} for i = 1, 1e9 do s[i] = pc:find{} end");
  CHECK_TEXT(run(&g, "local t = {} for i = 1, 10000 do t[i] = i end pc:tell('fine')"), "fine");
  mem_set_limit(MEM_UNDO, mem_used(MEM_UNDO) + 200000);
  attack(&g, "for i = 1, 1e6 do pc:create('bag'):delete() end");
  mem_set_limit(MEM_WORLD, mem_used(MEM_WORLD) + 100000);
  attack(&g, "for i = 1, 900 do pc:create('thing', { text = ('x'):rep(4000) .. i }) end");
  CHECK_TEXT(run(&g, "pc:tell('fine')"), "fine");
  stage_close(&g);
}

/* Limits ------------------------------------------------------------------- */

/* The largest n for which the script still says "ok". */
static long most(stage *g, const char *code, long top)
{
  long low = 0, high = top;
  char body[400];
  while (low < high) {
    long n = (low + high + 1) / 2;
    (void)snprintf(body, sizeof body, code, n);
    if (strstr(run(g, body), "ok")) low = n; else high = n - 1;
  }
  return low;
}

/* A value of exactly value.bytes_max bytes is stored, one of a byte more is
 * not, whatever it is made of and wherever it goes. %d is the length of a
 * text; the number behind is what everything else in it costs. */
static const struct { const char *made; long rest; } shapes[] = {
  { "('x'):rep(%ld)", 5 }, { "{ ('x'):rep(%ld) }", 19 }, { "{ a = ('x'):rep(%ld) }", 16 }, { "{ [5] = ('x'):rep(%ld) }", 19 }, { "{ [('x'):rep(%ld)] = 1 }", 19 },
  { "{ true, ('x'):rep(%ld) }", 29 }, { "{ 1.5, ('x'):rep(%ld) }", 37 }, { "{ pc, ('x'):rep(%ld) }", 37 }, { "{ {}, ('x'):rep(%ld) }", 33 }, { "{ { ('x'):rep(%ld) } }", 33 },
  { "{ '', ('x'):rep(%ld) }", 33 }, { "{ { a = { b = false, c = ('x'):rep(%ld) } } }", 48 }
};
static const char *const stores[] = {
  "t.k = V show(t.k)", "t:set{ k = V } show(t.k)", "show(pc:create('thing', { k = V }).k)", "world.data.k = V show(world.data.k)", "pc:act{ action = 'poke', data = V } show('stored')",
  "pc:emit('noise', 0, V) show('stored')", "t.k = 'old' t.k = V show(t.k)", "t:replace('bag', { k = V }) show(t.k)", "show(here:count{ k = V })", "t.other = V t.k = V show(t.k)"
};

static void t_value_bytes(void)
{
  size_t row = test_row();
  const char *made = shapes[row % ARRAY_LEN(shapes)].made, *where = stores[row / ARRAY_LEN(shapes)];
  long rest = shapes[row % ARRAY_LEN(shapes)].rest, max, over;
  char v[200], code[900];
  stage g;
  open_basic(&g);
  for (max = 64; max <= 4096; max *= 8) for (over = 0; over < 2; over++) {
    const char *seen;
    g.cfg.v[CFG_VALUE_BYTES_MAX] = max;
    (void)snprintf(v, sizeof v, made, max - rest + over);
    (void)snprintf(code, sizeof code, "local here = pc.location local t = here:create('thing') local V = %s local function show(x) pc:tell(x ~= nil and x ~= 'old' and 'stored' or 'lost') end local ok, why = pcall(function() %s end) if not ok then pc:tell(why) end", v, where);
    seen = run(&g, code);
    if (over ? strstr(seen, "stored") != NULL || !strstr(seen, "bytes") : strcmp(seen, "stored") != 0) {
      fprintf(stderr, "  %s with %s at %ld%s: %s\n", where, v, max, over ? " and one" : "", seen);
      script_said();
      CHECK(0);
    }
  }
  stage_close(&g);
}

static void near(const char *what, long got, long want, long off)
{
  if (got >= want - off && got <= want + off) return;
  fprintf(stderr, "  %s: %ld works, the limit is %ld\n", what, got, want);
  script_said();
  CHECK(0);
}

static void t_limits(void)
{
  stage g;
  uint64_t from, took;
  size_t waiting, ready;
  int i;
  open_basic(&g);
  stage_file(&g, "objects/loop.lua",
    "object { id = 'loop' } listen { activity = 'loop', handler = 'loop' } listen { activity = 'down', handler = 'down' }\n"
    "listen { activity = 'fact', handler = 'fact' }\n"
    "function loop(self, event) for i = 1, event.data do end end\n"
    "function down(self, event) if event.data > 1 then event.actor:act{ action = 'down', data = event.data - 1 } end end\n"
    "function fact(self, event) if event.data > 1 then self:emit('fact', 0, event.data - 1) end end");
  CHECK_OK(script_load(g.s, "objects/loop.lua", 1, &g.problems));
  /* The hook runs every thousand instructions, so a limit is as exact as that. */
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 2000;
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 100000;
  near("command_instr", most(&g, "for i = 1, %ld do end pc:tell('ok')", 200000), 100000, 1100);
  g.cfg.v[CFG_SCRIPT_HANDLER_INSTR] = 30000;
  near("handler_instr", most(&g, "pc.location:create('loop') if pc:act{ action = 'loop', data = %ld } then pc:tell('ok') end", 90000), 30000, 1100);
  g.cfg.v[CFG_SCRIPT_PATTERN_STEPS] = 5000;
  near("pattern_steps, table", most(&g, "table.move({}, 1, %ld, 2) pc:tell('ok')", 20000), 5000, 50);
  near("pattern_steps, many", most(&g, "for i = 1, 10 do table.move({}, 1, %ld, 2) end pc:tell('ok')", 20000), 500, 50);
  g.cfg.v[CFG_SCRIPT_PATTERN_STEPS] = 1000000;
  g.cfg.v[CFG_ACT_DEPTH_MAX] = 7;
  CHECK_U(most(&g, "pc:act{ action = 'down', data = 1 } local l = pc.location:create('loop') pc:act{ action = 'down', data = %ld } pc:tell('ok')", 30), 7);
  CHECK_TEXT(run(&g, "for r in pc.location:each() do r:delete() end pc:tell('ok')"), "ok");
  CHECK_U(most(&g, "local l = pc.location:create('loop') l:emit('fact', 0, %ld) pc:tell('ok') for r in pc.location:each() do if r ~= l then r:delete() end end", 30), 7);
  g.cfg.v[CFG_ACT_DEPTH_MAX] = 16;
  g.cfg.v[CFG_ACT_QUEUE_MAX] = 50;
  CHECK_TEXT(run(&g, "for i = 1, 10 do pc:emit('noise') end pc.location:create('loop') pc:tell('ok')"), "ok");
  CHECK_U(most(&g, "for i = 1, %ld do pc.location:emit('fact', 0, 0) end pc:tell('ok')", 200), 50);
  g.cfg.v[CFG_ACT_QUEUE_MAX] = 1000;
  g.cfg.v[CFG_OBJ_MODS_MAX] = 5;
  CHECK_U(most(&g, "local t = pc.location:create('thing') for i = 1, %ld do t['k' .. i] = i end pc:tell('ok') t:delete()", 40), 5);
  g.cfg.v[CFG_OBJ_REFS_MAX] = 20;
  CHECK_U(most(&g, "for r in pc:each() do r:delete() end for i = 1, %ld do pc:create('thing', { k = i }) end pc:tell('ok')", 60), 20);
  g.cfg.v[CFG_OBJ_REFS_MAX] = 1000;
  /* What a chunk may hold, over all of its locations. Within it things still move; what somebody carries does not count. */
  g.cfg.v[CFG_OBJ_CHUNK_MAX] = 30;
  CHECK_TEXT(run(&g, "for r in pc.location:each() do r:delete() end pc:tell('ok')"), "ok");
  CHECK_U(most(&g, "for i = 1, %ld do world.location(i %% 32, i %% 7, 0):create('thing', { k = i }) end pc:tell('ok') for x = 0, 31 do for y = 0, 6 do for r in world.location(x, y, 0):each() do r:delete() end end end", 90), 30);
  CHECK_TEXT(run(&g, "for i = 1, 30 do world.location(i % 32, i % 7, 0):create('thing', { k = i }) end world.location(1, 1, 0):find_one{}:move_to(world.location(9, 9, 0)) pc:tell('ok')"), "ok");
  CHECK_TEXT(run(&g, "for i = 1, 40 do pc:create('thing', { k = i }) end pc:tell(tostring(pcall(function() pc:find_one{}:move_to(world.location(9, 9, 0)) end)))"), "false");
  CHECK_TEXT(run(&g, "local r = world.location(40, 0, 0):create('thing', { k = 1 }) pc:tell(tostring(pcall(function() r:move_to(world.location(9, 9, 0)) end))) r:delete()"), "false");
  CHECK_TEXT(run(&g, "local r = world.location(9, 9, 0):find_one{} pc:tell(tostring(pcall(function() pc.location:create('thing', { k = 5 }) end))) r:move_to(world.location(40, 0, 0)) r:delete() pc.location:create('thing', { k = 5 })"), "false");
  CHECK_TEXT(run(&g, "for x = 0, 31 do for y = 0, 9 do for r in world.location(x, y, 0):each() do r:delete() end end end for r in pc:each() do r:delete() end pc:tell('ok')"), "ok");
  g.cfg.v[CFG_OBJ_CHUNK_MAX] = 10000;
  g.cfg.v[CFG_VALUE_BYTES_MAX] = 300;
  near("bytes_max", most(&g, "local t = pc.location:create('thing') t.k = ('x'):rep(%ld) pc:tell('ok') t:delete()", 1000), 300, 8);
  g.cfg.v[CFG_VALUE_DEPTH_MAX] = 4;
  CHECK_U(most(&g, "local v = 1 for i = 1, %ld do v = { v } end local t = pc.location:create('thing') t.k = v pc:tell('ok') t:delete()", 20), 4);
  g.cfg.v[CFG_OBJ_NEST_MAX] = 3;
  CHECK_U(most(&g, "local c = pc for i = 1, %ld do c = c:create('bag', { i = i }).contents for r in c:each() do r:delete() end end"
                   " pc:tell('ok') for r in pc:each() do r:delete() end", 10), 3);
  /* Waiting: three at once in the whole world. */
  g.cfg.v[CFG_SCRIPT_TASKS_MAX] = 3;
  for (i = 0; i < 3; i++) CHECK_TEXT(run(&g, "wait(100)"), "");
  CHECK_SEES(run(&g, "wait(100)"), "too many things");
  script_task_counts(g.s, &waiting, &ready);
  CHECK_U(waiting, 3);
  pass_time(&g, 101000);
  CHECK_TEXT(run(&g, "wait(0.1) pc:tell('ok')"), "");
  pass_time(&g, 200);
  CHECK_SEES(seen_by(&g, ALICE), "ok");
  /* The deadline. */
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 2000000000;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 200;
  from = time_mono_ms();
  CHECK_SEES(run(&g, "while true do end"), "Something went wrong");
  took = time_mono_ms() - from;
  CHECK(took >= 200 && took < 1000);
  stage_close(&g);
}

/* Any allocation may fail: every command is done or not done. */
static void t_sweep_commands(void)
{
  stage g;
  int known;
  err e;
  unsigned long before = 0;
  static const char play[] =
    "function cmd_p(pc, args)\n"
    "  local r = pc.location:create('rat') pc:act('poke') r.poked = 7\n"
    "  pc:create('bag'):move_to(r.contents) pc:table({ { 1, 'a' } }, { headers = { 'n', 'x' } })\n"
    "  start(function() pc:tell('task') end) world.data.done = true\n"
    "  pc:tell(pc:ask('ok? '))\n"
    "end";
  e = stage_open(&g);
  if (e != ERR_OK) { CHECK(test_sweeping()); stage_close(&g); return; }
  stage_file(&g, "objects/thing.lua", stage_thing);
  stage_file(&g, "objects/bag.lua", "object { id = 'bag', holds = { 'thing' } }");
  stage_file(&g, "objects/rat.lua", "object { id = 'rat', carries = { 'thing' } } listen { activity = 'poke', handler = 'p' } function p(self) self.poked = 1 end");
  stage_file(&g, "commands/p.lua", play);
  TRY(stage_load(&g), done);
  CHECK(world_ref(&g.w, WORLD_DATA_REF) != NULL);
  before = g.w.refs.count;
  e = script_command(g.s, g.who[0].by_id.id, "p", 1, &known);
  if (e == ERR_OK && known) CHECK(g.w.refs.count > before);
  else CHECK_U(g.w.refs.count, before);
  (void)script_run_ready(g.s, 1000000);
  (void)console_line(&g.at[0], "yes", 3);
  (void)script_run_ready(g.s, 1000000);
  if (!test_sweeping()) CHECK_SEES(seen_by(&g, ALICE), "yes");
done:
  stage_close(&g);
}

/* One mark at the start of a line: ":smiles" is ": smiles". */
static void t_marks(void)
{
  static const char *const lines[][2] = {                  /* what is typed, and verb, text and words, or what else is answered */
    { ":smiles", "me|:|smiles|1" }, { ": smiles", "me|:|smiles|1" }, { ":smiles at bob", "me|:|smiles at bob|3" }, { "  :smiles", "me|:|smiles|1" }, { ":", "me|:||0" }, { ":   ", "me|:||0" }, { "me smiles", "me|me|smiles|1" },
    { "::", "me|:|:|1" }, { ":::::", "me|:|::::|1" }, { ":SMILES", "me|:|SMILES|1" }, { ":'x", "me|:|'x|1" }, { "':x", "say|'|:x|1" }, { "'hello there'", "say|'|hello there'|2" }, { "\"x", "say|\"|x|1" }, { ":{red}x", "me|:|{red}x|1" }, { ":{", "me|:|{|1" },
    { ":\303\244rgert sich", "me|:|\303\244rgert sich|2" }, { ":\360\237\230\200", "me|:|\360\237\230\200|1" }, { ":%s%n", "me|:|%s%n|1" }, { ":north", "me|:|north|1" }, { ":1", "me|:|1|1" }, { ":@save", "me|:|@save|1" },
    /* Whole words come first, and what only begins so does not count. */
    { ":)", "grin|:)||0" }, { ":) x", "grin|:)|x|1" }, { ":)x", "me|:|)x|1" }, { ":))", "me|:|))|1" }, { ":( x", "me|:|( x|2" }, { ":)) x", "me|:|)) x|2" }, { ";", "wink|;-)||0" }, { ";x", "Unknown command." }, { ";-", "wink|;-)||0" }, { ";-x", "Unknown command." },
    /* Not for these. */
    { "mesmiles", "Unknown command." }, { "xsmiles", "Unknown command." }, { "x smiles", "ex|x|smiles|1" }, { "7up", "Unknown command." }, { "7 up", "ex|7|up|1" }, { "!x", "Unknown command." }, { "! x", "Unknown command." }, { "!", "Unknown command." }, { ".x", "Unknown command." },
    { "{x", "Unknown command." }, { "\303\244", "Unknown command." }, { "@:x", "Unknown command." }, { "\\x", "Unknown command." }
  };
  stage g;
  char line[600];
  size_t i, n;
  stage_basic(&g);
#define TELLS(NAME, ALIASES, MORE) stage_file(&g, "commands/" NAME ".lua", "command { aliases = { " ALIASES " }" MORE " } function cmd_" NAME "(pc, args) pc:tell('" NAME "|' .. args.verb .. '|' .. args.text .. '|' .. #args.words) end")
  TELLS("me", "':'", "");
  TELLS("say", "\"'\", '\"'", "");
  TELLS("grin", "':)'", "");
  TELLS("wink", "';-)'", "");
  TELLS("ex", "'x', '7'", "");
  TELLS("secret", "'!'", ", level = 50");
  stage_must_load(&g);
  for (i = 0; i < ARRAY_LEN(lines); i++) {
    const char *seen = type(&g, lines[i][0]);
    if (strcmp(lines[i][0], ";") == 0 || strcmp(lines[i][0], ";-") == 0) { CHECK(strstr(seen, "wink|;")); continue; }          /* the start of a longer one */
    if (strncmp(seen, lines[i][1], strlen(lines[i][1])) != 0 || strcspn(seen, "\n") != strlen(lines[i][1])) { fprintf(stderr, "  typed: %s\n  seen: %s\n  want: %s\n", lines[i][0], seen, lines[i][1]); CHECK(0); }
  }
  /* A word may be longer than any command, and is no command without the mark. */
  for (n = 60; n < 500; n += n < 70 ? 1 : 97) {
    memset(line, 'h', n);
    line[n] = 0;
    CHECK_SEES(type(&g, line), "Unknown command.");
    line[0] = ':';
    CHECK_SEES(type(&g, line), "me|:|hhhhhhhhhh");           /* and all of it, over several lines */
  }
  stage_close(&g);
}

const test_case suite_script[] = {
  { "marks", t_marks, T_PLAIN },
  { "waiting", t_waiting, T_PLAIN },
  { "handlers", t_handlers, T_PLAIN },
  { "timers", t_timers, T_PLAIN },
  { "loading", t_loading, T_PLAIN },
  { "reload_all", t_reload_all, T_PLAIN },
  { "finding_commands", t_finding_commands, T_PLAIN },
  { "prompt", t_prompt, T_PLAIN },
  { "chargen", t_chargen, T_PLAIN },
  { "little_memory", t_little_memory, T_PLAIN },
  { "limits", t_limits, T_PLAIN },
  { "value_bytes", t_value_bytes, T_ROWS(ARRAY_LEN(shapes) * ARRAY_LEN(stores)) },
  { "commands_sweep", t_sweep_commands, T_SWEEP },
  { "values", t_values, T_PLAIN },
  { "stacks", t_stacks, T_PLAIN },
  { "api_tour", t_api_tour, T_PLAIN },
  { "mistyped", t_mistyped, T_PLAIN },
  { "terminal", t_terminal, T_PLAIN },
  { "questions", t_questions, T_PLAIN },
  { "chains", t_chains, T_PLAIN },
  { "hang", t_hang, T_ROWS(ARRAY_LEN(codes)) },
  { "escapes", t_escapes, T_PLAIN },
  { NULL, NULL, 0 }
};
