/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nothing a script does may hold up the server for much longer than its time.
 * Each row is something expensive, done for ever. The limits must end it soon,
 * and by the clock: a call that is slow in itself shows here.
 */
#include <time.h>
#include "stage.h"

#include <stdlib.h>

#include "log.h"
#include "platform_time.h"

/* again is NULL if it runs once: then the work comes after the last line. why
 * is given if another limit than the time or the memory may end it. */
typedef struct slow { const char *before, *again, *why; } slow;

#define MB2 "local s = ('x'):rep(2000000) "
#define KB64 "local s = ('x'):rep(65000) "
#define RATS "for i = 1, 200 do pc.location:create('rat', { n = i }) end "

static const slow slows[] = {
  /* Lua itself, on large operands. */
  { MB2 "local t = ('x'):rep(1999999) .. 'y'", "local b = s == t", NULL },
  { MB2 "local t = ('x'):rep(1999999) .. 'y'", "local b = s < t", NULL },
  { "local s, t = ('\\0'):rep(2000000), ('\\0'):rep(1999999) .. 'y'", "local b = s <= t", NULL },
  { MB2 "local t = { [s] = 1 } local k = ('x'):rep(1999999) .. 'y'", "local v = t[k]", NULL },
  { MB2 "local t = { [s] = 1 } local k = ('x'):rep(1999999) .. 'y'", "t[k] = nil", NULL },
  { "local s = ('1'):rep(2000000)", "local n = tonumber(s)", NULL },
  { "local s = ('1'):rep(2000000)", "local n = tonumber(s, 10)", NULL },
  { "local s = (' '):rep(2000000) .. '1'", "local n = tonumber(s)", NULL },
  { "local s = '0x' .. ('f'):rep(2000000)", "local ok = pcall(function() return s + 1 end)", NULL },
  { "local s = ('1'):rep(900)", "local n = s * 1", NULL },
  { "local s = ('1'):rep(2000000)", "local ok = pcall(function() for i = s, 2 do end end)", NULL },
  { "local s = ('1'):rep(2000000)", "local n = math.tointeger(s)", NULL },
  { MB2, "local n = rawequal(s, ('x'):rep(2000000))", NULL },
  { MB2, "local n = #(s .. s)", NULL },
  { MB2, "local n = s:upper()", NULL },
  { MB2, "local n = s:lower():reverse()", NULL },
  { MB2, "local n = s:sub(2)", NULL },
  { MB2, "local n = s:byte(1, 40000)", NULL },
  { MB2, "local n = s:find('y', 1, true)", NULL },
  { MB2 "local t = ('x'):rep(1000000) .. 'y'", "local n = s:find(t, 1, true)", NULL },
  { MB2 "local t = ('x'):rep(1000000) .. 'y'", "local n = s:find(t)", NULL },
  { MB2, "local n = s:find('x-y')", NULL },
  { MB2, "local n = s:gsub('x', 'y')", NULL },
  { MB2, "local n = s:gsub('', '-')", NULL },
  { MB2, "for w in s:gmatch('y') do end", NULL },
  { MB2, "local n = ('%s'):format(s)", NULL },
  { MB2, "local n = pcall(string.format, '%10s', s)", NULL },
  { MB2, "local n = ('%q'):format(s)", NULL },
  { MB2, "local n = string.pack('s4', s)", NULL },
  { MB2, "local n = string.pack('z', s)", NULL },
  { "local f = ('b'):rep(1000000)", "local n = pcall(string.pack, f)", NULL },
  { "local f = ('x'):rep(1000000)", "local n = string.pack(f)", NULL },
  { "local f = ('x'):rep(1000000)", "local n = string.packsize(f)", NULL },
  { "local f = (' '):rep(1000000)", "local n = string.unpack(f, 'x')", NULL },
  { MB2, "local n = utf8.len(s)", NULL },
  { MB2, "local n = utf8.offset(s, -1, 1)", NULL },
  { MB2, "local n = utf8.offset(s, 1999999)", NULL },
  { "local s = ('\\x80'):rep(2000000)", "local n = utf8.offset(s, 0)", NULL },
  { "local s = 'x' .. ('\\x80'):rep(2000000)", "local n = pcall(function() for p in utf8.codes(s, true) do end end)", NULL },
  { MB2, "local n = pcall(utf8.codepoint, s, 1, 40000)", NULL },
  { "local t = {} for i = 1, 40000 do t[i] = i end", "local n = select('#', table.unpack(t))", NULL },
  { "local t = {} for i = 1, 40000 do t[i] = i end", "local n = { table.unpack(t) }", NULL },
  { "local t = {} for i = 1, 40000 do t[i] = i end", "local n = table.pack(table.unpack(t))", NULL },
  { "local t = {} for i = 1, 40000 do t[i] = i end local function f(...) local a = ... return a end", "local n = f(table.unpack(t))", NULL },
  { "local t = {} for i = 1, 40000 do t[i] = i end local function f(...) for i = 1, 400 do local a, b = ... , ... end end", "f(table.unpack(t))", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = 'x' end", "local n = #table.concat(t)", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end", "table.move(t, 1, 200000, 2)", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end", "table.insert(t, 1, 0) table.remove(t, 1)", NULL },
  { "local t = {} for i = 1, 100000 do t[i] = -i end", "table.sort(t) table.sort(t, function(a, b) return a > b end)", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end for i = 1, 199999 do t[i] = nil end", "local n = next(t)", NULL },
  { "local t = {} for i = 1, 100000 do t['k' .. i] = i end for i = 1, 99999 do t['k' .. i] = nil end", "local n = next(t)", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end", "for k in pairs(t) do end", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end", "for k in ipairs(t) do end", NULL },
  { "", "local ok = pcall(string.rep, 'x', 1e15)", NULL },
  { "", "local ok = pcall(string.rep, '', 1e15)", NULL },
  { "", "local ok = pcall(string.rep, 'x', 4000000, 'yy')", NULL },
  { "", "local t = {} for i = 1, 100000 do t[i] = {} end", NULL },
  { "", "local s = '' for i = 1, 10000 do s = s .. 'x' end", NULL },
  { "local t = setmetatable({}, { __len = function() return 1e15 end })", "pcall(table.insert, t, 1, 1)", NULL },
  { "local t = setmetatable({}, { __len = function() return 1e15 end })", "pcall(table.remove, t, 1)", NULL },
  { "local t = setmetatable({}, { __len = function() return 1e15 end })", "pcall(table.unpack, t)", NULL },

  /* Storing values. */
  { "local t = { 1 } for i = 1, 40 do t = { t, t } end", "local ok = pcall(function() world.data.x = t end)", NULL },
  { "local t = { 1 } for i = 1, 6 do t = { t, t, t, t } end", "local ok = pcall(function() world.data.x = t end)", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end", "local ok = pcall(function() world.data.x = t end)", NULL },
  { "local t = {} for i = 1, 220 do t[i] = i end", "world.data.x = t world.data.x = nil", NULL },
  { MB2, "local ok = pcall(function() world.data.x = s end)", NULL },
  { MB2, "local ok = pcall(function() world.data[s] = 1 end)", NULL },
  { MB2, "local v = world.data[s]", NULL },
  { "local t = {} for i = 1, 200000 do t['k' .. i] = i end", "pcall(pc.create, pc, 'thing', t)", NULL },
  { "local t = {} for i = 1, 30 do t['k' .. i] = ('x'):rep(4000) end", "pc:create('thing', t):delete()", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end", "pcall(pc.emit, pc, 'poke', 0, t)", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = i end", "pcall(pc.act, pc, { action = 'poke', data = t })", NULL },
  { "local t = {} for i = 1, 220 do t[i] = i end", "pc:act{ action = 'poke', data = t }", NULL },
  { "local r = pc:create('thing') r.x = {} for i = 1, 20 do r['k' .. i] = ('x'):rep(4000) end", "local v = r:values()", NULL },
  { "local r = pc:create('thing') for i = 1, 20 do r['k' .. i] = ('x'):rep(4000) end", "for k, v in pairs(r) do end", NULL },

  /* Searching. */
  { "for i = 1, 900 do pc:create('thing', { n = i }) end", "local n = pc:find{}", NULL },
  { "for i = 1, 900 do pc:create('thing', { n = i }) end", "local n = pc:count{ n = 5 }", NULL },
  { "for i = 1, 900 do pc:create('thing', { n = i }) end", "for r in pc:each() do end", NULL },
  { "for i = 1, 900 do pc:create('thing', { n = i }) end", "local n = pc:get('bag')", NULL },
  { "for i = 1, 200 do pc:create('thing', { n = i, name = ('b '):rep(2000) .. 'a' }) end local m = ('a '):rep(127)", "local n = pc:find{ match = m }", NULL },
  { MB2, "local n = pc:find{ match = s }", NULL },
  { "for i = 1, 900 do pc:create('thing', { n = i, name = ('b '):rep(199) .. 'a' }) end local m = ('a '):rep(127)", "local n = pc:find{ match = m }", NULL },
  { "for i = 1, 900 do pc:create('thing', { n = i, name = ('{red}{/}'):rep(49) .. 'ab' }) end", "local n = pc:find{ match = 'zz' }", NULL },
  { "for i = 1, 100 do pc:create('thing', { v = ('x'):rep(4000) .. i }) end local v = ('x'):rep(4000) .. 'y'", "local n = pc:find{ v = v }", NULL },
  { "local t = {} for i = 1, 220 do t[i] = i end for i = 1, 100 do pc:create('thing', { n = i, v = t }) end", "local n = pc:find{ v = t, n = 0 }", NULL },
  { "local t = {} for i = 1, 200000 do t['k' .. i] = 1 end", "local ok = pcall(pc.find, pc, t)", NULL },
  { "local t = {} for i = 1, 200000 do t[i] = 'x' end", "local ok = pcall(pc.find, pc, { tag = t })", NULL },
  { RATS, "local n = world.find{ limit = 1e9 }", NULL },
  { RATS, "local n = world.find{ limit = 1, match = 'zzz' }", NULL },
  { RATS, "local n = pc.location:characters()", NULL },
  { RATS, "pc:act{ action = 'poke' }", NULL },
  { RATS, "pc:act{ action = 'poke', distance = 20 }", NULL },
  { RATS, "pc:emit('poke', 20)", "limit reached" },
  { "for i = 1, 900 do pc:create('thing', { n = i }) end", "for r in pc:each() do r:move_to(pc.location) end for r in pc.location:each{ object = 'thing' } do r:move_to(pc) end", NULL },
  { "local t = {} for i = 1, 1000 do t[i] = pc.location end", "world.tell_all('x', t)", NULL },
  { "local t = {} for i = 1, 1000 do t[i] = pc.location end", "pc.location:tell('x', t)", NULL },
  { "local b = pc:create('bag') for i = 1, 6 do b = b.contents:create('bag') end", "pc:create('bag'):delete()", NULL },

  /* The map. */
  { "", "local n = world.locations_in_range(pc, 20)", NULL },
  { "", "local n = world.locations_in_range(pc, 1e9)", NULL },
  { "", "local n = world.pcs_in_range(pc, 20)", NULL },
  { "", "local n = world.can_see(pc, world.location(20, 20))", NULL },
  { "", "local n = world.path(pc, world.location(1000, 1000), 1000)", NULL },
  { "", "local n = world.path(pc, world.location(3, 3), 1000)", NULL },
  { "", "local n = pc.location:exits()", NULL },
  { "local x = 0", "x = x + 100 local n = world.location(x, 0).terrain", NULL },
  { "local x = 0", "x = x + 40 local n = world.locations_in_range(world.location(x, 0), 20)", NULL },
  { "local x = 0", "x = x + 1 world.location(x, 50):set_terrain('floor')", NULL },
  { "local x = 0", "x = x + 1 world.location(x, 50):create('bag')", NULL },
  { "", "pc:draw_map{ distance = 20 }", "limit reached" },

  /* The terminal and texts. */
  { KB64, "local n = text.width(s)", NULL },
  { KB64, "local n = text.cut(s, 10)", NULL },
  { KB64, "local n = text.wrap(s, 1)", NULL },
  { KB64, "local n = text.wrap(s, 1000, 999)", NULL },
  { "local s = ('x '):rep(32000)", "local n = pcall(text.wrap, s, 1000, 998)", NULL },
  { KB64, "local n = text.pad(s, 1000, 'center')", NULL },
  { "local s = ('\\n'):rep(65000)", "local n = pcall(text.pad, s, 1000, 'center')", NULL },
  { KB64, "local n = text.strip(s)", NULL },
  { KB64, "local n = text.escape(s)", NULL },
  { "local s = ('{'):rep(65000)", "local n = text.escape(s)", NULL },
  { "local s = ('{ '):rep(32000)", "local n = text.width(s)", NULL },
  { "local s = ('{ {red red } '):rep(4600)", "local n = text.width(s)", NULL },
  { "local s = ('{red blue green on_red bold dim x}'):rep(1800)", "local n = text.width(s)", NULL },
  { "local s = ('{'):rep(80) .. '}' s = s:rep(780)", "local n = text.width(s)", NULL },
  { KB64, "local n = text.style(s, 'red')", NULL },
  { "local s = ('red '):rep(16000)", "local n = text.style('x', s)", NULL },
  { "local s = ('zzz '):rep(16000)", "local n = pcall(text.style, 'x', s)", NULL },
  { KB64, "local n = pcall(text.gradient, s, 'red', 'blue')", NULL },
  { "local s = ('x'):rep(65000)", "local n = text.gradient(s, '#010203', '#fefdfc')", NULL },
  { KB64, "local n = text.capital(s)", NULL },
  { KB64, "local n = text.article(s)", NULL },
  { "local s = (' '):rep(65000)", "local n = text.article(s)", NULL },
  { KB64, "local n = text.plural(s)", NULL },
  { KB64, "local n = text.plural(2, s)", NULL },
  { KB64, "local n = pcall(text.box, s)", NULL },
  { KB64, "local n = pcall(text.box, s, { width = 5 })", NULL },
  { KB64, "local n = pcall(text.box, 'x', { title = s })", NULL },
  { KB64, "local n = pcall(text.box, 'x', { color = s })", NULL },
  { KB64, "local n = pcall(text.rule, s)", NULL },
  { KB64, "local n = pcall(text.bar, 1, 2, { label = s })", NULL },
  { "", "local n = text.bar(1, 2, { width = 1000 })", NULL },
  { "", "local n = text.rule('x', { width = 1000 })", NULL },
  { KB64, "local n = pcall(text.columns, { s })", NULL },
  { KB64, "local n = pcall(text.columns, { s, s, s })", NULL },
  { "local t = {} for i = 1, 100000 do t[i] = '' end", "local n = pcall(text.columns, t)", NULL },
  { "local t = {} for i = 1, 100000 do t[i] = 'x' end", "local n = pcall(text.list, t)", NULL },
  { "local t = {} for i = 1, 5000 do t[i] = { 'a', 'b', 'c', 'd' } end", "local n = pcall(text.table, t)", NULL },
  { "local t = {} for i = 1, 20 do t[i] = ('x'):rep(3200) end", "local n = pcall(text.table, { t })", NULL },
  { "local t = {} for i = 1, 20 do t[i] = ('x '):rep(800) end", "local n = pcall(text.table, { t }, { headers = t })", NULL },
  { MB2 "local t = {} for i = 1, 100000 do t[i] = s end", "local n = pcall(text.list, t)", NULL },
  { MB2 "local t = {} for i = 1, 20 do t[i] = s end", "local n = pcall(text.table, { t, t, t })", NULL },
  { "local t = setmetatable({}, { __len = function() return 1e9 end })", "local n = pcall(text.list, t)", NULL },
  { "local t = setmetatable({}, { __len = function() return 100000 end, __index = function() return 'x' end })", "local n = pcall(text.list, t)", NULL },
  { "local t = setmetatable({}, { __len = function() return 1e9 end, __index = function(t) return t end })", "local n = pcall(text.table, t)", NULL },
  /* The elements. */
  { "local t = {} for i = 1, 100000 do t[i] = i % 7 end", "local n = text.spark(t, { width = 1000 })", NULL },
  { "local t = {} for i = 1, 100000 do t[i] = i % 7 end", "local n = pcall(text.graph, t, { height = 100, width = 1000 })", NULL },
  { "local t = setmetatable({}, { __len = function() return 1e9 end, __index = function(_, i) return i end })", "local n = pcall(text.spark, t)", NULL },
  { "local t = setmetatable({}, { __len = function() return 100000 end, __index = function(_, i) return i end })", "local n = pcall(text.graph, t, { height = 100 })", NULL },
  { "local t = {} for i = 1, 1000 do t[i] = { 'x', i, 1000 } end", "local n = pcall(text.bars, t, { width = 1000 })", NULL },
  { KB64 "local t = {} for i = 1, 1000 do t[i] = { s, 1 } end", "local n = pcall(text.bars, t)", NULL },
  { KB64, "local n = pcall(text.bars, { { s, 1 } }, { title = s, border = true })", NULL },
  { "local t = {} for i = 1, 1000 do t[i] = ('#'):rep(60) end", "local n = pcall(text.grid, t)", NULL },
  { "local t = {} for i = 1, 60 do t[i] = ('.#'):rep(500) end", "local n = pcall(text.grid, t, { legend = { ['#'] = 'red', ['.'] = 'blue' }, width = 1000 })", NULL },
  { "local t = {} for i = 1, 1000 do t[i] = 'x' end local m = {} for i = 1, 1000 do m[i] = { x = 1, y = i, name = 'n', color = 'red' } end", "local n = pcall(text.grid, t, { marks = m, key = true })", NULL },
  { "local r = {} for i = 1, 255 do r[i] = utf8.char(0x4dff + i) end local t = {} for i = 1, 60 do t[i] = r end", "local n = pcall(text.grid, t, { wide = true })", NULL },
  { "local r = setmetatable({}, { __len = function() return 1000 end, __index = function() return 'x' end }) local t = setmetatable({}, { __len = function() return 1000 end, __index = function() return r end })", "local n = pcall(text.grid, t)", NULL },
  { KB64, "local n = pcall(text.grid, { s })", NULL },
  { KB64, "local n = pcall(text.panels, { s, s })", NULL },
  { "local s = ('x '):rep(1000) local t = {} for i = 1, 32 do t[i] = s end", "local n = pcall(text.panels, t)", NULL },
  { "local s = ('\\n'):rep(2000) local t = {} for i = 1, 32 do t[i] = { s, width = 1 } end", "local n = pcall(text.panels, t, { gap = 100 })", NULL },
  { "local t = {} for i = 1, 100 do t[i] = 'up' end", "local n = text.compass(t)", NULL },
  { "", "local n = pc.text.compass()", NULL },
  { "local t = {} t[1] = 'x' t[2] = t", "local n = pcall(text.tree, t)", NULL },
  { "local t = 'x' for i = 1, 15 do t = { 'x', t, t } end", "local n = pcall(text.tree, { t })", NULL },
  { "local t = {} for i = 1, 2000 do t[i] = ('word '):rep(6) end", "local n = pcall(text.tree, t, { width = 1 })", NULL },
  { "local t = {} for i = 1, 10000 do t[i] = { 'a b c', true } end", "local n = pcall(text.checklist, t, { width = 1 })", NULL },
  { KB64, "local n = pcall(text.checklist, { s }, { width = 1 })", NULL },
  { "", "pc:minimap{ distance = 20, sight = false }", "limit reached" },
  { "", "pc:minimap{ distance = 20, pixels = true }", "limit reached" },
  { "", "local n = pc.text.draw_map{ distance = 1e9 // 1 | 0 }", NULL },
  { "local t = {} for i = 1, 100000 do t[i] = pc.location end", "local n = pcall(pc.text.draw_map, { distance = 20, locations = t })", NULL },
  { "local t = {} for i = 1, 1000 do t[i] = { at = pc, name = 'x', glyph = '#', color = 'red', edge = true } end", "local n = pcall(pc.text.minimap, { distance = 20, marks = t })", NULL },
  { "local t = setmetatable({}, { __len = function() return 100000 end, __index = function() return pc end })", "local n = pcall(pc.text.draw_map, { locations = t })", NULL },
  { "", "pc:progress('x', 0)", "limit reached" },
  { "", "pc:progress('x', 100, { stop = function() return true end })", "limit reached" },
  { KB64, "pcall(pc.progress, pc, s, 0)", NULL },
  { "pc:progress('x', 100, { stop = function() while true do end end })", NULL, NULL },
  { MB2, "pcall(pc.tell, pc, s)", NULL },
  { "", "pcall(pc.tell, pc, 'x')", NULL },
  { KB64, "pcall(pc.set_screen, pc, { colors = s })", NULL },
  { "", "pc:set_screen{ width = 80 }", NULL },
  { "", "local n = pc.screen", NULL },
  { MB2, "pcall(pc.run, pc, s)", NULL },

  /* Chance, and the rest. */
  { "local t = {} for i = 1, 200000 do t[i] = 1 end", "local n = pick_weighted(t)", NULL },
  { "local t = {} for i = 1, 100000 do t[i] = 1 end", "local n = shuffle(t)", NULL },
  { "local t = setmetatable({}, { __len = function() return 100000 end, __index = function() return 1 end })", "local n = shuffle(t)", NULL },
  { "local s = ('1000d6+'):rep(20) .. '1000d6'", "local n = dice(s)", NULL },
  { MB2, "local n = pcall(dice, s)", NULL },
  { "", "local n = random(1, 6)", NULL },
  { "", "log('x')", NULL },
  { MB2, "log(s)", NULL },
  { "", "local n = world.commands(pc)", NULL },
  { "", "local n = world.objects()", NULL },
  { MB2, "local n = world.objects(s)", NULL },
  { MB2, "local n = world.object(s)", NULL },
  { MB2, "local n = world.find_pc(s)", NULL },
  { MB2, "local n = world.ref(s)", NULL },
  { MB2, "local n = pcall(pc.create, pc, s)", NULL },
  { MB2, "local n = pcall(use, s)", NULL },
  { MB2, "local n = pcall(error, s)", NULL },
  { MB2, "local n = pcall(world.data.has_tag, world.data, s)", NULL },
  { MB2, "local n = tostring(s)", NULL },
  { "", "local n = world.date()", NULL },
  { "local f = function() end", "pcall(start, f)", NULL },
  { "local t = setmetatable({}, { __index = function(t, k) return k end })", "local n = pcall(pc.box, pc, 'x', t)", NULL },
  { "", "xpcall(error, function(m) return m:rep(1000000) end, 'x')", NULL },
  { "local t = setmetatable({}, { __eq = function() return true end }) local u = setmetatable({}, getmetatable(t))", "local n = t == u", NULL },
  { "local t = setmetatable({}, { __concat = function(a, b) return ('x'):rep(100000) end })", "local n = t .. t", NULL },

  /* Calls without an end. */
  { "local function f() return f() + 1 end", "pcall(f)", NULL },
  { "local function f(...) return f(...) + 1 end", "pcall(f, 1, 2, 3, 4, 5, 6, 7, 8, 9)", NULL },
  { "local function f() return f() + 1 end", "xpcall(f, function(m) return m .. '!' end)", NULL },
  { "local function f() return f() + 1 end", "xpcall(f, f)", NULL },
  { "local t = setmetatable({}, {}) getmetatable(t).__index = function(t, k) return t[k + 1] end", "pcall(function() return t[1] end)", NULL },
  { "local function f() return (pcall(f)) end", "f()", NULL },
  { "local function f() return (pcall(f) and pcall(f)) end", "f()", NULL },
  { "local function f() return (('x'):gsub('.', f)) end", "pcall(f)", NULL },
  { "local function f() table.sort({ 3, 2, 1 }, f) return true end", "pcall(f)", NULL },
  { "local function f() return f() + 1 end f()", NULL, NULL },
  { "local function f(n) if n == 0 then error(('x'):rep(2000000)) end return f(n - 1) + 1 end f(10000)", NULL, NULL },
  { "local function f(n) if n == 0 then while true do end end return f(n - 1) + 1 end f(10000)", NULL, NULL },
  { RATS "local function f() return f() + 1 end for i = 1, 50 do pc:emit('poke', f) end f()", NULL, NULL },

  /* What is left to do when the script itself is over. */
  { "local t = {} for i = 1, 220 do t[i] = i end for i = 1, 900 do t[220] = i pc:create('thing', { t = t }) end", NULL, NULL },
  { "local s = ('x'):rep(4000) for i = 1, 900 do pc:create('thing', { t = s .. i }) end", NULL, NULL },
  { "for i = 1, 900 do pc:create('thing', { n = i }) end error('x')", NULL, NULL },
  { "for i = 1, 900 do pc:create('thing', { n = 5 }) end", NULL, NULL },
  { "for i = 1, 100 do world.location(i * 70, 0):create('thing', { n = i }) end error('x')", NULL, NULL },
  { RATS "for i = 1, 50 do pc:emit('poke', 20) end", NULL, NULL },
  { RATS "for i = 1, 200 do pc:emit('poke') end", NULL, NULL },
  { "for i = 1, 200 do pc.location:create('rat', { n = i }):after(0, 'on_poke') end", NULL, NULL }
};

/* Any other error would only mean that the row itself is wrong. */
static int ended_by(const char *why)
{
  buffer b;
  int good;
  buf_init(&b, MEM_GENERAL, 0);
  log_recent(LOG_SCRIPT, 1, "", 0, &b);
  buf_add_c(&b, 0);
  good = b.data != NULL;
  if (good && !(why && strstr(b.data, why)))
    good = strstr(b.data, "stopped: ") || strstr(b.data, "timed out") || strstr(b.data, "not enough memory") || strstr(b.data, "out of memory");
  buf_free(&b);
  return good;
}

/* What the debug build may take for 100 ms of time: it is several times slower. */
#define SOON_MS (getenv("MUD_STRICT") ? 150u : 1500u)

static void t_slow(void)
{
  const slow *a = &slows[test_row()];
  char code[4000];
  stage g;
  clock_t from;
  uint64_t took;
  const char *text;
  stage_basic(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 100;
  (void)stage_run(&g, "pc:tell('warm')");
  (void)snprintf(code, sizeof code, a->again ? "%s pc:tell('ready') while true do %s end" : "%s", a->before, a->again);
  fprintf(stderr, "  %s\n", code);
  from = clock();                                          /* its own time: the machine may have more to do */
  text = stage_run(&g, code);
  took = (uint64_t)((double)(clock() - from) * 1e6 / CLOCKS_PER_SEC);
  if (getenv("MUD_TIMES")) {                               /* a file that gets a line for each */
    FILE *out = fopen(getenv("MUD_TIMES"), "a");
    if (out) { fprintf(out, "%6lu us  %.60s | %s\n", UL(took), a->before, a->again ? a->again : "(once)"); (void)fclose(out); }
  }
  if (a->again && (!strstr(text, "Something went wrong") || !ended_by(a->why))) { fprintf(stderr, "  seen: %.300s\n", text); script_said(); CHECK(0); }
  if (took > SOON_MS * 1000u) { fprintf(stderr, "  took %lu us\n", UL(took)); script_said(); CHECK(0); }
  CHECK_U(g.w.log.depth, 0);
  CHECK_TEXT(stage_run(&g, "pc:tell('fine')"), "fine");
  stage_close(&g);
}

const test_case suite_freeze[] = {
  { "slow", t_slow, T_ROWS(ARRAY_LEN(slows)) },
  { NULL, NULL, 0 }
};
