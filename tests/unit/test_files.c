/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Content files that somebody wrote wrongly, or meant to do harm with. Every
 * file is either good, now and when the server starts again, or refused with a
 * reason that names it, while the version from before goes on working.
 */
#include "stage.h"

#include <stdlib.h>

#include "game.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "utf8.h"
#include "undo.h"

#define GROUP 4

/* The kinds of files: a good version, and something that shows that it works. */
enum { K_OBJECT, K_COMMAND, K_LIB, K_CHARGEN, K_PROMPT, K_MAP, KINDS };
static const struct { const char *path, *good, *proof, *want; } kinds[KINDS] = {
  { "objects/x.lua", "object { id = 'x', name = 'old x' }", "pc:tell(pc:create('x').name)", "old x" },
  { "commands/x.lua", "function cmd_x(pc) pc:tell('old x') end", NULL, "old x" },
  { "lib/x.lua", "function name() return 'old x' end", "pc:tell(use('lib/x').name())", "old x" },
  { "chargen.lua", "function chargen() return { name = 'Eve' } end", "pc:tell('old x')", "old x" },
  { "prompt.lua", "function prompt() return 'old x' end", "pc:tell('old x')", "old x" },
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.' } }", "pc:tell('old x')", "old x" }
};

/* Where the value goes: $ stands for it. */
static const struct { int kind; const char *text; } holes[] = {
  { K_OBJECT, "object($)" }, { K_OBJECT, "object { id = $ }" }, { K_OBJECT, "object { id = 'x', tags = $ }" }, { K_OBJECT, "object { id = 'x', tags = { 'good', $ } }" },
  { K_OBJECT, "object { id = 'x', max_copies = $ }" }, { K_OBJECT, "object { id = 'x', carries = $ }" }, { K_OBJECT, "object { id = 'x', holds = $ }" },
  { K_OBJECT, "object { id = 'x', holds = { $ } }" }, { K_OBJECT, "object { id = 'x', holds = { { $ } } }" }, { K_OBJECT, "object { id = 'x', holds = { { 'thing', $ } } }" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', count = $ } } }" }, { K_OBJECT, "object { id = 'x', holds = { { 'thing', { v = $ } } } }" },
  { K_OBJECT, "object { id = 'x', carries = { { 'thing', { [$] = 1 } } } }" },
  { K_OBJECT, "object { id = 'x', name = $ }" }, { K_OBJECT, "object { id = 'x', glyph = $ }" }, { K_OBJECT, "object { id = 'x', glyph_wide = $ }" },
  { K_OBJECT, "object { id = 'x', color = $ }" }, { K_OBJECT, "object { id = 'x', blocks_move = $ }" }, { K_OBJECT, "object { id = 'x', blocks_actions = $ }" },
  { K_OBJECT, "object { id = 'x', any = $ }" }, { K_OBJECT, "object { id = 'x', any = { deep = { $ } } }" }, { K_OBJECT, "object { id = 'x', [$] = 1 }" },
  { K_OBJECT, "object { id = 'x' } listen($)" }, { K_OBJECT, "object { id = 'x' } listen { activity = $, handler = 'h' } function h() end" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', scope = $, handler = 'h' } function h() end" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', actor = $, handler = 'h' } function h() end" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', actor_tag = $, handler = 'h' } function h() end" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', handler = $ }" }, { K_OBJECT, "object { id = 'x' } listen { activity = 'a', handler = 'h' } h = $" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', handler = 'h', [$] = 1 } function h() end" },
  { K_COMMAND, "command($) function cmd_x() end" }, { K_COMMAND, "command { level = $ } function cmd_x() end" }, { K_COMMAND, "command { help = $ } function cmd_x() end" },
  { K_COMMAND, "command { aliases = $ } function cmd_x() end" }, { K_COMMAND, "command { aliases = { 'xx', $ } } function cmd_x() end" }, { K_COMMAND, "cmd_x = $" },
  { K_COMMAND, "command { [$] = 1 } function cmd_x() end" },
  { K_LIB, "return $" }, { K_LIB, "x = $" }, { K_LIB, "use($)" }, { K_LIB, "error($)" }, { K_LIB, "setmetatable(_ENV, $)" }, { K_LIB, "_ENV = $ x = 1" }, { K_LIB, "_ENV[$] = 1" },
  { K_LIB, "local t = setmetatable({}, { __index = $, __newindex = $, __call = $ }) local a = t.x t.y = 1 t()" },
  { K_LIB, "for a, b in $ do end" }, { K_LIB, "local t = $ for i = 1, #t do local a = t[i] end" }, { K_LIB, "print($) warn($)" },
  { K_CHARGEN, "chargen = $" }, { K_CHARGEN, "version = $ function chargen() end" }, { K_CHARGEN, "migrate = $ function chargen() end" },
  { K_PROMPT, "prompt = $" }, { K_PROMPT, "function prompt() return $ end" }, { K_PROMPT, "function prompt() error($) end" },
  { K_MAP, "map($)" }, { K_MAP, "map { origin = $, legend = { ['.'] = 'floor' }, rows = { '.' } }" },
  { K_MAP, "map { origin = { x = $, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.' } }" },
  { K_MAP, "map { origin = { x = 0, y = 0, z = $ }, legend = { ['.'] = 'floor' }, rows = { '.' } }" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, region = $, legend = { ['.'] = 'floor' }, rows = { '.' } }" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, legend = $, rows = { '.' } }" }, { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { [$] = 'floor' }, rows = { '.' } }" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = $ }, rows = { '.' } }" }, { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', $ } }, rows = { '.' } }" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', { 'thing', $, count = $ } } }, rows = { '.' } }" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = $ }" }, { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.', $ } }" }
};

static const char *const values[][GROUP] = {
  { "nil", "true", "false", "''" },
  { "0", "1", "-1", "1.5" },
  { "2^53", "math.maxinteger", "math.mininteger", "1 << 32" },
  { "0/0", "math.huge", "1e300", "20" },
  { "'x'", "'thing'", "'X Y'", "'nosuch'" },
  { "'\\0'", "'\\27[2J\\r\\n\\7'", "'\\xff\\xfe'", "'\\u{200f}\\u{0301}'" },
  { "'{red'", "'%n%s%99999d'", "'../../../etc/passwd'", "'a\\nb'" },
  { "('x'):rep(100000)", "('x'):rep(64)", "('x'):rep(65)", "'\\u{4e2d}'" },
  { "{}", "{ 'a', 'b' }", "{ 'thing' }", "{ [0] = 1, [1.5] = 2, x = 4 }" },
  { "{ [{}] = {} }", "{ {} }", "{ { {} } }", "{ 'thing', 'thing', 'thing' }" },
  { "evil.cycle()", "evil.many()", "evil.deep()", "evil.ghost" },
  { "evil.endless(type)", "evil.endless(rawequal)", "evil.endless(function() return 'x' end)", "evil.endless(function() while true do end end)" },
  { "evil.liar(-5, 1)", "evil.liar(0, 1)", "evil.liar(3, -1)", "evil.liar(1, 1 << 40)" },
  { "evil.angry", "evil.liar(2, 'x')", "evil.liar(2, 1e15)", "evil" },
  { "print", "function() end", "function() while true do end end", "function(...) error(..., 0) end" },
  { "object", "_ENV", "world", "math" }
};

/* Values that lie about themselves. */
static const char *const evil[] = {
  "function cycle() local t = {} t.t = t t[1] = t return t end",
  "function many() local t = {} for i = 1, 3000 do t[i] = 'w' .. i end return t end",
  "function deep() local t = {} for i = 1, 5000 do t = { t } end return t end",
  "function endless(f) return setmetatable({}, { __len = function() return math.maxinteger end, __index = f }) end",
  "function liar(a, b) local n = 0 return setmetatable({ 'one' }, { __len = function() n = n + 1 return n == 1 and a or b end, __index = function(_, i) return 'w' .. tostring(i) end }) end",
  "ghost = setmetatable({}, { __tostring = function() return 5 end, __name = 7, __len = function() return 'x' end, __pairs = function() error() end })",
  "angry = setmetatable({}, { __index = function() error('no\\27[2J') end, __newindex = function() error({}) end, __tostring = function() error({}) end, __len = function() error(nil) end, __call = function() error(true) end })",
  NULL
};

static err load(stage *g, int kind, int commit, uint64_t *took)
{
  uint64_t from = time_mono_us();
  err e;
  buf_clear(&g->problems);
  if (kind == K_MAP) e = script_map(g->s, "x", commit, NULL, &g->problems);
  else e = script_load(g->s, kinds[kind].path, commit, &g->problems);
  *took = time_mono_us() - from;
  buf_add_c(&g->problems, 0);
  g->problems.len--;
  return e;
}

static void works(stage *g, int kind)
{
  const char *said = kinds[kind].proof ? stage_run(g, kinds[kind].proof) : type(g, "x");
  CHECK_TEXT(said, kinds[kind].want);
}

/* One bad or good text in place of a good file. */
/* Back to the good version, which must work as before. */
static void put_back(stage *g, int kind)
{
  uint64_t took;
  stage_file(g, kinds[kind].path, kinds[kind].good);
  if (load(g, kind, 1, &took) != ERR_OK) { fprintf(stderr, "  %s", g->problems.data); CHECK(0); }
  works(g, kind);
}

static void try_file(stage *g, int kind, const char *text, const char *why);

static int out_of_time(const char *reason) { return strstr(reason, "it took too long") != NULL; }

/* On a machine with too much to do a good file runs out of time as well, now
 * and then. Whoever finds that asks again with a lot of time. */
static int more_time(stage *g, int kind, const char *text, const char *why)
{
  const long was = (long)g->cfg.v[CFG_SCRIPT_COMMAND_MS];
  if (was >= 1000) return 0;
  g->cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;
  put_back(g, kind);
  try_file(g, kind, text, why);
  g->cfg.v[CFG_SCRIPT_COMMAND_MS] = was;
  return 1;
}

static void try_file(stage *g, int kind, const char *text, const char *why)
{
  const char *path = kinds[kind].path, *p;
  char reason[2][2100], bad[200];
  err e[2];
  uint64_t took;
  int k;
  stage_file(g, path, text);
  for (k = 0; k < 2; k++) {
    e[k] = load(g, kind, k, &took);
    if (took > 2000000) { fprintf(stderr, "  %s\n  took %lu us\n", text, UL(took)); CHECK(0); }
    (void)snprintf(reason[k], sizeof reason[k], "%s", g->problems.data);
    bad[0] = 0;
    if (g->problems.len > 2000) strcpy(bad, "the reason is too long");
    for (p = g->problems.data; *p; p++) if (((unsigned char)*p < 32 && *p != '\n') || *p == 127) strcpy(bad, "control characters");
    if (strlen(g->problems.data) != g->problems.len) strcpy(bad, "a zero in the reason");
    if (!utf8_valid(g->problems.data, g->problems.len)) strcpy(bad, "the reason is not UTF-8");
    if (e[k] != ERR_OK && !strstr(g->problems.data, path)) strcpy(bad, "the reason does not name the file");
    if (e[k] != ERR_OK && (strstr(g->problems.data, "(null)") || strstr(g->problems.data, "ERR_"))) strcpy(bad, "the reason is not for people");
    if (why && *why && !strstr(g->problems.data, why)) (void)snprintf(bad, sizeof bad, "not seen: %.150s", why);
    if (why && (e[k] == ERR_OK) != !*why) strcpy(bad, *why ? "it is accepted" : "it is refused");
    if (bad[0] && out_of_time(g->problems.data) && more_time(g, kind, text, why)) return;
    if (bad[0]) { fprintf(stderr, "  %.300s\n  %s: %.400s\n", text, bad, g->problems.data); CHECK(0); }
  }
  if (e[0] != e[1] && (out_of_time(reason[0]) || out_of_time(reason[1])) && more_time(g, kind, text, why)) return;
  if (e[0] != e[1]) { fprintf(stderr, "  %.300s\n  the check says %s, loading %s: %.200s%.200s\n", text, err_text(e[0]), err_text(e[1]), reason[0], reason[1]); CHECK(0); }
  if (getenv("MUD_MESSAGES")) {
    FILE *f = fopen(getenv("MUD_MESSAGES"), "a");
    if (f) { (void)fprintf(f, "%s => %s\n", text, e[1] == ERR_OK ? "good" : reason[1]); (void)fclose(f); }
  }
  if (kind != K_MAP) {
    buf_clear(&g->problems);
    k = script_load(g->s, NULL, 1, &g->problems) == ERR_OK;
    buf_add_c(&g->problems, 0);
    if (k != (e[1] == ERR_OK) && (out_of_time(g->problems.data) || out_of_time(reason[1])) && more_time(g, kind, text, why)) return;
    if (k != (e[1] == ERR_OK)) { fprintf(stderr, "  %.300s\n  at the start of the server: %s\n", text, k ? "good" : g->problems.data); CHECK(0); }
  }
  if (e[1] != ERR_OK) works(g, kind);
  else {                                                   /* using it does no harm either */
    (void)type(g, "x");
    (void)stage_run(g, "local x = pc:create('x') pc:tell(x.name) pc:act('a') x.contents:find{} pc:tell(use('lib/x').name)");
  }
  CHECK(g->w.log.depth == 0);
}

static void files_open(stage *g)
{
  int i;
  stage_basic(g);
  g->cfg.v[CFG_SCRIPT_COMMAND_MS] = 20;                    /* loading may take ten times that */
  stage_lines(g, "lib/evil.lua", evil);
  for (i = 0; i < K_MAP; i++) if (i != K_PROMPT) stage_file(g, kinds[i].path, kinds[i].good);
  buf_clear(&g->problems);
  if (script_load(g->s, NULL, 1, &g->problems) != ERR_OK) { buf_add_c(&g->problems, 0); fprintf(stderr, "  %s", g->problems.data); CHECK(0); }
}

static void t_values(void)
{
  size_t hole = test_row() / ARRAY_LEN(values), group = test_row() % ARRAY_LEN(values), i;
  stage g;
  files_open(&g);
  if (holes[hole].kind == K_PROMPT) stage_file(&g, "prompt.lua", kinds[K_PROMPT].good);
  for (i = 0; i < GROUP; i++) {
    char text[2000];
    const char *p;
    size_t n = (size_t)snprintf(text, sizeof text, "local evil = use('lib/evil') ");
    for (p = holes[hole].text; *p; p++) {
      if (*p == '$') n += (size_t)snprintf(text + n, sizeof text - n, "%s", values[group][i]);
      else text[n++] = *p;
    }
    text[n] = 0;
    put_back(&g, holes[hole].kind);
    try_file(&g, holes[hole].kind, text, NULL);
  }
  put_back(&g, holes[hole].kind);
  stage_close(&g);
}

/* Texts with the reason that must be given; "" when they are good. */
static const struct { int kind; const char *text, *why; } texts[] = {
  { K_OBJECT, "", "must describe an object" },
  { K_OBJECT, "-- nothing", "must describe an object" },
  { K_OBJECT, "object", "syntax error" },
  { K_OBJECT, "object {", "expected" },
  { K_OBJECT, "object { id = 'x'", "expected" },
  { K_OBJECT, "object { id = 'x' } }", "unexpected symbol near '}'" },
  { K_OBJECT, "object { id = 'x' } object { id = 'x' }", "only one object" },
  { K_OBJECT, "object { id = 'x' } object { id = 'y' }", "only one object" },
  { K_OBJECT, "object { id = 'y' }", "the id is 'y', but the file is objects/x.lua" },
  { K_OBJECT, "object { name = 'x' }", "object needs an id" },
  { K_OBJECT, "object { id = 'X' }", "not a good id" },
  { K_OBJECT, "object { id = 7 }", "object needs an id" },
  { K_OBJECT, "object { 'x' }", "object needs an id" },
  { K_OBJECT, "object { id = 'x', 'stray' }", "every value of an object needs a name" },
  { K_OBJECT, "object { id = 'x', tags = 'item' }", "tags must be a list of names, not 'item'" },
  { K_OBJECT, "object { id = 'x', tags = { 'Two Words' } }", "'Two Words' is not a good tag" },
  { K_OBJECT, "object { id = 'x', tags = { a = true } }", "tags is a list and has no place for 'a'" },
  { K_OBJECT, "object { id = 'x', tags = { 'item', [3] = 'small' } }", "tags " },
  { K_OBJECT, "object { id = 'x', tags = { [0] = 'item' } }", "tags is a list and has no place for '0'" },
  { K_OBJECT, "object { id = 'x', tags = { [0] = 'item', 'small' } }", "tags is a list and has no place for '0'" },
  { K_OBJECT, "object { id = 'x', tags = { 'item', [-1] = 'small' } }", "tags is a list and has no place for '-1'" },
  { K_OBJECT, "object { id = 'x', tags = { 'item', [1.5] = 'small' } }", "tags is a list and has no place for '1.5'" },
  { K_OBJECT, "object { id = 'x', holds = { [0] = 'thing' } }", "holds is a list and has no place for '0'" },
  { K_COMMAND, "command { aliases = { [0] = 'xx' } } function cmd_x() end", "aliases is a list and has no place for '0'" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { [0] = '.', '.' } }", "rows is a list and has no place for '0'" },
  { K_OBJECT, "object { id = 'x', tags = { 'item', [{}] = 1 } }", "tags is a list and has no place for 'a table'" },
  { K_OBJECT, "object { id = 'x', holds = { thing = 3 } }", "holds is a list and has no place for 'thing'" },
  { K_OBJECT, "object { id = 'x', holds = { 'thing', thing = 3 } }", "holds is a list and has no place for 'thing'" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', number = 3 } } }", "holds has a thing with 'number', but besides its values only count can be there" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', ['a b'] = 3 } } }", "holds has a thing with 'something else'" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', {}, 3 } } }", "holds " },
  { K_COMMAND, "command { aliases = { xx = true } } function cmd_x() end", "aliases is a list and has no place for 'xx'" },
  { K_COMMAND, "command { aliases = { 'xx', yy = 'zz' } } function cmd_x() end", "aliases is a list and has no place for 'yy'" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.', a = '.' } }", "rows is a list and has no place for 'a'" },
  { K_MAP, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', thing = 3 } }, rows = { '.' } }", "has no place for 'thing'" },
#define HERE "origin = { x = 0, y = 0 }"
  { K_MAP, "local l = { ['.'] = 'floor' } for i = 1, 255 do l[utf8.char(255 + i)] = 'floor' end map { " HERE ", legend = l, rows = { '.' } }", "" },
  { K_MAP, "local l = { ['.'] = 'floor' } for i = 1, 256 do l[utf8.char(255 + i)] = 'floor' end map { " HERE ", legend = l, rows = { '.' } }", "more than 256 symbols" },
  { K_MAP, "local l = { 'floor' } for i = 2, 32 do l[i] = 'thing' end map { " HERE ", legend = { ['.'] = l }, rows = { '.' } }", "" },
  { K_MAP, "local l = { 'floor' } for i = 2, 33 do l[i] = 'thing' end map { " HERE ", legend = { ['.'] = l }, rows = { '.' } }", "needs a terrain and at most 31 things on it" },
  { K_MAP, "map { " HERE ", legend = { ['.'] = {} }, rows = { '.' } }", "needs a terrain" },
  { K_MAP, "map { " HERE ", legend = { [' '] = 'floor' }, rows = { '.' } }", "one character, and not a space" },
  { K_MAP, "map { " HERE ", legend = { ['..'] = 'floor' }, rows = { '.' } }", "one character, and not a space" },
  { K_MAP, "map { " HERE ", legend = { ['\\xff'] = 'floor' }, rows = { '.' } }", "one character, and not a space" },
  { K_MAP, "map { " HERE ", legend = { [1] = 'floor' }, rows = { '.' } }", "one character, and not a space" },
  { K_MAP, "map { " HERE ", legend = { ['.'] = 'floor' }, rows = {} }", "a map needs 1 to 4096 rows" },
  { K_MAP, "local r = {} for i = 1, 4097 do r[i] = '.' end map { " HERE ", legend = { ['.'] = 'floor' }, rows = r }", "a map needs 1 to 4096 rows" },
  { K_MAP, "local r = {} for i = 1, 4096 do r[i] = (' '):rep(1025) end map { " HERE ", legend = { ['.'] = 'floor' }, rows = r }", "at most 4194304 bytes of rows" },
  { K_MAP, "map { origin = { x = 8388608, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.' } }", "origin is outside the world" },
  { K_MAP, "map { origin = { x = 0, y = 0, z = -8193 }, legend = { ['.'] = 'floor' }, rows = { '.' } }", "origin is outside the world" },
  { K_MAP, "map { origin = { x = 8388607, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '..' } }", "row 1, column 2: the map goes over the edge of the world" },
  { K_MAP, "map { " HERE ", region = ('x'):rep(65), legend = { ['.'] = 'floor' }, rows = { '.' } }", "region must be the name of an object" },
  { K_OBJECT, "object { id = 'x', tags = { 'item', 'item' } }", "" },
  { K_OBJECT, "object { id = 'x', max_copies = 0 }", "above 0" },
  { K_OBJECT, "object { id = 'x', max_copies = 1.0 }", "above 0" },
  { K_OBJECT, "object { id = 'x', max_copies = 1 }", "" },
  { K_OBJECT, "object { id = 'x', max_copies = '1' }", "above 0" },
  { K_OBJECT, "object { id = 'x', carries = {}, holds = {} }", "not both" },
  { K_OBJECT, "object { id = 'x', holds = { 'x' } }", "holds itself" },
  { K_OBJECT, "object { id = 'x', holds = { 'nosuch' } }", "there is no object 'nosuch'" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', count = 0 } } }", "holds has a count that is not a whole number from 1 to 1000000" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', count = 1000001 } } }", "holds has a count that is not" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', 5 } } }", "holds has a wrong value: they must be in a table" },
  { K_OBJECT, "object { id = 'x', holds = { 'thing', 5 } }", "must be a list such as" },
  { K_OBJECT, "object { id = 'x', holds = { { 'thing', { print = print } } } }", "holds has a wrong value: a function cannot be stored" },
  { K_OBJECT, "object { id = 'x', tags = { 'a\\nb' } }", "'a\\x0ab' is not a good tag" },
  { K_OBJECT, "object { id = 'x', name = 5 }", "name must be text" },
  { K_OBJECT, "object { id = 'x', glyph = 'ab' }", "glyph must be one character" },
  { K_OBJECT, "object { id = 'x', glyph = '' }", "glyph must be one character" },
  { K_OBJECT, "object { id = 'x', glyph_wide = '\xe4\xb8\xad' }", "" },
  { K_OBJECT, "object { id = 'x', glyph = '\xe4\xb8\xad' }", "glyph must be one character" },
  { K_OBJECT, "object { id = 'x', color = 'octarine' }", "color must be a color" },
  { K_OBJECT, "object { id = 'x', color = 'bold red' }", "" },
  { K_OBJECT, "object { id = 'x', blocks_move = 'yes' }", "blocks_move must be true or false" },
  { K_OBJECT, "object { id = 'x', count = 5 }", "'count' already means something" },
  { K_OBJECT, "object { id = 'x', f = function() end }", "cannot be stored" },
  { K_OBJECT, "object { id = 'x', any = { { { { 5 } } } } }", "" },
  { K_OBJECT, "object { id = 'x', any = world }", "cannot be stored" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a' }", "listen needs a handler" },
  { K_OBJECT, "object { id = 'x' } listen { handler = 'h' }", "listen needs an activity" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', handler = 'h' }", "must define function h" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', handler = 'h' } local function h() end", "must define function h" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', handler = 'tostring' }", "must define function tostring" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', handler = 'h', when = 5 } function h() end", "listen has no 'when'" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', scope = 21, handler = 'h' } function h() end", "scope must be" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', scope = 20, handler = 'h' } function h() end", "" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', scope = 0, handler = 'h' } function h() end", "" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', scope = 'far', handler = 'h' } function h() end", "scope must be self, here, reach or a number of locations, not 'far'" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'a', actor = 'rat', handler = 'h' } function h() end", "actor must be any, pc or npc, not 'rat'" },
  { K_OBJECT, "object { id = 'x' } listen { activity = 'A b', handler = 'h' } function h() end", "not a good name for an activity" },
  { K_OBJECT, "listen { activity = 'a', handler = 'h' } object { id = 'x' } function h() end", "" },
  { K_OBJECT, "listen { activity = 'a', handler = 'h' } function h() end", "must describe an object" },
  { K_OBJECT, "object { id = 'x' } for i = 1, 65 do listen { activity = 'a' .. i, handler = 'h' } end function h() end", "too many listeners" },
  { K_OBJECT, "object { id = 'x' } for i = 1, 64 do listen { activity = 'a' .. i, handler = 'h' } end function h() end", "" },
  { K_OBJECT, "local t = {} for i = 1, 65 do t[i] = 't' .. i end object { id = 'x', tags = t }", "64" },
  { K_OBJECT, "local t = {} for i = 1, 62 do t[i] = 't' .. i end object { id = 'x', tags = t }", "" },
  { K_OBJECT, "local t = {} for i = 1, 63 do t[i] = 't' .. i end object { id = 'x', tags = t }", "64" },
  { K_OBJECT, "command { } object { id = 'x' }", "command can only be used while a file of that kind loads" },
  { K_OBJECT, "map { } object { id = 'x' }", "map can only be used while a file of that kind loads" },
  { K_OBJECT, "object { id = 'x' } world.data('x').a = 1", "attempt to call" },
  { K_OBJECT, "object { id = 'x' } wait(1)", "nothing can wait here" },
  { K_COMMAND, "", "must define function cmd_x" },
  { K_COMMAND, "function cmd_y() end", "must define function cmd_x" },
  { K_COMMAND, "local function cmd_x() end", "must define function cmd_x" },
  { K_COMMAND, "cmd_x = 5", "must define function cmd_x" },
  { K_COMMAND, "function cmd_x() ", "'end' expected" },
  { K_COMMAND, "function cmd_x() goto away end", "no visible label" },
  { K_COMMAND, "command {} command {} function cmd_x() end", "only one command" },
  { K_COMMAND, "command { level = 1.5 } function cmd_x() end", "level must be a whole number" },
  { K_COMMAND, "command { level = '5' } function cmd_x() end", "level must be a whole number" },
  { K_COMMAND, "command { alias = 'xx' } function cmd_x() end", "command has no 'alias'" },
  { K_COMMAND, "command { aliases = 'xx' } function cmd_x() end", "aliases must be a list of words, not 'xx'" },
  { K_COMMAND, "command { aliases = { 5 } } function cmd_x() end", "aliases must be a list of words" },
  { K_COMMAND, "command { aliases = { '' } } function cmd_x() end", "'' cannot be an alias" },
  { K_COMMAND, "command { aliases = { '@stop' } } function cmd_x() end", "'@stop' cannot be an alias" },
  { K_COMMAND, "command { aliases = { 'two words' } } function cmd_x() end", "'two words' cannot be an alias" },
  { K_COMMAND, "command { aliases = { 'Big' } } function cmd_x() end", "'Big' cannot be an alias" },
  { K_COMMAND, "command { aliases = { 'go' } } function cmd_x() end", "" },
  { K_COMMAND, "command { aliases = { 'x' } } function cmd_x() end", "" },
  { K_COMMAND, "command { aliases = { 'y', 'y' } } function cmd_x() end", "" },
  { K_COMMAND, "command { aliases = { \"'\", '?' } } function cmd_x() end", "" },
  { K_COMMAND, "local t = {} for i = 1, 32 do t[i] = 'w' .. i end command { aliases = t } function cmd_x() end", "" },
  { K_COMMAND, "local t = {} for i = 1, 33 do t[i] = 'w' .. i end command { aliases = t } function cmd_x() end", "at most 32 aliases" },
  { K_COMMAND, "command { aliases = { ('w'):rep(32) } } function cmd_x() end", "" },
  { K_COMMAND, "command { aliases = { ('w'):rep(33) } } function cmd_x() end", "cannot be an alias" },
  { K_COMMAND, "object { id = 'x' } function cmd_x() end", "object can only be used" },
  { K_COMMAND, "listen { activity = 'a', handler = 'cmd_x' } function cmd_x() end", "listen can only be used" },
  { K_COMMAND, "cmd_x = setmetatable({}, { __call = function() end })", "must define function cmd_x" },
  { K_LIB, "", "" },
  { K_LIB, "return 5", "" },
  { K_LIB, "return { name = function() return 'new' end }", "" },
  { K_LIB, "use('lib/x')", "use each other" },
  { K_LIB, "use('lib/nosuch')", "lib/nosuch.lua: there is no such file" },
  { K_LIB, "use('objects/thing')", "use needs a path such as" },
  { K_LIB, "use('lib/../objects/thing')", "is not a good path" },
  { K_LIB, "use('lib/')", "use needs a path such as" },
  { K_LIB, "use()", "string expected" },
  { K_LIB, "use('lib/evil').cycle = 5", "a shared library is read-only" },
  { K_LIB, "string.x = 5", "read-only" },
  { K_LIB, "math = 5", "" },
  { K_LIB, "local s = 'x' s.y = 5", "attempt to index" },
  { K_LIB, "nosuch()", "attempt to call a nil value (global 'nosuch')" },
  { K_LIB, "local function f() return f() + 1 end f()", "stack overflow" },
  { K_LIB, "local function f() return f() end f()", "stopped" },
  { K_LIB, "local function f() f() end local ok, e = pcall(f) if ok or not e:find('x.lua:1: stack overflow') then error(e) end", "" },
  { K_LIB, "while true do end", "stopped" },
  { K_LIB, "pcall(function() while true do end end) while true do end", "stopped" },
  { K_LIB, "local t = {} while true do t[#t + 1] = ('x'):rep(100000) .. #t end", "lib/x.lua" },
  { K_LIB, "local s = 'x' while true do s = s .. s end", "lib/x.lua" },
  { K_LIB, "('x'):rep(1 << 40)", "resulting string too large" },
  { K_LIB, "error()", "(the error is nil, not text)" },
  { K_LIB, "error('plain', 0)", "plain" },
  { K_LIB, "error({ code = 5 })", "(the error is a table, not text)" },
  { K_LIB, "\x1bLua", "attempt to load a binary chunk" },
  { K_LIB, "\xef\xbb\xbfx = 5", "" },
  { K_LIB, "#!/bin/lua\nx = 5", "unexpected symbol" },
  { K_LIB, "x = 'never closed", "unfinished string" },
  { K_LIB, "x = [[never closed", "unfinished long string" },
  { K_LIB, "--[[ never closed", "unfinished long comment" },
  { K_LIB, "x = '\\q'", "invalid escape" },
  { K_LIB, "x = 0x", "malformed number" },
  { K_LIB, "break", "break outside loop" },
  { K_LIB, "goto a do ::a:: end", "no visible label" },
  { K_LIB, "local x <const> = 5 x = 6", "attempt to assign to const variable" },
  { K_LIB, "local x <close> = 5", "non-closable value" },
  { K_LIB, "\xff\xfe", "unexpected symbol" },
  { K_CHARGEN, "", "must define function chargen" },
  { K_CHARGEN, "function chargen() end version = 0", "" },
  { K_CHARGEN, "function chargen() end version = -1", "version must be a whole number" },
  { K_CHARGEN, "function chargen() end version = 1000000001", "version must be a whole number" },
  { K_CHARGEN, "function chargen() end version = 1000000000", "" },
  { K_CHARGEN, "function chargen() end migrate = 5", "must define function migrate" },
  { K_CHARGEN, "function migrate() end", "must define function chargen" },
  { K_PROMPT, "", "must define function prompt" },
  { K_PROMPT, "prompt = '> '", "must define function prompt" },
  { K_PROMPT, "return '> '", "must define function prompt" },
  { K_PROMPT, "function prompt() return end", "" }
};

static void t_texts(void)
{
  stage g;
  int kind = texts[test_row()].kind;
  files_open(&g);
  if (strstr(texts[test_row()].text, "stack overflow") || (texts[test_row()].why && strstr(texts[test_row()].why, "stack overflow"))) g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;    /* the stack is full first, on slow machines too */
  if (kind == K_PROMPT) stage_file(&g, "prompt.lua", kinds[K_PROMPT].good);
  put_back(&g, kind);
  try_file(&g, kind, texts[test_row()].text, texts[test_row()].why);
  put_back(&g, kind);
  stage_close(&g);
}

/* Good files cut off anywhere, or with one byte wrong. */
static const char long_object[] =
  "object { id = 'x', name = 'old x', tags = { 'item', 'small' }, max_copies = 90, glyph = '*', color = 'bold red',\n"
  "  holds = { { 'thing', { value = 5 }, count = 2 }, 'bag' }, damage = { low = 1, high = 6.5 } }\n"
  "listen { activity = 'poke', scope = 'here', actor = 'pc', handler = 'on_poke' }\n"
  "local n <const> = 0x10 --[[ a comment ]]\n"
  "function on_poke(self, event) for i = 1, n do self.poked = (self.poked or 0) + i end return self.name .. [[ok]] end\n";
#define CUTS 24

static void t_broken(void)
{
  stage g;
  char text[sizeof long_object];
  size_t i, n = sizeof long_object - 1;
  int way = (int)(test_row() % 3);
  files_open(&g);
  put_back(&g, K_OBJECT);
  try_file(&g, K_OBJECT, long_object, "");
  for (i = test_row() / 3; i < n; i += CUTS) {
    memcpy(text, long_object, sizeof text);
    if (way == 0) text[i] = 0;
    else if (way == 1) text[i] = (char)(1 + test_below(255));
    else memmove(text + i, text + i + 1, n - i);
    put_back(&g, K_OBJECT);
    try_file(&g, K_OBJECT, text, NULL);
  }
  put_back(&g, K_OBJECT);
  stage_close(&g);
}

/* What chargen returns, with a hostile value in every place. A character is made
 * whole or not at all, and one that is made can play and come back. */
#define MADE(name, start, more) "return { name = " name ", start = " start ", " more " }"
#define HERE_0 "{ x = 0, y = 0, z = 0 }"
static const char *const made_of[] = {
  "return v", "return nil, v", MADE("v", HERE_0, "carries = {}"), MADE("name", "v", "carries = {}"), MADE("name", "{ x = v, y = 0, z = 0 }", "carries = {}"), MADE("name", "{ x = 0, y = v }", "carries = {}"),
  MADE("name", "{ x = 0, y = 0, z = v }", "carries = {}"), MADE("name", HERE_0, "version = v"), MADE("name", HERE_0, "carries = v"), MADE("name", HERE_0, "carries = { v }"), MADE("name", HERE_0, "carries = { { v } }"),
  MADE("name", HERE_0, "carries = { { 'coin', v } }"), MADE("name", HERE_0, "carries = { { 'coin', { value = v } } }"), MADE("name", HERE_0, "carries = { { 'coin', { deep = { v, { v } } } } }"),
  MADE("name", HERE_0, "carries = { { 'coin', count = v } }"), MADE("name", HERE_0, "carries = { { 'bag', count = v } }"), "local t = { name = name, start = " HERE_0 " } t[v] = 1 return t",
  "local t = { name = name, start = " HERE_0 ", carries = { { 'coin', {} } } } t.carries[1][2][v] = 1 return t", "error(v)", "s:tell(v) s:ask(v) " MADE("name", HERE_0, "carries = {}"), "setmetatable(_ENV, v) return x",
  "return setmetatable({}, { __index = function(_, k) if k == 'name' then return name end return v end })", "s:ask_name(v) " MADE("name", HERE_0, "carries = {}"), "s.x = v s[v] = 1 return s"
};

/* From the menu. 1 when somebody is playing now. */
static int new_character(game *g, client *c, unsigned made)
{
  char line[20];
  int i;
  (void)sprintf(line, "%u\r\n", made + 1);
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  for (i = 1; i < 3000; i++) {
    client_read(c);
    if (!client_saw(c, "Choose 1-") && !client_saw(c, "Here you are.")) {
      if (i % 100 == 0) { char name[20]; (void)sprintf(name, "Nobody%c\r\n", 'a' + i / 100); client_send(c, name, strlen(name)); }         /* it asks something */
      server_round(g->v, 2);
      continue;
    }
    if (client_saw(c, "Here you are.")) return 1;
    CHECK(client_saw(c, "No character was made.") || client_saw(c, "Your character could not be made.") || client_saw(c, "That name has just been taken."));
    return 0;
  }
  fprintf(stderr, "  seen: %.*s\n", (int)c->in.len, c->in.data);
  CHECK(0);
  return 0;
}

static void t_made_of(void)
{
  const size_t place = test_row() / ARRAY_LEN(values), group = test_row() % ARRAY_LEN(values);
  static char text[8000];
  size_t n, i;
  unsigned made = 0;
  game g;
  client c;
  bag_content(&g);
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 20;
  for (i = n = 0; evil[i]; i++) n += (size_t)sprintf(text + n, "%s\n", evil[i]);
  write_file(&g, "lib/evil.lua", text);
  n = (size_t)sprintf(text, "local evil, tries = use('lib/evil'), 0\nlocal all = {");
  for (i = 0; i < GROUP; i++) n += (size_t)sprintf(text + n, " function() return %s end,", values[group][i]);
  n += (size_t)sprintf(text + n, " }\nfunction chargen(s)\n  tries = tries + 1\n  local name = 'Evi' .. ('abcdefgh'):sub(tries, tries)\n"
                       "  if tries > %d then " MADE("name", HERE_0, "carries = { { 'coin', count = 3 }, 'bag', { 'purse', { value = 1 } } }") " end\n"
                       "  local v = all[tries]()\n  %s\nend", GROUP, made_of[place]);
  write_file(&g, "chargen.lua", text);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  for (i = 0; i <= GROUP; i++) {
    if (new_character(&g, &c, made)) {
      made++;
      if (i == GROUP) expect(&g, &c, "count", "coins 3 purse 1 bag 7.");
      expect(&g, &c, "quit", "Choose 1-");
    } else CHECK(i < GROUP);
    CHECK(!client_saw(&c, "(null)"));
  }
  settle(&g);
  CHECK_U(count_rows(&g, "characters"), made);
  client_close(&c);
  game_close(&g);
  CHECK_OK(game_open(&g));                                 /* and all of them come back */
  sign_in(&g, &c, "anna");
  for (i = 0; i < made; i++) {
    char line[20];
    (void)sprintf(line, "%u", (unsigned)i + 1);
    expect(&g, &c, line, "Here you are.");
    expect(&g, &c, "quit", "Choose 1-");
  }
  client_close(&c);
  game_close(&g);
}

/* The same with the answer that must come: "" for a character, a reason for the
 * script log, or with ! what the player is told. */
static const char *const made_how[][2] = {
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 } }", "" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = {} }", "" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = nil, version = nil }", "" },
  { "return { name = 'Eva', start = { x = 0, y = 0 } }", "" },
  { "return { name = 'EVA', start = { x = 0, y = 0, z = 0 } }", "" },
  { "return { name = 'eva', start = { x = 0, y = 0, z = 0 } }", "" },
  { "return { name = 'Ev', start = { x = 0, y = 0, z = 0 } }", "'Ev' cannot be the name of a character" },
  { "return { name = ('e'):rep(16), start = { x = 0, y = 0, z = 0 } }", "" },
  { "return { name = ('e'):rep(17), start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = '', start = { x = 0, y = 0, z = 0 } }", "'' cannot be the name of a character" },
  { "return { name = 'Eva ', start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = 'Eva\\n', start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = 'Eva\\0', start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = 'Eva1', start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = '\\u{415}va', start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = 'here', start = { x = 0, y = 0, z = 0 } }", "'here' cannot be the name of a character" },
  { "return { name = 'NEW', start = { x = 0, y = 0, z = 0 } }", "'NEW' cannot be the name of a character" },
  { "return { name = 'all', start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = 'none', start = { x = 0, y = 0, z = 0 } }", "cannot be the name of a character" },
  { "return { name = 12345, start = { x = 0, y = 0, z = 0 } }", "chargen must return a name" },
  { "return { start = { x = 0, y = 0, z = 0 } }", "chargen must return a name" },
  { "return {}", "chargen must return a name" },
  { "return", "chargen must return a table" },
  { "return 'Eva'", "chargen must return a table" },
  { "return 'Eva', { name = 'Eva', start = { x = 0, y = 0, z = 0 } }", "chargen must return a table" },
  { "return s", "chargen must return a table" },
  { "return { name = 'Bob', start = { x = 0, y = 0, z = 0 } }", "!taken" },
  { "return { name = 'BOB', start = { x = 0, y = 0, z = 0 } }", "!taken" },
  { "return { name = 'Eva' }", "chargen must return start" },
  { "return { name = 'Eva', start = 'here' }", "chargen must return start" },
  { "return { name = 'Eva', start = world.location(0, 0, 0) }", "chargen must return start" },
  { "return { name = 'Eva', start = {} }", "start.x must be a whole number" },
  { "return { name = 'Eva', start = { x = 0 } }", "start.y must be a whole number" },
  { "return { name = 'Eva', start = { 0, 0, 0 } }", "start.x must be a whole number" },
  { "return { name = 'Eva', start = { x = 0.5, y = 0 } }", "start.x must be a whole number" },
  { "return { name = 'Eva', start = { x = 0.0, y = 0 } }", "start.x must be a whole number" },
  { "return { name = 'Eva', start = { x = '0', y = 0 } }", "start.x must be a whole number" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = false } }", "start.z must be a whole number" },
  { "return { name = 'Eva', start = { x = 8388607, y = -8388608, z = 8191 } }", "" },
  { "return { name = 'Eva', start = { x = -8388608, y = 8388607, z = -8192 } }", "" },
  { "return { name = 'Eva', start = { x = 8388608, y = 0 } }", "start is outside the world" },
  { "return { name = 'Eva', start = { x = -8388609, y = 0 } }", "start is outside the world" },
  { "return { name = 'Eva', start = { x = 0, y = 8388608 } }", "start is outside the world" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 8192 } }", "start is outside the world" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = -8193 } }", "start is outside the world" },
  { "return { name = 'Eva', start = { x = math.maxinteger, y = 0 } }", "start is outside the world" },
  { "return { name = 'Eva', start = { x = 1 << 32, y = 0 } }", "start is outside the world" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, version = 0 }", "" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, version = 1000000000 }", "" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, version = 1000000001 }", "version must be a whole number" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, version = -1 }", "version must be a whole number" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, version = 1.5 }", "version must be a whole number" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, version = '1' }", "version must be a whole number" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, version = false }", "version must be a whole number" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, level = 100 }", "'level'" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, 'coin' }", "what chargen returns" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, owner = 'bob', carries = {} }", "'owner'" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = 'coin' }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { 'nosuch' } }", "carries names an object that does not exist: 'nosuch'" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { 'coin', { 'nosuch' } } }", "does not exist: 'nosuch'" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { 'COIN' } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', count = 0 } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', count = -1 } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', count = 1.5 } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', count = '3' } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', number = 3 } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', { id = 5 } } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', { f = print } } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', { f = 0/0 } } } }", "carries " },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', { t = ('x'):rep(4000) } } } }", "" },
  { "return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', { t = ('x'):rep(5000) } } } }", "carries " },
  { "local t = {} for i = 1, 32 do t['k' .. i] = i end return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', t } } }", "" },
  { "local t = {} for i = 1, 33 do t['k' .. i] = i end return { name = 'Eva', start = { x = 0, y = 0, z = 0 }, carries = { { 'coin', t } } }", "carries has a wrong value" },
  { "error('no')", "no" },
  { "error()", "" },
  { "local x = nil + 1", "attempt to perform arithmetic" },
  { "while true do end", "chargen" },
  { "local function f() return f() + 1 end return f()", "stack overflow" },
  { "s:ask() return nil", "bad argument #1 to 'ask'" },
  { "world.location(0, 0, 0):create('coin') return { name = 'Eva', start = { x = 0, y = 0, z = 0 } }", "" },
  { "world.location(0, 0, 0):create('coin', {}, 5) error('gone again')", "gone again" },
  { "wait(1) return { name = 'Eva', start = { x = 0, y = 0, z = 0 } }", "" },
  { "s:leave_game() return { name = 'Eva', start = { x = 0, y = 0, z = 0 } }", "leave_game" }
};

/* A thing whose script is gone still lies in somebody's bag, but nobody new gets one. */
static void t_made_ghost(void)
{
  game g;
  client a, b;
  buffer log;
  bag_content(&g);
  write_file(&g, "objects/ghost.lua", "object { id = 'ghost', name = 'ghost' }");
  write_file(&g, "chargen.lua", "function chargen(s) return { name = s:ask('Your name? '), start = { x = 0, y = 0, z = 0 }, carries = { 'ghost' } } end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  enter_new(&g, &a, "Anna");
  client_close(&a);
  game_close(&g);
  CHECK_OK(file_remove(test_path("content/objects/ghost.lua")));
  CHECK_OK(game_open(&g));
  sign_in(&g, &a, "anna");
  expect(&g, &a, "1", "Here you are.");
  sign_up(&g, &b, "bob");
  expect(&g, &b, "1", "Your name? ");
  expect(&g, &b, "Bob", "Choose 1-");
  buf_init(&log, MEM_GENERAL, 0);
  log_recent(LOG_SCRIPT, 3, "carries names an object that does not exist: 'ghost'", 52, &log);
  CHECK(log.len > 0);
  buf_free(&log);
  settle(&g);
  CHECK_U(count_rows(&g, "characters"), 1);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

static void t_made_how(void)
{
  const char *what = made_how[test_row()][0], *want = made_how[test_row()][1];
  char text[600];
  game g;
  client c;
  buffer b;
  int plays;
  uint64_t coins;
  bag_content(&g);
  CHECK_OK(game_open(&g));                                 /* a character named Bob is there already */
  sign_up(&g, &c, "bob");
  enter_new(&g, &c, "Bob");
  expect(&g, &c, "quit", "Choose 1-");
  client_close(&c);
  game_close(&g);
  (void)sprintf(text, "function chargen(s) %s end", what);
  write_file(&g, "chargen.lua", text);
  CHECK_OK(game_open(&g));
  coins = total_of(&g, "coin");
  sign_up(&g, &c, "anna");
  plays = new_character(&g, &c, 0);
  if (plays != !*want) { fprintf(stderr, "  %s: %s\n", what, plays ? "it is accepted" : "it is refused"); CHECK(plays || strcmp(what, "error()") == 0); }
  buf_init(&b, MEM_GENERAL, 0);
  if (*want == '!') { if (!client_saw(&c, want[1] == 't' ? "That name has just been taken." : "Your character could not be made.")) { fprintf(stderr, "  seen: %.*s\n", (int)c.in.len, c.in.data); CHECK(0); } }
  else if (*want) {
    log_recent(LOG_SCRIPT, 3, want, strlen(want), &b);
    if (!b.len) {
      log_recent(LOG_SCRIPT, 3, "", 0, &b);
      fprintf(stderr, "  %s\n  want: %s\n  log: %.*s\n", what, want, (int)b.len, b.data ? b.data : "");
      CHECK(0);
    }
    CHECK_U(total_of(&g, "coin"), coins);
  }
  buf_free(&b);
  if (plays) expect(&g, &c, "quit", "Choose 1-");
  settle(&g);
  CHECK_U(count_rows(&g, "characters"), 1 + (unsigned)plays);
  client_close(&c);
  game_close(&g);
}

const test_case suite_files[] = {
  { "made_how", t_made_how, T_ROWS(ARRAY_LEN(made_how)) },
  { "made_ghost", t_made_ghost, T_PLAIN },
  { "made_of", t_made_of, T_ROWS(ARRAY_LEN(made_of) * ARRAY_LEN(values)) },
  { "values", t_values, T_ROWS(ARRAY_LEN(holes) * ARRAY_LEN(values)) },
  { "texts", t_texts, T_ROWS(ARRAY_LEN(texts)) },
  { "broken", t_broken, T_ROWS(CUTS * 3) },
  { NULL, NULL, 0 }
};
