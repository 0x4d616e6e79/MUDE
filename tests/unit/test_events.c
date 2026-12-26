/* SPDX-License-Identifier: GPL-2.0-only */
/* What listeners hear and what they can do about it, as scripts see it
 * (DESIGN.md, section 6). */
#include "stage.h"

/* heard: what an ear listens to, as activity:scope:actor:tag, separated by
 * spaces. body: its handler. code: a command. want: what Alice sees. */
typedef struct row { const char *heard, *body, *code, *want; } row;

#define ALL "say(event.activity, event.is_request, event.cancelled, event.distance, event.key, event.old, event.new, event.late, event.data)"
#define WHO "say(event.activity, event.actor == pc, event.subject == self, event.origin == here, event.subject)"

static const row rows[] = {
  /* Requests */
  { "poke", ALL, "here:create('ear') pc:act('poke')", "poke true false 0 nil nil nil 0.0 nil" },
  { "poke", ALL, "here:create('ear') pc:act{ action = 'poke', data = { a = { 1, 'x' } } }", "poke true false 0 nil nil nil 0.0 table" },
  { "poke", "say(event.data.a[2], event.data.b)", "here:create('ear') pc:act{ action = 'poke', data = { a = { 1, 'x' } } }", "x nil" },
  { "poke", "say(event.data == bob, event.data.name)", "here:create('ear') pc:act{ action = 'poke', data = bob }", "true Bob" },
  { "poke", "say(event.data == self, event.data.object)", "local e = here:create('ear') pc:act{ action = 'poke', data = e }", "true ear" },
  { "poke", "say(event.depth)", "here:create('ear') pc:act('poke')", "1" },
  { "poke", "say('heard')", "here:create('ear') show(pc:act('poke'))", "heard\ntrue" },
  { "poke", "say('heard')", "show(pc:act('poke'))", "true" },
  { "poke", "event:cancel() say(event.cancelled)", "here:create('ear') show(pc:act('poke'))", "true\nfalse" },
  { "poke", "event:cancel() event:cancel()", "here:create('ear') show(pc:act('poke'))", "false" },
  { "poke", "say(event.cancelled) event:cancel()", "here:create('ear') here:create('ear', { value = 2 }) show(pc:act('poke'))", "false\ntrue\nfalse" },
  { "poke", "error('broken lock')", "here:create('ear') show(pc:act('poke'))", "false" },
  { "poke", "self.x = 5 error('broken lock')", "local e = here:create('ear') pc:act('poke') show(e.x)", "nil" },
  { "poke", "self.x = 5 event:cancel()", "local e = here:create('ear') pc:act('poke') show(e.x)", "5" },
  { "poke", "if self.x then error('one is broken') end say('fine')", "here:create('ear', { x = 1 }) here:create('ear') show(pc:act('poke'))", "fine\nfalse" },
  { "poke", WHO, "here:create('ear') pc:act('poke')", "poke true false true nil" },
  { "poke", WHO, "pc:act{ action = 'poke', target = here:create('ear') }", "poke true true true ear #1002" },
  { "poke", "say(event.subject == bob, event.subject.name)", "bob:create('ear') pc:act{ action = 'poke', target = bob }", "true Bob" },
  { "poke", "say(event.distance)", "world.location(3, 0):create('ear') pc:act('poke', { distance = 5 })", "3" },
  { "poke", "say(event.distance)", "world.location(3, 0):create('ear') pc:act('poke', { distance = 3 })", "3" },
  { "poke", "say(event.distance)", "world.location(3, 0):create('ear') pc:act('poke', { distance = 2 }) show('none')", "none" },
  { "poke", "say(event.distance)", "world.location(1, 1):create('ear') pc:act('poke', { distance = 1 })", "1" },
  { "poke", "say(self.value)", "world.location(2, 0):create('ear', { value = 'far' }) here:create('ear', { value = 'near' }) world.location(-1, 0):create('ear', { value = 'next' }) pc:act('poke', { distance = 9 })", "near\nnext\nfar" },
  { "poke", "say(self.value)", "for i = 1, 4 do here:create('ear', { value = i }) end pc:act('poke')", "1\n2\n3\n4" },
  { "poke", "say(self.value)", "for x = -2, 2 do world.location(x, 0):create('ear', { value = x }) end pc:act('poke', { distance = 2, direction = 'east' })", "1\n2" },
  { "poke", "say(self.value)", "for x = -2, 2 do world.location(x, 0):create('ear', { value = x }) end pc:act('poke', { distance = 1, direction = 'west' })", "-1" },
  { "poke", "say(self.value)", "for _, d in ipairs{ 'up', 'down', 'north' } do here:neighbor(d):create('ear', { value = d }) end pc:act('poke', { distance = 1, direction = 'up' })", "up" },
  { "poke", "say(self.value)", "world.location(1, 0):set_terrain('floor', { blocks_actions = true }) for x = 0, 2 do world.location(x, 0):create('ear', { value = x }) end pc:act('poke', { distance = 9 })", "0\n1" },
  { "poke", "say('heard')", "here:create('ear') pc:act{ action = 'poke', filter = 'ear' } pc:act{ action = 'poke', filter = 'item' } pc:act{ action = 'poke', filter = { 'item', 'ear' } }", "heard\nheard" },
  { "poke", "say('heard')", "pc:create('ear') pc:act('poke') show('carried')", "carried" },
  { "poke", "say('heard')", "pc:create('ear') pc:act{ action = 'poke', target = pc }", "heard" },
  { "poke", "say('heard')", "here:create('ear') pc:act{ action = 'poke', target = pc } show('not me')", "not me" },
  { "poke", "say(self.value)", "for i = 1, 3 do here:create('ear', { value = i }) end pc:act{ action = 'poke', target = here:find_one{ value = 2 } }", "2" },
  { "poke", "if self.value == 1 then for r in here:each{ value = 2 } do r:delete() end end say(self.value)", "for i = 1, 3 do here:create('ear', { value = i }) end pc:act('poke')", "1\n3" },
  { "poke", "if self.value < 3 then here:create('ear', { value = self.value + 10 }) end say(self.value)", "here:create('ear', { value = 1 }) pc:act('poke') pc:act('poke')", "1\n1\n11" },
  { "poke", "self:delete() say(event.distance)", "here:create('ear') pc:act('poke') pc:act('poke') show(here:count{ object = 'ear' })", "0\n0" },
  { "poke", "keep = event", "here:create('ear') pc:act('poke')", "" },
  { "poke", "world.data.n = (world.data.n or 0) + 1 if world.data.n < 4 then say(pc:act('poke'), event.depth) end", "here:create('ear') pc:act('poke')", "true 3\ntrue 2\ntrue 1" },
  { "poke", "pc:act('poke')", "here:create('ear') pc:act('poke')", "Something went wrong with that. It has been written down for the staff." },
  { "poke", "pcall(pc.act, pc, 'poke')", "here:create('ear') pcall(pc.act, pc, 'poke') show('still here')", "Something went wrong with that. It has been written down for the staff." },
  { "poke prod", "say(event.activity)", "here:create('ear') pc:act('prod') pc:act('poke') pc:act('push')", "prod\npoke" },
  { "poke", "say('heard')", "here:create('ear', nil, 5) pc:act('poke')", "heard" },
  { "poke", "self.x = 1", "here:create('ear', nil, 5) pc:act('poke') show(here:count{ x = 1 }, here:count{ object = 'ear' })", "1 5" },
  /* Scopes and filters */
  { "poke:here", "say(self.value)", "for x = 0, 1 do world.location(x, 0):create('ear', { value = x }) end pc:act('poke', { distance = 3 })", "0" },
  { "poke:self", "say(self.value)", "here:create('ear') pc:act('poke') pc:act{ action = 'poke', target = here:create('ear', { value = 1 }) }", "1" },
  { "poke:0", "say(self.value)", "for x = 0, 3 do world.location(x, 0):create('ear', { value = x }) end pc:act('poke', { distance = 3 })", "0" },
  { "poke:2", "say(self.value)", "for x = 0, 3 do world.location(x, 0):create('ear', { value = x }) end pc:act('poke', { distance = 3 })", "0\n1\n2" },
  { "poke::pc", "say('heard')", "here:create('ear') pc:act('poke')", "heard" },
  { "poke::npc", "say('heard')", "here:create('ear') pc:act('poke') here:create('rat').contents:act('poke')", "heard" },
  { "poke::pc", "say('heard')", "here:create('ear') here:create('rat').contents:act('poke') show('quiet')", "quiet" },
  { "poke:reach:any:item", "say('heard')", "here:create('ear') pc:act('poke') pc:create('thing') pc:act('poke')", "heard" },
  { "poke:reach:any:none", "say('heard')", "here:create('ear') pc:create('thing') pc:act('poke') show('quiet')", "quiet" },
  { "poke", "say(event.actor.is_pc, event.actor.owner.object)", "here:create('ear') here:create('rat').contents:act('poke')", "false rat" },
  /* Facts that scripts emit */
  { "ring", ALL, "here:create('ear') here:emit('ring', 0, 7)", "ring false false 0 nil nil nil 0.0 7" },
  { "ring", "say('heard')", "here:create('ear') here:emit('ring') show('first')", "first\nheard" },
  { "ring", "event:cancel()", "here:create('ear') here:emit('ring') show('ok')", "ok" },
  { "ring", "local ok, why = pcall(event.cancel, event) say(ok, why)", "here:create('ear') here:emit('ring')", "false this has already happened and cannot be cancelled" },
  { "ring", "say(event.distance)", "world.location(2, 0):create('ear') here:emit('ring', 2)", "2" },
  { "ring", "say(event.distance)", "world.location(2, 0):create('ear') here:emit('ring', 1) here:emit('ring') show('quiet')", "quiet" },
  { "ring", "say(event.actor == pc, event.subject == self)", "here:create('ear'):emit('ring')", "true true" },
  { "ring", "say(event.actor == pc, event.subject == here, event.origin == here)", "here:create('ear') here:emit('ring')", "true true true" },
  { "ring", "say(event.subject == bob, event.origin == bob)", "bob:create('ear') bob:emit('ring')", "true true" },
  { "ring:self", "say('heard')", "here:create('ear') here:emit('ring') here:create('ear'):emit('ring')", "heard" },
  { "ring", "say(event.depth) if event.depth < 4 then self:emit('ring') end", "here:create('ear'):emit('ring')", "1\n2\n3\n4" },
  { "ring", "self:emit('ring')", "here:create('ear'):emit('ring')", "Something went wrong with that. It has been written down for the staff." },
  { "ring", "say(self.value) error('no')", "for i = 1, 3 do here:create('ear', { value = i }) end here:emit('ring') show('all')", "all" },
  { "ring", "if self.value == 2 then error('no') end say(self.value)", "for i = 1, 3 do here:create('ear', { value = i }) end here:emit('ring')", "1\n3" },
  { "ring", "say(event.data.x)", "here:create('ear') local t = { x = 1 } here:emit('ring', 0, t) t.x = 2", "1" },
  { "ring", "event.data.x = 5 say(event.data.x)", "here:create('ear') here:emit('ring', 0, { x = 1 })", "1" },
  { "ring", "say('heard')", "here:create('ear') pcall(function() here:emit('ring') error('too late') end) show('first')", "first\nheard" },
  { "ring", "say('heard')", "for i = 1, 3 do here:emit('ring') end here:create('ear') show('late')", "late" },
  /* Facts of the core */
  { "create", "say(event.activity, event.subject == self, event.key, event.origin == here)", "here:create('ear') show('made')", "made\ncreate true nil true" },
  { "create:here", "say(event.subject.object)", "here:create('ear') here:create('thing') world.location(1, 0):create('thing')", "ear\nthing" },
  { "create:self", "say(event.subject.object)", "here:create('ear') here:create('thing')", "ear" },
  { "create:self", "say(self.count)", "here:create('ear', nil, 3)", "1\n1\n1" },
  { "delete:here", "say(event.key, event.subject)", "here:create('ear') here:create('thing'):delete()", "thing reference #1003" },
  { "delete:self", "say('heard')", "here:create('ear'):delete() show('gone')", "gone" },
  { "enter:here", "say(event.subject.object, event.actor == pc)", "here:create('ear') pc:create('thing'):move_to(here)", "thing true" },
  { "leave:here", "say(event.subject.object, event.origin == here)", "here:create('ear') here:create('thing'):move_to(pc)", "thing true" },
  { "enter:here leave:here", "say(event.activity, event.subject == pc)", "world.location(0, 1):create('ear') pc:step('south') pc:step('south')", "enter true\nleave true" },
  { "enter:here", "say(event.subject == bob, event.actor == pc)", "here:create('ear') bob:move_to(here)", "true true" },
  { "update:self", "say(event.key, event.old, event.new)", "local e = here:create('ear') e.x = 1 e.x = 1 e.x = 2 e.x = nil", "x nil 1\nx 1 2\nx 2 nil" },
  { "update:self", "say(event.key, event.old, event.new)", "local e = here:create('ear') e.value = 5 e.value = nil", "value 1 5\nvalue 5 1" },
  { "update:here", "say(event.subject.object, event.key, event.new)", "here:create('ear') here:create('thing').value = 9", "thing value 9" },
  { "update:self", "say(event.key)", "here:create('ear'):set{ a = 1, b = 2, c = 3 }", "a\nb\nc" },
  { "update:self", "if event.new == 1 then self.x = 2 end say(event.new, self.x)", "here:create('ear').x = 1", "1 2\n2 2" },
  { "update:self", "self.x = self.x + 1", "here:create('ear', { x = 0 }).x = 1", "Something went wrong with that. It has been written down for the staff." },
  { "timer:self", "say(event.activity, event.actor, event.subject == self, event.late)", "here:create('ear'):after(0.1)", "timer nil true 0.0" },
  { "timer:here", "say(event.subject.object)", "here:create('ear') here:create('thing'):after(0.1)", "thing" },
  { "timer:self", "say('tick') self.n = (self.n or 0) + 1 if self.n < 3 then self:after(0.1) end", "here:create('ear'):after(0.1)", "tick\ntick\ntick" },
  { "timer:self", "say('heard')", "local e = here:create('ear') e:after(0.1) e:cancel_timer() show(e.timer)", "nil" },
  { "timer:self", "say(self.timer)", "local e = here:create('ear') e:after(5) e:after(0.1)", "nil" },
  { "timer:self", "error('broken')", "here:create('ear'):after(0.1) show('ok')", "ok" },
  /* Owners hear what happens inside what they own */
  { "enter:self", "say(event.subject.object, event.subject == self)", "local e = here:create('ear') pc:create('thing'):move_to(e)", "thing false" },
  { "timer:self", "say(event.subject.object, event.subject == self)", "here:create('ear').contents:create('thing'):after(0.1)", "thing false" },
  { "update:self", "say(event.subject.object, event.key)", "here:create('ear').contents:create('thing').value = 7", "thing value" },
  { "poke", "say(self.object, event.subject.object)", "pc:act{ action = 'poke', target = here:create('ear').contents:create('thing') } show('asked the thing only')", "asked the thing only" },
  { "create:self", "say(event.subject.object)", "here:create('ear').contents:create('thing')", "ear\nthing" },
  /* Handlers may do whatever a command may */
  { "ring", "wait(1)", "here:create('ear'):emit('ring') show('ok')", "ok" },
  { "ring", "start(function() wait(0.1) say('later') end) say('now')", "here:create('ear'):emit('ring')", "now\nlater" },
  { "ring", "pc:step('north') say(pc.location.y)", "here:create('ear'):emit('ring')", "-1" },
  { "ring", "self:move_to(pc) say(self.holder == pc)", "here:create('ear'):emit('ring')", "true" },
  { "ring", "self:replace('thing') say(here:count{ object = 'thing' })", "here:create('ear'):emit('ring')", "1" },
  { "ring", "event.data = 1", "here:create('ear'):emit('ring') show('ok')", "ok" },
  { "ring", "say(event.nonsense)", "here:create('ear'):emit('ring') show('ok')", "ok" }
};

static void t_heard(void)
{
  const row *r = &rows[test_row()];
  const char *p = r->heard, *seen;
  buffer file, all;
  stage g;
  buf_init(&file, MEM_GENERAL, 0);
  buf_init(&all, MEM_GENERAL, 0);
  buf_add_z(&file, "object { id = 'ear', name = 'ear', tags = { 'ear' }, value = 1");
  if (strstr(r->code, "contents:create") || strstr(r->code, "move_to(e)")) buf_add_z(&file, ", holds = {}");
  buf_add_z(&file, " }\n");
  while (*p) {
    char part[4][20];
    size_t k, n;
    memset(part, 0, sizeof part);
    for (k = 0; k < 4; k++) {
      n = strcspn(p, ": ");
      CHECK(n < 20);
      memcpy(part[k], p, n);
      p += n;
      if (*p != ':') break;
      p++;
    }
    if (*p == ' ') p++;
    buf_addf(&file, "listen { activity = '%s', handler = 'on'", part[0]);
    if (part[1][0]) buf_addf(&file, part[1][0] <= '9' ? ", scope = %s" : ", scope = '%s'", part[1]);
    if (part[2][0]) buf_addf(&file, ", actor = '%s'", part[2]);
    if (part[3][0]) buf_addf(&file, ", actor_tag = '%s'", part[3]);
    buf_add_z(&file, " }\n");
  }
#define SAY "local pc, bob = world.find_pc('Alice'), world.find_pc('Bob') local here = pc.location\n" \
  "local function say(...) local t = table.pack(...) for i = 1, t.n do t[i] = type(t[i]) == 'table' and 'table' or tostring(t[i]) end pc:tell(table.concat(t, ' ')) end\n"
  buf_addf(&file, "function on(self, event)\n" SAY "%s\nend\n", r->body);
  buf_add_c(&file, 0);
  CHECK_OK(buf_err(&file));
  stage_basic(&g);
  stage_file(&g, "objects/ear.lua", file.data);
  stage_must_load(&g);
  buf_clear(&file);
  buf_addf(&file, SAY "local show = say\nlocal ok, why = xpcall(function() %s end, function(e) return tostring(e) end)\nif not ok then pc:tell('!' .. text.escape(why)) end", r->code);
  buf_add_c(&file, 0);
  buf_add_z(&all, stage_run(&g, file.data));
  pass_time(&g, 1000);
  seen = seen_by(&g, ALICE);
  if (*seen) { if (all.len) buf_add_c(&all, '\n'); buf_add_z(&all, seen); }
  buf_add_c(&all, 0);
  CHECK_OK(buf_err(&all));
  if (strcmp(all.data, r->want) != 0) {
    fprintf(stderr, "  hears %s: %s\n  code: %s\n  seen: %s\n  want: %s\n", r->heard, r->body, r->code, all.data, r->want);
    script_said();
    CHECK(0);
  }
  buf_free(&file);
  buf_free(&all);
  stage_close(&g);
}

/* Who is charged for what happens later: the player whose command led to it.
 * tick and ring: the handlers of a clock. Then what Alice types, what Bob
 * types, and how often each of them pays after that. */
typedef struct payer { const char *tick, *ring, *alice, *bob; unsigned a, b; } payer;
#define CLOCK "here:create('clock')"
#define ALICES "world.location(0, 0):find_one{ object = 'clock' }"
static const payer payers[] = {
  { "", "", CLOCK, "", 0, 0 },
  { "", "", CLOCK ":after(0.1)", "", 1, 0 },
  { "", "", "", CLOCK ":after(0.1)", 0, 1 },
  { "", "", CLOCK ":after(0.1)", CLOCK ":after(0.1)", 1, 1 },
  { "", "", CLOCK ":after(0.1) " CLOCK ":after(0.2)", "", 2, 0 },
  { "", "", CLOCK ":after(0.1)", ALICES ":after(0.1)", 0, 1 },
  { "", "", CLOCK ":after(0.1)", ALICES ":cancel_timer()", 0, 0 },
  { "", "", CLOCK ":after(0.1)", ALICES ":delete()", 0, 0 },
  { "", "", CLOCK ":after(0.1)", ALICES ":move_to(here)", 1, 0 },
  { "", "", CLOCK ":after(0.1) error('no')", "", 0, 0 },
  { "", "self:after(0.1)", CLOCK ":emit('ring')", "", 1, 0 },
  { "", "self:after(0.1)", CLOCK " pc:act('ring')", "", 1, 0 },
  { "", "self:after(0.1)", CLOCK, ALICES ":emit('ring')", 0, 1 },
  { "", "self:after(0.1)", CLOCK, "pc:act{ action = 'ring', target = " ALICES " }", 0, 1 },
  { "", "self:after(0.1)", CLOCK " pc:act{ action = 'ring', distance = 3 }", CLOCK, 1, 0 },
  { "", "self:after(0.1)", CLOCK, CLOCK " pc:act{ action = 'ring', distance = 3 }", 0, 2 },
  { "", "self:after(0.1) error('no')", CLOCK ":emit('ring')", "", 0, 0 },
  { "", "if self.x then self:after(0.1) else self.x = 1 self:emit('ring') end", CLOCK ":emit('ring')", "", 1, 0 },
  { "if self.count_down > 0 then self.count_down = self.count_down - 1 self:after(0.1) end", "", CLOCK ":set{ count_down = 3 } " ALICES ":after(0.1)", "", 4, 0 },
  { "self:emit('ring')", "self.n = (self.n or 0) + 1 if self.n < 3 then self:after(0.1) end", CLOCK ":after(0.1)", "", 3, 0 },
  { "self:emit('ring', 2)", "if not self.n then self.n = 1 self:after(0.1) end", CLOCK, CLOCK ":after(0.1)", 0, 3 },
  { "self:emit('ring', 2)", "if not self.n then self.n = 1 self:after(0.1) end", CLOCK ":after(0.1)", CLOCK, 3, 0 },
  { "error('no')", "", CLOCK ":after(0.1)", "", 1, 0 },
  { "self:delete()", "", CLOCK ":after(0.1)", "", 1, 0 },
  { "", "", "wait(0.1)", "", 1, 0 },
  { "", "", "wait(0.1) wait(0.1)", "", 2, 0 },
  { "", "", "wait(0.1) " CLOCK ":after(0.1)", "", 2, 0 },
  { "", "start(function() wait(0.1) self:after(0.1) end)", CLOCK ":emit('ring')", "", 2, 0 },
  { "", "start(function() wait(0.1) self:after(0.1) end)", CLOCK, ALICES ":emit('ring')", 0, 2 },
  { "self:emit('ring', 3)", "start(function() if not self.n then self.n = 1 wait(0.1) self:after(0.1) end end)", CLOCK, CLOCK ":after(0.1)", 0, 11 }
};

static void t_payers(void)
{
  const payer *r = &payers[test_row()];
  char text[2000];
  stage g;
  int i;
  stage_basic(&g);
  (void)snprintf(text, sizeof text, "object { id = 'clock', name = 'clock' }\nlisten { activity = 'timer', scope = 'self', handler = 'tick' }\nlisten { activity = 'ring', handler = 'ring' }\n"
                 "function tick(self, event) %s end\nfunction ring(self, event) %s end\n", r->tick, r->ring);
  stage_file(&g, "objects/clock.lua", text);
  for (i = 0; i < 2; i++) {
    (void)snprintf(text, sizeof text, "function cmd_%s(pc, args) local here = pc.location %s end", i ? "bobs" : "alices", i ? r->bob : r->alice);
    stage_file(&g, i ? "commands/bobs.lua" : "commands/alices.lua", text);
  }
  stage_must_load(&g);
  CHECK(!strstr(type_as(&g, ALICE, "alices"), "nknown"));
  CHECK(!strstr(type_as(&g, BOB, "bobs"), "nknown"));
  g.paid[ALICE] = g.paid[BOB] = 0;
  pass_time(&g, 2000);
  if (g.paid[ALICE] != r->a || g.paid[BOB] != r->b) {
    fprintf(stderr, "  tick: %s\n  ring: %s\n  alice: %s\n  bob: %s\n  paid %u %u, want %u %u\n", r->tick, r->ring, r->alice, r->bob, g.paid[ALICE], g.paid[BOB], r->a, r->b);
    script_said();
    CHECK(0);
  }
  stage_close(&g);
}

/* Only a terminal that can do it is cleared, and never a screen reader. */
static void t_clear(void)
{
  const size_t row = test_row();
  stage g;
  const char *seen;
  stage_basic(&g);
  stage_must_load(&g);
  g.at[ALICE].tn.caps.colors = row & 1 ? 16 : 0;
  g.at[ALICE].tn.caps.reader = (uint8_t)(row >> 1);
  g.at[ALICE].caps = g.at[ALICE].tn.caps;
  seen = stage_run(&g, "local pc = world.find_pc('Alice') pc:tell('before') pc:clear() pc:tell('after')");
  CHECK(strstr(seen, "before") && strstr(seen, "after"));
  CHECK((strstr(seen, "\033[2J\033[H") != NULL) == (row == 1));
  stage_close(&g);
}

/* One object that hears the same thing three times: in the order of its file,
 * and each on its own. e is one of them. */
static const struct { const char *scopes[3], *a, *b, *c, *code, *want; } thrice[] = {
#define EVERY { "'reach'", "'reach'", "'reach'" }
#define POKE "pc:act('poke')"
  { EVERY, "say('a')", "say('b')", "say('c')", POKE, "a\nb\nc" },
  { EVERY, "say('a')", "say('b')", "say('c')", "here:create('ear') " POKE, "a\nb\nc\na\nb\nc" },
  { EVERY, "say('a', self.value)", "say('b', self.value)", "say('c', self.value)", "world.location(1, 0):create('ear', { value = 'far' }) pc:act('poke', { distance = 2 })", "a 1\nb 1\nc 1\na far\nb far\nc far" },
  { { "'self'", "'here'", "'reach'" }, "say('a')", "say('b')", "say('c')", "pc:act{ action = 'poke', target = e }", "a\nb\nc" },
  { { "'self'", "'here'", "'reach'" }, "say('a')", "say('b')", "say('c')", POKE, "b\nc" },
  { { "2", "'self'", "0" }, "say('a')", "say('b')", "say('c')", POKE, "a\nc" },
  { EVERY, "say('a')", "say('b', event.cancelled) event:cancel()", "say('c', event.cancelled)", "show(" POKE ")", "a\nb false\nc true\nfalse" },
  { EVERY, "say('a') self:delete()", "say('b')", "say('c')", "show(" POKE ", here:count{ object = 'ear' })", "a\ntrue 0" },
  { EVERY, "say('a')", "self.value = 5 say('b') error('broken')", "say('c', self.value)", "show(" POKE ")", "a\nc 1\nfalse" },
  { EVERY, "error('a')", "error('b')", "error({})", "show(" POKE ", here:count{ object = 'ear' })", "false 1" },
  { EVERY, "self.value = self.value + 1", "self.value = self.value * 10", "self.value = self.value - 3", POKE " show(e.value)", "17" },
  { EVERY, "self:move_to(world.location(5, 5))", "say('b', self.location.x)", "self:move_to(pc)", "show(" POKE ", e.container == pc)", "b 5\ntrue true" },
  { EVERY, "self:move_to(pc)", "self:replace('thing')", "say('c')", POKE " show(here:count{ object = 'ear' }, pc:count{ object = 'thing' })", "0 1" },
  { EVERY, "if event.depth < 3 then pc:act('poke') end", "say('b', event.depth)", "", POKE, "b 3\nb 2\nb 1" },
  { EVERY, "say('a')", "while true do end", "say('c')", "show(" POKE ")", "a\nc\nfalse" },
  { EVERY, "e = 1", "say(e)", "e = nil", "show(" POKE ")", "nil\nfalse" }
};

static void t_thrice(void)
{
  static const char names[] = "abc";
  const size_t row = test_row();
  const char *body[3], *seen;
  buffer file;
  stage g;
  size_t i;
  body[0] = thrice[row].a;
  body[1] = thrice[row].b;
  body[2] = thrice[row].c;
  buf_init(&file, MEM_GENERAL, 0);
  buf_add_z(&file, "object { id = 'ear', name = 'ear', tags = { 'ear' }, value = 1 }\n");
  for (i = 0; i < 3; i++) buf_addf(&file, "listen { activity = 'poke', scope = %s, handler = 'on_%c' }\n", thrice[row].scopes[i], names[i]);
  for (i = 3; i-- > 0;) buf_addf(&file, "function on_%c(self, event)\n" SAY "%s\nend\n", names[i], body[i]);     /* written the other way round */
  buf_add_c(&file, 0);
  CHECK_OK(buf_err(&file));
  stage_basic(&g);
  stage_file(&g, "objects/ear.lua", file.data);
  stage_must_load(&g);
  buf_clear(&file);
  buf_addf(&file, SAY "local show = say local e = here:create('ear') %s", thrice[row].code);
  buf_add_c(&file, 0);
  CHECK_OK(buf_err(&file));
  seen = stage_run(&g, file.data);
  if (strcmp(seen, thrice[row].want) != 0) { fprintf(stderr, "  code: %s\n  seen: %s\n  want: %s\n", thrice[row].code, seen, thrice[row].want); script_said(); CHECK(0); }
  buf_free(&file);
  stage_close(&g);
}

const test_case suite_events[] = {
  { "clear", t_clear, T_ROWS(4) },
  { "heard", t_heard, T_ROWS(ARRAY_LEN(rows)) },
  { "payers", t_payers, T_ROWS(ARRAY_LEN(payers)) },
  { "thrice", t_thrice, T_ROWS(ARRAY_LEN(thrice)) },
  { NULL, NULL, 0 }
};
