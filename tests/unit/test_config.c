/* SPDX-License-Identifier: GPL-2.0-only */
#include "test.h"

#include <stdlib.h>

#include "config.h"
#include "platform_file.h"

static err read_text(config *c, const char *src, buffer *p)
{
  buf_clear(p);
  return config_read_text(c, src, strlen(src), p);
}

static int mentions(const buffer *p, const char *what)
{
  size_t n = strlen(what), i;
  for (i = 0; i + n <= p->len; i++) if (memcmp(p->data + i, what, n) == 0) return 1;
  fprintf(stderr, "  problems: %.*s\n", (int)p->len, p->data ? p->data : "");
  return 0;
}

static void t_reads(void)
{
  config c;
  buffer p;
  config_defaults(&c);
  buf_init(&p, MEM_GENERAL, 0);
  TRY(read_text(&c, "return { net = { port = 5000 }, ['rate.cmd_burst'] = 2 * 3,"
                    " admin = { require_tls = false }, dir = { var = 'data' } }", &p), done);
  CHECK(c.v[CFG_NET_PORT] == 5000 && c.v[CFG_RATE_CMD_BURST] == 6 && c.v[CFG_ADMIN_REQUIRE_TLS] == 0);
  CHECK(strcmp(c.var_dir, "data") == 0 && c.v[CFG_DB_SAVE_MS] == 5000);
  TRY(read_text(&c, "return {}", &p), done);
  CHECK(c.v[CFG_NET_PORT] == 4000);
done:
  buf_free(&p);
}

static void t_rejects_whole(void)
{
  static const char *const bad[] = {
    "", "return 5", "return", "x = ", "return { net = 5 }", "return { nett = { port = 1 } }",
    "return { net = { port = 70000 } }", "return { net = { port = '4000' } }",
    "return { net = { port = 4000.5 } }", "return { [1] = 2 }", "return { net = { [true] = 2 } }",
    "return { admin = { require_tls = 1 } }", "return { dir = { var = '' } }",
    "return { dir = { var = 'a\\0b' } }", "while true do end", "error({})", "error('x')",
    "local t = {} t.t = t return t", "local s = 'x' while true do s = s .. s end",
    "return os.exit()", "return ('x'):rep(10)", "local function f() return f() end return f()",
    "local function f() f() end f()", "\x1bLua", "return { net = { port = 4001 } }",
    "return { script = { command_instr = 1000 } }",
    "return setmetatable({}, {})", "local t = {} for i = 1, 1e9 do t[i] = i end return t"
  };
  config c, before;
  buffer p;
  size_t i;
  config_defaults(&c);
  c.v[CFG_NET_PORT] = 1234;
  before = c;
  buf_init(&p, MEM_GENERAL, 0);
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    err e = read_text(&c, bad[i], &p);
    if (e == ERR_OK) fprintf(stderr, "  accepted: %s\n", bad[i]);
    CHECK(e != ERR_OK && p.len > 0);
    CHECK(memcmp(&c, &before, sizeof c) == 0);
  }
  buf_free(&p);
}

static void t_lists_every_problem(void)
{
  config c;
  buffer p;
  config_defaults(&c);
  buf_init(&p, MEM_GENERAL, 0);
  CHECK(read_text(&c, "return { net = { port = -1, prt = 2 }, log = { keep = 'x' } }", &p) == ERR_ARG);
  CHECK(mentions(&p, "net.port must be 0 to 65535") && mentions(&p, "unknown key net.prt") &&
        mentions(&p, "log.keep must be"));
  buf_free(&p);
}

static void t_limits(void)
{
  int i;
  buffer p;
  buf_init(&p, MEM_GENERAL, 0);
  for (i = 0; i < CFG_COUNT; i++) {   /* just under, at and over every range */
    config c;
    char text[32];
    long low, high;
    config_defaults(&c);
    if (i == CFG_CONTENT_DIR || i == CFG_VAR_DIR || i == CFG_ADMIN_REQUIRE_TLS) continue;
    buf_clear(&p);
    config_show_range((config_id)i, &p);
    buf_add_c(&p, 0);
    CHECK(sscanf(p.data, "%ld to %ld", &low, &high) == 2);
#define SET(v) ((void)snprintf(text, sizeof text, "%ld", (v)), config_set(&c, (config_id)i, text, strlen(text), &p))
    CHECK(SET(low) == ERR_OK && c.v[i] == low);
    CHECK(SET(high) == ERR_OK && c.v[i] == high);
    CHECK(SET(low - 1) != ERR_OK && c.v[i] == high);
    CHECK(SET(high + 1) != ERR_OK && c.v[i] == high);
#undef SET
    CHECK(config_set(&c, (config_id)i, "", 0, &p) != ERR_OK);
    CHECK(config_set(&c, (config_id)i, "12x", 3, &p) != ERR_OK);
    CHECK(config_set(&c, (config_id)i, "99999999999999999999999", 23, &p) != ERR_OK);
  }
  CHECK(config_find("net.port", 8) == CFG_NET_PORT && config_find("net.por", 7) == CFG_COUNT);
  buf_free(&p);
}

static void t_file(void)
{
  config c;
  buffer p;
  const char *path = test_path("mud.conf.lua");
  config_defaults(&c);
  buf_init(&p, MEM_GENERAL, 0);
  CHECK(config_read_file(&c, test_path("none.lua"), &p) != ERR_OK && (p.len > 0 || test_sweeping()));
  buf_clear(&p);
  TRY(file_write_all(path, "return { net = { port = 1 } }", 29), done);
  TRY(config_read_file(&c, path, &p), done);
  CHECK(c.v[CFG_NET_PORT] == 1 && strncmp(path, c.base_dir, strlen(c.base_dir)) == 0);
  CHECK(strlen(c.base_dir) + strlen("/mud.conf.lua") == strlen(path));
done:
  buf_free(&p);
}

/* The file that comes with the server shows every setting with its default,
 * and DESIGN.md explains every one. */
static void t_shown(void)
{
  config c, d;
  buffer p, all;
  char *text;
  size_t len, i = 0, shown = 0;
  buf_init(&p, MEM_GENERAL, 0);
  buf_init(&all, MEM_GENERAL, 0);
  config_defaults(&c);
  config_defaults(&d);
  CHECK_OK(file_read_all("mud.conf.lua", 1u << 20, &text, &len));
  CHECK_OK(config_read_text(&c, text, len, &p));
  CHECK(memcmp(c.v, d.v, sizeof c.v) == 0);
  while (i < len) {                                        /* now with every setting in use */
    const char *end = memchr(text + i, '\n', len - i);
    size_t n = end ? (size_t)(end - text) - i + 1 : len - i;
    int setting = n > 7 && memcmp(text + i, "    -- ", 7) == 0;
    shown += (size_t)setting;
    buf_add(&all, text + i + (setting ? 7 : 0), n - (setting ? 7 : 0));
    i += n;
  }
  free(text);
  CHECK_U(shown, CFG_COUNT);
  memset(c.v, 0, sizeof c.v);
  CHECK_OK(config_read_text(&c, all.data, all.len, &p));
  for (i = 0; i < CFG_COUNT; i++) if (c.v[i] != d.v[i]) { fprintf(stderr, "  %s\n", config_name((config_id)i)); CHECK(0); }
  CHECK(strcmp(c.content_dir, d.content_dir) == 0 && strcmp(c.var_dir, d.var_dir) == 0);
  CHECK_OK(file_read_all("DESIGN.md", 1u << 24, &text, &len));
  buf_clear(&all);
  buf_add(&all, text, len);
  buf_add_c(&all, 0);
  free(text);
  for (i = 0; i < CFG_COUNT; i++) {
    char name[80];
    (void)snprintf(name, sizeof name, "`%s`", config_name((config_id)i));
    if (!strstr(all.data, name)) { fprintf(stderr, "  not in DESIGN.md: %s\n", name); CHECK(0); }
  }
  buf_free(&p);
  buf_free(&all);
}

/* Some editors begin a file with a mark that nobody sees. */
static void t_editor_mark(void)
{
  static const struct { const char *text; int good; } files[] = {
    { "\357\273\277return { net = { port = 5001 } }", 1 }, { "\357\273\277\r\nreturn { net = { port = 5001 } }\r\n", 1 }, { "return { net = { port = 5001 } }", 1 },
    { "\357\273return { net = { port = 5001 } }", 0 }, { "\357return { net = { port = 5001 } }", 0 }, { "\357\273\277\357\273\277return { net = { port = 5001 } }", 0 }, { "\377\376r\1", 0 }, { "return { net = { port = 5001 } }\357\273\277", 0 },
    { "\357\273\277", 0 }, { "", 0 }
  };
  size_t i;
  config c;
  buffer p;
  buf_init(&p, MEM_GENERAL, 0);
  for (i = 0; i < ARRAY_LEN(files); i++) {
    config_defaults(&c);
    if ((read_text(&c, files[i].text, &p) == ERR_OK) != files[i].good) { fprintf(stderr, "  file %lu: %.*s\n", UL(i), (int)p.len, p.data ? p.data : ""); CHECK(0); }
    if (files[i].good) CHECK(c.v[CFG_NET_PORT] == 5001 && p.len == 0); else CHECK(p.len > 0);
  }
  buf_free(&p);
}

const test_case suite_config[] = {
  { "editor_mark", t_editor_mark, T_PLAIN },
  { "reads", t_reads, T_SWEEP },
  { "rejects_whole", t_rejects_whole, T_PLAIN },
  { "lists_every_problem", t_lists_every_problem, T_PLAIN },
  { "limits", t_limits, T_PLAIN },
  { "file", t_file, T_SWEEP },
  { "shown", t_shown, T_PLAIN },
  { NULL, NULL, 0 }
};
