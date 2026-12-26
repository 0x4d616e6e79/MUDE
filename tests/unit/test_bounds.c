/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Every setting just under, at and just over what it may be, and as something
 * else altogether; and a whole server with each setting as low and as high as
 * it goes. A setting that is accepted gives a server that works, and nothing
 * that was stored with it is lost when the setting changes again.
 */
#include "game.h"

#include <stdlib.h>

#include "platform_time.h"

typedef struct setting { config_id id; const char *name; long def, low, high; int kind; } setting;
enum { NUMBER, SWITCH, WORDS };

static const setting settings[] = {
#define KEY(id, name, def, low, high, restart, meaning) { CFG_##id, name, def, low, high, NUMBER },
#define BOOL(id, name, def, restart, meaning) { CFG_##id, name, def, 0, 1, SWITCH },
#define TEXT(id, name, def, restart, meaning) { CFG_##id, name, 0, 0, 0, WORDS },
#include "config_keys.h"
#undef KEY
#undef BOOL
#undef TEXT
};

/* How it is written, and whether it is good, for each kind; # is a number. */
static const struct { const char *text; long n; int in_file[3], typed[3]; } ways[] = {
  /*                                   in the file     after @config set */
  { "#", 0,                        { 1, 0, 0 },    { 1, 0, 1 } },             /* the lowest */
  { "#", 0,                        { 1, 0, 0 },    { 1, 0, 1 } },             /* the highest */
  { "#", 0,                        { 1, 0, 0 },    { 1, 0, 1 } },             /* one above the lowest */
  { "#", 0,                        { 1, 0, 0 },    { 1, 0, 1 } },             /* one below the highest */
  { "#", 0,                        { 0, 0, 0 },    { 0, 0, 1 } },             /* too low */
  { "#", 0,                        { 0, 0, 0 },    { 0, 0, 1 } },             /* too high */
  { "9223372036854775807", 0,     { 0, 0, 0 },    { 0, 0, 1 } },
  { "-9223372036854775808", 0,    { 0, 0, 0 },    { 0, 0, 1 } },
  { "99999999999999999999999", 0, { 0, 0, 0 },    { 0, 0, 1 } },
  { "1e300", 0,                   { 0, 0, 0 },    { 0, 0, 1 } },
  { "0/0", 0,                     { 0, 0, 0 },    { 0, 0, 1 } },
  { "5000.0", 0,                  { 0, 0, 0 },    { 0, 0, 1 } },
  { "true", 0,                    { 0, 1, 0 },    { 0, 1, 1 } },
  { "false", 0,                   { 0, 1, 0 },    { 0, 1, 1 } },
  { "'5000'", 0,                  { 0, 0, 1 },    { 0, 0, 1 } },
  { "''", 0,                      { 0, 0, 0 },    { 0, 0, 1 } },
  { "{}", 0,                      { 0, 0, 0 },    { 0, 0, 1 } },
  { "function() end", 0,          { 0, 0, 0 },    { 0, 0, 1 } },
  { "nil", 0,                     { 1, 1, 1 },    { 0, 0, 1 } },             /* the same as leaving it out */
  { "' 5000 '", 0,                { 0, 0, 1 },    { 0, 0, 1 } },
  { "'\\27[31m\\n'", 0,           { 0, 0, 0 },    { 0, 0, 1 } },
  { "'a\\0b'", 0,                 { 0, 0, 0 },    { 0, 0, 1 } },
  { "^", 511,                     { 0, 0, 1 },    { 0, 0, 1 } },             /* a text as long as this */
  { "^", 512,                     { 0, 0, 0 },    { 0, 0, 0 } },
  { "^", 100000,                  { 0, 0, 0 },    { 0, 0, 0 } }
};

static void write_way(const setting *s, size_t way, char *out, size_t cap)
{
  long v;
  if (ways[way].text[0] == '^') {
    CHECK((size_t)ways[way].n + 3 < cap);
    memset(out, '\'', (size_t)ways[way].n + 2);
    memset(out + 1, 'x', (size_t)ways[way].n);
    out[ways[way].n + 2] = 0;
    return;
  }
  if (strcmp(ways[way].text, "#") != 0) { (void)snprintf(out, cap, "%s", ways[way].text); return; }
  switch (way) {
    case 0: v = s->low; break;
    case 1: v = s->high; break;
    case 2: v = s->low + 1; break;
    case 3: v = s->high - 1; break;
    case 4: v = s->low - 1; break;
    default: v = s->high + 1; break;
  }
  (void)snprintf(out, cap, "%ld", v);
}

/* A reason names the setting and holds nothing that is not text. */
static void good_reason(const buffer *p, const char *name)
{
  size_t i;
  for (i = 0; i + 1 < p->len; i++) if ((unsigned char)p->data[i] < 32 && p->data[i] != '\n') break;
  if (i + 1 >= p->len && strstr(p->data, name) && p->len < 600) return;
  fprintf(stderr, "  the reason for %s: %.700s\n", name, p->data);
  CHECK(0);
}

static void t_values(void)
{
  const setting *s = &settings[test_row() / ARRAY_LEN(ways)];
  size_t way = test_row() % ARRAY_LEN(ways), i;
  static char value[100010], src[100300];
  char group[40];
  const char *dot = strchr(s->name, '.');
  config c, before;
  buffer p;
  int form, want = ways[way].in_file[s->kind];
  buf_init(&p, MEM_GENERAL, 0);
  write_way(s, way, value, sizeof value);
  config_defaults(&c);
  c.v[CFG_LOG_KEEP] = 7;
  before = c;
  CHECK(dot != NULL);
  (void)snprintf(group, sizeof group, "%.*s", (int)(dot - s->name), s->name);
  for (form = 0; form < 2; form++) {                       /* both ways to write it */
    err e;
    /* These two must fit each other. */
    const char *also = s->id == CFG_SCRIPT_COMMAND_INSTR ? ", ['script.handler_instr'] = 1000" : s->id == CFG_SCRIPT_HANDLER_INSTR ? ", ['script.command_instr'] = 1000000000" : "";
    if (form) (void)snprintf(src, sizeof src, "return { %s = { %s = %s }%s }", group, dot + 1, value, also);
    else (void)snprintf(src, sizeof src, "return { ['%s'] = %s%s }", s->name, value, also);
    buf_clear(&p);
    c = before;
    e = config_read_text(&c, src, strlen(src), &p);
    buf_add_c(&p, 0);
    if ((e == ERR_OK) != want) { fprintf(stderr, "  %s\n  %s: %s\n", src, e == ERR_OK ? "accepted" : "refused", p.data); CHECK(0); }
    if (e != ERR_OK) { CHECK(memcmp(&c, &before, sizeof c) == 0); good_reason(&p, s->name); continue; }
    CHECK(p.len == 1);
    for (i = 0; i < ARRAY_LEN(settings); i++) {
      const setting *o = &settings[i];
      long is = (long)c.v[o->id];
      if (o->kind == WORDS || (*also && (o->id == CFG_SCRIPT_COMMAND_INSTR || o->id == CFG_SCRIPT_HANDLER_INSTR) && o != s)) continue;
      if (o != s || strcmp(value, "nil") == 0) { CHECK(is == o->def); continue; }
      if (s->kind == SWITCH) CHECK(is == (value[0] == 't')); else CHECK(is == strtol(value, NULL, 10));
    }
  }
  /* The same, typed by an admin. */
  want = ways[way].typed[s->kind];
  c = before;
  buf_clear(&p);
  i = ways[way].text[0] == '^';                            /* without the quotes */
  if ((config_set(&c, s->id, value + i, strlen(value) - 2 * i, &p) == ERR_OK) != want) { fprintf(stderr, "  %s set to %s: %s\n", s->name, value, want ? "refused" : "accepted"); CHECK(0); }
  buf_add_c(&p, 0);
  if (!want) { CHECK(memcmp(&c, &before, sizeof c) == 0); good_reason(&p, s->name); }
  buf_free(&p);
}

/* A whole server ----------------------------------------------------------- */

/* Settings whose ends leave less than the game that comes with the server
 * needs. It must then say so, and work again once the setting is changed. */
static const struct { config_id id; int high; } too_little[] = {
  { CFG_OBJ_REFS_MAX, 0 }, { CFG_OBJ_CHUNK_MAX, 0 }, { CFG_OBJ_MODS_MAX, 0 }, { CFG_SCRIPT_COMMAND_INSTR, 0 }, { CFG_SCRIPT_HANDLER_INSTR, 0 }, { CFG_SCRIPT_COMMAND_MS, 0 },
  { CFG_ACT_DEPTH_MAX, 0 }, { CFG_ACT_QUEUE_MAX, 0 }, { CFG_BUDGET_CPU_MS, 0 }, { CFG_SCRIPT_TASKS_MAX, 0 }, { CFG_VALUE_BYTES_MAX, 0 }, { CFG_VALUE_DEPTH_MAX, 0 }
};

/* Types a line and waits until nothing more comes, for at most two seconds of
 * the server's time. */
static void say_line(game *g, client *c, const char *line)
{
  size_t seen;
  int quiet, i;
  buf_clear(&c->in);
  if (c->eof) return;
  client_send(c, line, strlen(line));
  SEND(c, "\r\n");
  for (quiet = i = 0; quiet < 4 && i < 40; i++) {
    seen = c->in.len;
    time_test_advance_ms(50);
    rounds(g, 3);
    client_read(c);
    quiet = c->in.len == seen && c->in.len > 0 ? quiet + 1 : 0;
  }
  buf_add_c(&c->in, 0);
  c->in.len--;
}

static void t_server(void)
{
  static const char *const play[] = { "look", "say Hello there!", "inventory", "score", "north", "south", "east", "search", "wield manny", "attack goblin", "who", "map", "help", "help look", "nonsense", "say hello", "northeast", "sell coin", "put coin in bag", "get 2 coins from bag", "drop 3 coins", "get coins", "look" };
  const setting *s = &settings[test_row() / 2];
  int high = (int)(test_row() % 2), little = 0;
  long v = high ? s->high : s->low;
  char why[200];
  game g;
  client c;
  size_t i, worked = 0;
  config base;
  if (s->kind == WORDS) return;
  /* 4 GB for one password, and 100 passes over it, are more than a test may take. */
  if (s->id == CFG_AUTH_MEMORY_KB && high) v = 65536;
  for (i = 0; i < ARRAY_LEN(too_little); i++) little |= too_little[i].id == s->id && too_little[i].high == high;
  game_config(&g);
  base = g.cfg;
  g.cfg.v[s->id] = v;
  if (s->id == CFG_NET_PORT || s->id == CFG_NET_PROXY_PORT) g.cfg.v[s->id] = 0;          /* others may use the real ones */
  if (s->id == CFG_SCRIPT_COMMAND_INSTR && !high) g.cfg.v[CFG_SCRIPT_HANDLER_INSTR] = v;
  if (s->id == CFG_SCRIPT_HANDLER_INSTR && high) g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = v;
  fprintf(stderr, "  %s = %ld\n", s->name, v);
  if (game_open(&g) == ERR_OK) {
    if (little) {                                          /* whatever happens, it goes on */
      CHECK_OK(client_open(&c, server_port(g.v)));
      c.plain = 1;
      say_line(&g, &c, "new");
      say_line(&g, &c, "anna");
      say_line(&g, &c, PASS);
      say_line(&g, &c, PASS);
      say_line(&g, &c, "1");
      say_line(&g, &c, "1");
      say_line(&g, &c, "anna");
    } else {
      join(&g, &c, "1", "anna");
      buf_add_c(&c.in, 0);
    }
    for (i = 0; i < ARRAY_LEN(play) && !c.eof; i++) {
      say_line(&g, &c, play[i]);
      if (c.in.len > 0 && !strstr(c.in.data, "Something went wrong")) worked++;
      else if (!little) { fprintf(stderr, "  %s: %s\n", play[i], c.in.data ? c.in.data : ""); CHECK(0); }
      if (!world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  %s: %s\n", play[i], why); CHECK(0); }
    }
    if (!little) CHECK(!c.eof && worked == ARRAY_LEN(play));
    client_close(&c);
    seconds(&g, 5);
    game_close(&g);
  } else {
    CHECK(little && g.why.len > 0);
    buf_free(&g.why);
  }
  /* As it was before: nothing is lost, and everything works. */
  g.cfg = base;
  g.v = NULL;
  buf_init(&g.why, MEM_GENERAL, 0);
  CHECK_OK(game_open(&g));
  if (little) join(&g, &c, "1", "berta");
  else { sign_in(&g, &c, "anna"); expect(&g, &c, "1", " > "); }
  buf_clear(&c.in);
  expect(&g, &c, "look", " > ");
  client_close(&c);
  game_close(&g);
}

const test_case suite_bounds[] = {
  { "values", t_values, T_ROWS(ARRAY_LEN(settings) * ARRAY_LEN(ways)) },
  { "server", t_server, T_ROWS(ARRAY_LEN(settings) * 2) },
  { NULL, NULL, 0 }
};
