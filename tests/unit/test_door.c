/* SPDX-License-Identifier: GPL-2.0-only */
/* Everything that can be typed or sent at every question the server asks,
 * from before the account name to the middle of a script's dialog. */
#include "game.h"

#include "log.h"
#include "platform_time.h"

typedef struct bytes { const char *p; size_t n; int raw; } bytes;
#define L(lit) { lit, sizeof(lit) - 1, 0 }
#define RAW(lit) { lit, sizeof(lit) - 1, 1 }                /* without an end of the line */
#define FILL(lit, n) { lit, n, 2 }                          /* the text again and again */
#define TEN(s) s s s s s s s s s s

static const bytes lines[] = {
  L(""), L(" "), L("                                        "), L("0"), L("-1"), L("99999999999999999999"), L("1e9"), L("1 1"), L("0x1"),
  L("new"), L("NEW"), L("yes"), L("no"), L("quit"), L("."), L("@shutdown now"), L("@"), L("@@"), L("@account level eve admin"),
  L("%n%s%d%x%p"), L("'; DROP TABLE accounts; --"), L("\" OR 1=1 --"), L("../../../../etc/passwd"), L("$(reboot)"), L("NULL"), L("admin"), L("root"),
  L("{red}{bold}{reset}{{{"), L("{"), L("}"), L("{#ffffff on_#000000}x"),
  L("\033[2J\033[31mred"), L("\033]0;title\007"), L("\0330\2331;1H"), L("a\000b\000c"), L("\001\002\003\004\005\006\007\016\017\020"),
  L("abc\010\010\010\010\010\010"), L("abc\177\177\177\177\177\177"), L("\t\t\t"), L("\302\233[31m"),
  L("\303\251\303\251\303\251\303\251"), L("\346\227\245\346\234\254"), L("\377\377\377\377"), L("\200\201\202\203"), L("\340\200\200"), L("\355\240\200"), L("\364\220\200\200"),
  L(TEN("0123456789")), L(TEN(TEN("aB3 "))), FILL("xyz", 511), FILL("xyz", 512), FILL("xyz", 513), FILL("x", 1000), FILL("word ", 5000), FILL("\303\251", 512), FILL("{", 512), FILL("{red}", 510),
  RAW("\r"), RAW("\n"), RAW("\r\000"), RAW("\n\r\n\r\n\r"), RAW("\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n"),
  RAW("a\r\nb\r\nc\r\nd\r\ne\r\nf\r\ng\r\nh\r\n1\r\n2\r\n3\r\n4\r\n"), RAW("yes\r\nyes\r\nyes\r\nyes\r\n"), RAW("1\r\n1\r\n1\r\n1\r\n1\r\n"),
  RAW("\377\364\377\375\006"), RAW("\377\366\377\366\377\366"), RAW("ab\377\367\377\367\377\367\377\370\r\n"), RAW("\377"), RAW("\377\372"), RAW("\377\372\030"), RAW("\377\372\030\000x"),
  RAW("\377\372\037\000\000\000\000\377\360"), RAW("\377\372\037\377\377\377\377\377\377\377\377\377\360"), RAW("\377\372\037\000\001\000\001\377\360"),
  RAW("\377\372\030\000" TEN(TEN("LONG")) "\377\360"), RAW("\377\372\030\000\033[2J{red}%n\377\360\r\n"), RAW("\377\373\001\377\375\001\377\374\001\377\376\001"),
  RAW("\377\374\001\377\373\001\377\374\001\377\373\001\r\n"), RAW("\377\373\042\377\372\042\001\000\377\360"), RAW("\377\375\126\377\375\125\377\373\311")
};
#define LINES ARRAY_LEN(lines)

typedef struct step { const char *line, *then; } step;

/* How to get there. The last question is the one that is attacked. */
#define UP { "new", "Name for your account" }, { "eve", "New password: " }, { PASS, "again: " }, { PASS, "Choose 1-4: " }
#define IN UP, { "1", "Your name? " }, { "Eve", "Here you are." }
static const struct { const char *name; step steps[12]; int secret; } doors[] = {
  { "account name", { { NULL, NULL } }, 0 },
  { "password of nobody", { { "nobody", "Password: " } }, 1 },
  { "name for an account", { { "new", "Name for your account" } }, 0 },
  { "new password", { { "new", "Name for your account" }, { "eve", "New password: " } }, 1 },
  { "password again", { { "new", "Name for your account" }, { "eve", "New password: " }, { PASS, "again: " } }, 1 },
  { "menu", { UP }, 0 },
  { "current password", { UP, { "3", "Your password now: " } }, 1 },
  { "character name", { UP, { "1", "Your name? " } }, 0 },
  { "world", { IN }, 0 },
  { "script", { IN, { "ask", "Say: " } }, 0 },
  { "script number", { IN, { "number", "How many? " } }, 0 },
  { "script secret", { IN, { "secret", "Hidden: " } }, 1 },
  { "script choice", { IN, { "choice", "Choose 1-3: " } }, 0 },
  { "script lines", { IN, { "lines", "> " } }, 0 },
  { "pages", { IN, { "pages", "q to stop" } }, 0 },
  { "menu with a character", { IN, { "quit", "Choose 1-5: " } }, 0 },
  { "doomed character", { IN, { "quit", "Choose 1-5: " }, { "3", "Which one?" } }, 0 }
};
#define DOORS ARRAY_LEN(doors)

static void door_content(game *g)
{
  bag_content(g);
  write_file(g, "commands/ask.lua", "command {} function cmd_ask(pc) pc:tell('Heard: ' .. tostring(pc:ask('Say: ', { max = 400 }))) end");
  write_file(g, "commands/number.lua", "command {} function cmd_number(pc) pc:tell('Counted: ' .. tostring(pc:ask_number('How many? ', { min = -5, max = 5 }))) end");
  write_file(g, "commands/secret.lua", "command {} function cmd_secret(pc) pc:ask('Hidden: ', { secret = true }) pc:tell('Thanks.') end");
  write_file(g, "commands/choice.lua", "command {} function cmd_choice(pc) pc:tell('Took: ' .. tostring(pc:menu('Which?', { 'One', { '{red}Two', 2 }, 'Three' }))) end");
  write_file(g, "commands/lines.lua", "command {} function cmd_lines(pc) pc:box(pc:ask_lines('Write.', { max = 5 }), { title = 'You wrote' }) end");
  write_file(g, "commands/pages.lua", "command {} function cmd_pages(pc) pc:page(('A line of text.\\n'):rep(200)) end");
  write_file(g, "commands/say.lua", "command {} function cmd_say(pc, args) pc.location:tell(pc.name .. ' says: ' .. args.text) end");
}

static void send_bytes(client *c, const bytes *l)
{
  char text[5000];
  size_t i, n = strlen(l->p);
  if (l->raw != 2) { client_send(c, l->p, l->n); if (l->raw) return; }
  else { for (i = 0; i < l->n; i++) text[i] = l->p[i % n]; client_send(c, text, l->n); }
  client_send(c, "\r\n", 2);
}

/* What was typed must not come back as anything a terminal obeys. */
static void check_harmless(const client *c)
{
  size_t i;
  for (i = 0; i < c->in.len; i++) {
    unsigned char b = (unsigned char)c->in.data[i];
    if (b == 255) {                                        /* the server's own telnet commands */
      unsigned char v = i + 1 < c->in.len ? (unsigned char)c->in.data[i + 1] : 0;
      if (v == 250) { while (i + 1 < c->in.len && !((unsigned char)c->in.data[i] == 255 && (unsigned char)c->in.data[i + 1] == 240)) i++; i++; }
      else i += v == 249 ? 1 : 2;
      continue;
    }
    if (b == 27) {
      size_t k = i + 1;
      if (k < c->in.len && c->in.data[k] == '[') { k++; while (k < c->in.len && (c->in.data[k] == ';' || (c->in.data[k] >= '0' && c->in.data[k] <= '9'))) k++; }
      if (k >= c->in.len || c->in.data[k] != 'm') { fprintf(stderr, "  a code at %lu of %.*s\n", UL(i), (int)c->in.len, c->in.data); test_failed(__FILE__, __LINE__, "only colors"); }
      i = k;
      continue;
    }
    if ((b < 32 && b != '\r' && b != '\n') || b == 127) { fprintf(stderr, "  byte %u at %lu of %.*s\n", b, UL(i), (int)c->in.len, c->in.data); test_failed(__FILE__, __LINE__, "no control characters"); }
  }
}

static void check_logs(const bytes *l, int secret)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  log_recent(LOG_SCRIPT, 100, "ERROR", 5, &b);
  if (b.len) { fprintf(stderr, "  %.*s\n", (int)b.len, b.data); test_failed(__FILE__, __LINE__, "no script failed"); }
  log_recent(LOG_SERVER, 1000, "", 0, &b);
  buf_add_c(&b, 0);
  CHECK(!strstr(b.data, PASS));
  CHECK(!memchr(b.data, 27, b.len));
  if (secret && l->raw != 1 && strlen(l->p) >= 8 && l->p[0] > ' ' && strstr(b.data, l->p)) { fprintf(stderr, "  %s\n", l->p); test_failed(__FILE__, __LINE__, "what is typed as a password is not in the log"); }
  buf_free(&b);
}

static void walk_in(game *g, client *c, const step *steps)
{
  arrive(g, c);
  for (; steps->line; steps++) expect(g, c, steps->line, steps->then);
}

/* The server still serves: somebody new comes and plays. */
static void check_open(game *g, const char *name)
{
  client c;
  sign_up(g, &c, name);
  enter_new(g, &c, name);
  expect(g, &c, "count", "coins 3 purse 1 bag 7.");
  client_close(&c);
  rounds(g, 3);
}

static void t_lines(void)
{
  size_t door = test_row() / LINES, i;
  const bytes *l = &lines[test_row() % LINES];
  game g;
  client c, other;
  door_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &other, "zoe");
  enter_new(&g, &other, "Zoe");
  walk_in(&g, &c, doors[door].steps);
  c.plain = 0;
  buf_clear(&c.in);
  for (i = 0; i < 4 && !c.eof; i++) {                      /* the same at whatever comes next */
    send_bytes(&c, l);
    time_test_advance_ms(1000);
    rounds(&g, 6);
    client_read(&c);
  }
  check_harmless(&c);
  other.plain = 0;
  buf_clear(&other.in);
  expect(&g, &other, "look", "Here you are.");
  check_harmless(&other);
  check_logs(l, doors[door].secret);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE level > 0"), 0);
  client_close(&c);
  rounds(&g, 5);
  check_open(&g, "mia");
  client_close(&other);
  game_close(&g);
}

/* Gone in the middle of a line, a telnet command or an answer, at every question. */
static void t_cut(void)
{
  static const bytes parts[] = { RAW("ab"), RAW("\377"), RAW("\377\372\030\000abc"), RAW(PASS), L("1"), L("yes") };
  size_t door = test_row(), i;
  game g;
  door_content(&g);
  CHECK_OK(game_open(&g));
  for (i = 0; i < ARRAY_LEN(parts); i++) {
    client c;
    step steps[12];
    char name[8];
    size_t k;
    memcpy(steps, doors[door].steps, sizeof steps);
    (void)snprintf(name, sizeof name, "ev%c", (char)('a' + i));
    for (k = 0; k < 12 && steps[k].line; k++) if (strcmp(steps[k].line, "eve") == 0 || strcmp(steps[k].line, "Eve") == 0) steps[k].line = name;
    walk_in(&g, &c, steps);
    send_bytes(&c, &parts[i]);
    if (i % 2) rounds(&g, 1);
    client_close(&c);
    rounds(&g, 5);
  }
  seconds(&g, 61);                                         /* those left in the world leave it */
  rounds(&g, 20);
  CHECK_U(server_net(g.v)->count, 0);
  CHECK_U(server_world(g.v)->pcs.count, 0);
  check_open(&g, "mia");
  game_close(&g);
}

/* Every line one byte at a time, with the server working in between. */
static void t_drops(void)
{
  size_t door = test_row(), i, k;
  game g;
  client c;
  door_content(&g);
  CHECK_OK(game_open(&g));
  walk_in(&g, &c, doors[door].steps);
  c.plain = 0;
  buf_clear(&c.in);
  for (i = 0; i < LINES && !c.eof; i += 7) {
    size_t n = lines[i].n < 60 ? lines[i].n : 60;
    if (lines[i].raw == 2) continue;
    for (k = 0; k < n; k++) { client_send(&c, lines[i].p + k, 1); rounds(&g, 1); }
    client_send(&c, "\r", 1);
    rounds(&g, 1);
    client_send(&c, "\n", 1);
    time_test_advance_ms(300);
    rounds(&g, 2);
    client_read(&c);
  }
  check_harmless(&c);
  client_close(&c);
  rounds(&g, 5);
  check_open(&g, "mia");
  game_close(&g);
}

const test_case suite_door[] = {
  { "lines", t_lines, T_ROWS(DOORS * LINES) },
  { "cut", t_cut, T_ROWS(DOORS) },
  { "drops", t_drops, T_ROWS(DOORS) },
  { NULL, NULL, 0 }
};
