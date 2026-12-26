/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Folders in content/. They are only for order: what a file is called in the
 * game does not depend on them. Nothing in them may be left out in silence, and
 * no folder may trap the server or lead it out of content/.
 */
#include "stage.h"

#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#define link link_in_unistd                    /* the world has a link of its own */
#include <unistd.h>
#undef link

#include "fault.h"
#include "game.h"
#include "memory.h"
#include "platform_file.h"
#include "platform_time.h"

static const char *at(const char *path)
{
  static char full[2][1200];                               /* two may stand in one call */
  static int turn;
  turn = !turn;
  (void)snprintf(full[turn], sizeof full[turn], "%s/content/%s", test_path("."), path);
  return full[turn];
}

static void hide(const char *path) { CHECK(remove(at(path)) == 0); }

/* A move that makes the folder it goes to. */
static void move(const char *from, const char *to)
{
  char old[1200], name[1200];
  (void)snprintf(old, sizeof old, "%s", at(from));
  (void)snprintf(name, sizeof name, "%s", at(to));
  *strrchr(name, '/') = 0;
  CHECK_OK(dir_make(name));
  CHECK(rename(old, at(to)) == 0);
}

/* The listing -------------------------------------------------------------- */

static err note(void *ctx, const char *name)
{
  buffer *b = ctx;
  buf_add_z(b, name);
  buf_add_c(b, ' ');
  return buf_err(b);
}

static void leave(const char *path)
{
  char full[1200];
  (void)snprintf(full, sizeof full, "%s", test_path(path));
  *strrchr(full, '/') = 0;
  (void)dir_make(full);
  (void)file_write_all(test_path(path), "x", 1);
}

static err listed(int below, char *out, size_t size)
{
  buffer b;
  err e;
  buf_init(&b, MEM_GENERAL, 0);
  e = below ? dir_tree(test_path("t"), ".lua", note, &b) : dir_each(test_path("t"), ".lua", note, &b);
  (void)snprintf(out, size, "%s", b.len ? (buf_add_c(&b, 0), b.data ? b.data : "") : "");
  buf_free(&b);
  return e;
}

static void t_tree(void)
{
  char names[2000];
  CHECK(listed(1, names, sizeof names) == ERR_NOT_FOUND);
  leave("t/b.lua");
  leave("t/a/z.lua");
  leave("t/a/a.lua");
  leave("t/a/a.txt");
  leave("t/a.lua");
  leave("t/a/.hidden.lua");
  leave("t/.git/x.lua");
  leave("t/c/d/e/f.lua");
  leave("t/empty.lua/x.txt");
  CHECK(mkfifo(test_path("t/a/pipe.lua"), 0600) == 0);
  CHECK(symlink("nowhere", test_path("t/a/lost.lua")) == 0);
  CHECK(symlink("nowhere", test_path("t/lost")) == 0);
  CHECK(symlink("lost_too", test_path("t/lost_too")) == 0);
  CHECK(symlink("../a.lua", test_path("t/a/same.lua")) == 0);
  CHECK_OK(listed(1, names, sizeof names));
  CHECK_TEXT(names, "a.lua a/a.lua a/same.lua a/z.lua b.lua c/d/e/f.lua ");
  CHECK_OK(listed(0, names, sizeof names));
  CHECK_TEXT(names, "a.lua b.lua ");
}

/* As deep as it may be, and one more. */
static void t_deep(void)
{
  char names[2000];
  leave("t/1/2/3/4/5/6/7/8/x.lua");
  CHECK_OK(listed(1, names, sizeof names));
  CHECK_TEXT(names, "1/2/3/4/5/6/7/8/x.lua ");
  leave("t/1/2/3/4/5/6/7/8/9/y.lua");
  CHECK(listed(1, names, sizeof names) == ERR_LIMIT);
  CHECK_OK(listed(0, names, sizeof names));
}

/* Links that lead back: found at once, however many there are. */
static const char *const loops[][2] = {
  { "t/loop", "." }, { "t/a/loop", ".." }, { "t/a/b/loop", "../.." }, { "t/a/loop", "../b" }, { "t/a/loop", "ABS" }
};

static void t_loops(void)
{
  const char *const *l = loops[test_row() / 3];
  const size_t many = test_row() % 3;
  char names[2000], path[700];
  uint64_t from;
  int i;
  leave("t/a/b/x.lua");
  leave("t/b/x.lua");
  for (i = 0; i < 30; i++) { (void)sprintf(path, "t/b/f%d/x.lua", i); leave(path); }
  for (i = 0; i < (many == 0 ? 1 : many == 1 ? 5 : 200); i++) {
    (void)snprintf(path, sizeof path, "%s%d", l[0], i);
    CHECK(symlink(strcmp(l[1], "ABS") == 0 ? test_path("t") : l[1], test_path(path)) == 0);
  }
  if (strcmp(l[1], "../b") == 0) CHECK(symlink("../a", test_path("t/b/back")) == 0);
  from = time_mono_ms();
  CHECK(listed(1, names, sizeof names) == ERR_LIMIT);
  CHECK(time_since(time_mono_ms(), from) < 5000);
}

/* Names too long for a path are not left out in silence. */
static void t_long_names(void)
{
  char path[1300], names[2000];
  int i;
  strcpy(path, "t/");
  for (i = 0; i < 4; i++) { memset(path + strlen(path) + 1, 0, 1); memset(path + 2 + i * 201, 'a', 200); path[2 + i * 201 + 200] = '/'; path[2 + i * 201 + 201] = 0; }
  strcat(path, "x.lua");
  leave(path);
  CHECK_OK(listed(1, names, sizeof names));
  CHECK_U(strlen(names), 4 * 201 + 6);
  *strrchr(path, '/') = 0;
  strcat(path, "/");
  memset(path + 2 + 4 * 201, 'b', 250);
  strcpy(path + 2 + 4 * 201 + 250, "/x.lua");
  *strrchr(path, '/') = 0;
  CHECK(chdir(test_path(".")) == 0);
  if (mkdir(path, 0700) != 0) return;                      /* some systems have no paths of this length */
  CHECK(listed(1, names, sizeof names) == ERR_LIMIT);
}

/* While somebody else moves files about, a listing has what is there all the time. */
static void t_tree_moves(void)
{
  char names[2000];
  int i;
  pid_t pid;
  leave("t/stay/x.lua");
  leave("t/a/b/c/y.lua");
  CHECK((pid = fork()) >= 0);
  if (pid == 0) {
    char one[700], two[700];
    (void)snprintf(one, sizeof one, "%s", test_path("t/a"));
    (void)snprintf(two, sizeof two, "%s", test_path("t/z"));
    for (;;) { (void)rename(one, two); (void)rename(two, one); }
  }
  for (i = 0; i < 2000; i++) {
    err e = listed(1, names, sizeof names);
    if (e != ERR_OK || !strstr(names, "stay/x.lua ")) { (void)kill(pid, SIGKILL); CHECK_OK(e); CHECK_TEXT(names, "stay/x.lua "); }
  }
  CHECK(kill(pid, SIGKILL) == 0);
}

static void t_tree_sweep(void)
{
  char names[2000];
  err e;
  leave("t/a/x.lua");
  leave("t/b/c/y.lua");
  leave("t/z.lua");
  e = listed(1, names, sizeof names);
  if (e != ERR_OK) CHECK(test_sweeping());
  else if (!test_sweeping()) CHECK_TEXT(names, "a/x.lua b/c/y.lua z.lua ");
}

/* Paths of files ----------------------------------------------------------- */

#define LONG_64 "a234567890123456789012345678901234567890123456789012345678901234"
#define NAMES "may only have small letters, digits and _"
#define DEEP "too deep inside each other"

/* The path of a file, and what is wrong with it; "" if it is left alone, NULL if it is good. */
static const struct { const char *path, *problem; } paths[] = {
  { "a/x.lua", NULL }, { "a/b/x.lua", NULL }, { "a/b/c/d/e/f/g/h/x.lua", NULL }, { "a_1/_b/x.lua", NULL }, { "a/x_2.lua", NULL }, { "x/x.lua", NULL }, { "lua/x.lua", NULL },
  { "all/x.lua", NULL }, { LONG_64 "/x.lua", NULL }, { "a/" LONG_64 ".lua", NULL },
  { "A/x.lua", NAMES }, { "a/X.lua", NAMES }, { "1/x.lua", NAMES }, { "a/1x.lua", NAMES }, { "a b/x.lua", NAMES }, { "a-b/x.lua", NAMES }, { "a.b/x.lua", NAMES }, { "a.lua/x.lua", NAMES },
  { "a/b.lua/c/x.lua", NAMES }, { "\303\244/x.lua", NAMES }, { "\xff\xfe/x.lua", NAMES }, { "\033[2J/x.lua", NAMES }, { "a\nb/x.lua", NAMES }, { "{red}/x.lua", NAMES }, { "%s%n/x.lua", NAMES },
  { "a/x.y.lua", NAMES }, { "a/~/x.lua", NAMES }, { "a\\b/x.lua", NAMES }, { "a/x .lua", NAMES }, { LONG_64 "5/x.lua", NAMES }, { "a/" LONG_64 "5.lua", NAMES },
  { LONG_64 "/" LONG_64 "/x.lua", "the path is too long" }, { "a/b/c/d/e/f/g/h/i/x.lua", DEEP }, { "A/b/c/d/e/f/g/h/i/x.lua", DEEP },
  { ".a/x.lua", "" }, { "a/.x.lua", "" }, { "a/.b/x.lua", "" }, { "a/x.LUA", "" }, { "a/x.lua~", "" }, { "a/x.lua.bak", "" }, { "A/x.txt", "" }, { "a/xlua", "" }
};

enum { IN_OBJECTS, IN_COMMANDS, IN_LIB, IN_MAPS, PLACES };
static const char *const places[PLACES] = { "objects", "commands", "lib", "maps" };

/* The content of a file that is good for its name. */
static const char *good_text(int place, const char *path)
{
  static char text[400];
  const char *name = strrchr(path, '/') + 1;
  const int n = (int)strcspn(name, ".");
  switch (place) {
    case IN_OBJECTS: (void)snprintf(text, sizeof text, "object { id = '%.*s' }", n, name); break;
    case IN_COMMANDS: (void)snprintf(text, sizeof text, "function cmd_%.*s(pc) pc:tell('It runs.') end", n, name); break;
    case IN_LIB: strcpy(text, "function f() return 'It is used.' end"); break;
    default: strcpy(text, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.' } }"); break;
  }
  return text;
}

static void found(stage *g, int place, const char *path, int want)
{
  const char *name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
  char line[400];
  map_list l;
  buffer b;
  const int n = (int)strcspn(name, "."), whole = (int)(strlen(path) - 4);
  switch (place) {
    case IN_OBJECTS:
      (void)snprintf(line, sizeof line, "pc:tell(tostring(world.object('%.*s') ~= nil))", n, name);
      CHECK_TEXT(stage_run(g, line), want ? "true" : "false");
      break;
    case IN_COMMANDS:
      (void)snprintf(line, sizeof line, "%.*s", n, name);
      if (want) CHECK_TEXT(type(g, line), "It runs."); else CHECK(!strstr(type(g, line), "It runs."));
      break;
    case IN_LIB:
      if (want) { (void)snprintf(line, sizeof line, "pc:tell(use('lib/%.*s').f())", whole, path); CHECK_TEXT(stage_run(g, line), "It is used."); }
      break;
    default:
      buf_init(&b, MEM_GENERAL, 0);
      (void)script_maps(g->s, &l, &b);
      CHECK_U(l.count, want);
      if (want) CHECK(strncmp(l.v[0]->data, path, (size_t)whole) == 0 && l.v[0]->len == (size_t)whole);
      if (want) CHECK_OK(script_map(g->s, l.v[0]->data, 1, NULL, &b));
      script_maps_free(&l);
      buf_free(&b);
  }
}

/* Players are not there when a server starts, or looks at its content. */
static void without_players(stage *g)
{
  CHECK_OK(stage_open(g));
  stage_file(g, "objects/floor.lua", "object { id = 'floor' }");
  stage_file(g, "objects/thing.lua", "object { id = 'thing' }");
  stage_file(g, "objects/bag.lua", "object { id = 'bag', holds = { 'thing', 'thing' } }");
  stage_file(g, "objects/rat.lua", "object { id = 'rat', carries = { 'thing' } }");
}

static err load_all(stage *g, int place)
{
  map_list l;
  err e;
  buf_clear(&g->problems);
  if (place != IN_MAPS) e = script_load(g->s, NULL, 1, &g->problems);
  else { e = script_maps(g->s, &l, &g->problems); script_maps_free(&l); }
  buf_add_c(&g->problems, 0);
  g->problems.len--;
  return e;
}

static void t_paths(void)
{
  const char *path = paths[test_row() / PLACES].path, *problem = paths[test_row() / PLACES].problem;
  const int place = (int)(test_row() % PLACES);
  char full[600];
  stage g;
  err e;
  size_t i;
  /* The files of macOS cannot have such a name. */
  if (path[0] == '\xff' && file_write_all(test_path("\xff\xfe"), "", 0) != ERR_OK) return;
  stage_basic(&g);
  (void)snprintf(full, sizeof full, "%s/%s", places[place], path);
  stage_file(&g, full, good_text(place, path));
  e = load_all(&g, place);
  if (!problem || !problem[0]) {
    if (e != ERR_OK) { fprintf(stderr, "  %s", g.problems.data); CHECK_OK(e); }
    CHECK(g.problems.len == 0);
    if (strstr(path, ".lua")) found(&g, place, path, !problem);
  } else {
    CHECK(e != ERR_OK);
    CHECK_SEES(g.problems.data, problem);
    CHECK(strncmp(g.problems.data, places[place], strlen(places[place])) == 0);
    for (i = 0; i + 1 < g.problems.len; i++) CHECK((unsigned char)g.problems.data[i] >= 32 || g.problems.data[i] == '\n');
    CHECK_TEXT(stage_run(&g, "pc:tell(pc:create('thing') and 'made')"), "made");     /* the old ones go on */
  }
  stage_close(&g);
}

/* The same name twice ------------------------------------------------------ */

static const struct { const char *a, *b, *problem; } twins[] = {
  { "objects/x.lua", "objects/a/x.lua", "is called 'x' too" }, { "objects/a/x.lua", "objects/b/x.lua", "is called 'x' too" }, { "objects/a/x.lua", "objects/a/b/x.lua", "is called 'x' too" },
  { "commands/x.lua", "commands/a/x.lua", "is called 'x' too" }, { "commands/a/x.lua", "commands/b/c/x.lua", "is called 'x' too" },
  { "maps/x.lua", "maps/a/x.lua", "is called 'x' too" }, { "maps/a/x.lua", "maps/b/x.lua", "is called 'x' too" },
  { "lib/x.lua", "lib/a/x.lua", NULL }, { "objects/a/x.lua", "commands/a/x.lua", NULL }, { "objects/a/x.lua", "maps/a/x.lua", NULL }, { "commands/x/x.lua", "lib/x/x.lua", NULL }
};

static int place_of(const char *path)
{
  int i;
  for (i = 0; i < PLACES; i++) if (strncmp(path, places[i], strlen(places[i])) == 0) return i;
  CHECK(0);
  return 0;
}

static void t_twins(void)
{
  const char *a = twins[test_row() / 2].a, *b = twins[test_row() / 2].b, *problem = twins[test_row() / 2].problem;
  const int one_by_one = (int)(test_row() % 2), place = place_of(b);
  stage g;
  err e = ERR_OK;
  stage_basic(&g);
  stage_file(&g, a, good_text(place_of(a), a));
  if (one_by_one) CHECK_OK(load_all(&g, place_of(a)));
  stage_file(&g, b, good_text(place, b));
  if (one_by_one && place != IN_MAPS) {
    buf_clear(&g.problems);
    e = script_load(g.s, b, 1, &g.problems);
    buf_add_c(&g.problems, 0);
  } else e = load_all(&g, place);
  if (!problem) { CHECK_OK(e); stage_close(&g); return; }
  CHECK(e != ERR_OK);
  CHECK_SEES(g.problems.data, problem);
  CHECK_SEES(g.problems.data, a);
  CHECK_SEES(g.problems.data, b);
  CHECK_U(strlen(g.problems.data) - strcspn(g.problems.data, "\n"), 1);       /* told once */
  if (one_by_one && place != IN_MAPS) CHECK_SEES(g.problems.data, "load all");
  if (place == IN_MAPS) {                                  /* neither by its name nor by its path */
    static const char *const names[] = { "x", "a/x" };
    char path[MAP_PATH_MAX];
    size_t i;
    for (i = 0; i < 2; i++) {
      buf_clear(&g.problems);
      CHECK(script_map_find(g.s, names[i], path, &g.problems) == ERR_ARG);
      buf_add_c(&g.problems, 0);
      CHECK_SEES(g.problems.data, "have the same name");
    }
  }
  /* One of them goes, and all is well. */
  hide(b);
  CHECK_OK(load_all(&g, place));
  found(&g, place, a + strlen(places[place]) + 1, 1);
  stage_close(&g);
}

static void t_many_twins(void)
{
  stage g;
  char path[80], text[80];
  int i;
  stage_basic(&g);
  for (i = 0; i < 300; i++) {
    (void)sprintf(path, "objects/f%d/o%d.lua", i % 7, i / 3);
    (void)sprintf(text, "object { id = 'o%d' }", i / 3);
    stage_file(&g, path, text);
  }
  CHECK(load_all(&g, IN_OBJECTS) != ERR_OK);
  for (i = 0; i < 100; i++) { (void)sprintf(text, "is called 'o%d' too", i); CHECK_SEES(g.problems.data, text); }
  stage_close(&g);
}

/* An alias against a name in another folder. */
static void t_alias(void)
{
  stage g;
  stage_basic(&g);
  stage_file(&g, "commands/a/go.lua", "command { aliases = { 'walk' } } function cmd_go() end");
  stage_file(&g, "commands/b/walk.lua", "function cmd_walk() end");
  CHECK(load_all(&g, IN_COMMANDS) != ERR_OK);
  CHECK_SEES(g.problems.data, "'walk' is already used by commands/a/go.lua");
  stage_close(&g);
}

/* Moving ------------------------------------------------------------------- */

static err load_one(stage *g, const char *path, int commit)
{
  err e;
  buf_clear(&g->problems);
  e = script_load(g->s, path, commit, &g->problems);
  buf_add_c(&g->problems, 0);
  g->problems.len--;
  return e;
}

/* What is in the world does not care where its file is. */
static void t_moved(void)
{
  stage g;
  const size_t refs = 1;
  uint64_t id;
  stage_basic(&g);
  stage_file(&g, "objects/x.lua", "object { id = 'x', n = 1, m = 5 }");
  CHECK_OK(load_all(&g, IN_OBJECTS));
  CHECK_TEXT(stage_run(&g, "pc:create('x').m = 7 pc:tell('ok')"), "ok");
  id = object_find(&g.w, "x", 1)->by_id.id;
  move("objects/x.lua", "objects/a/b/x.lua");
  CHECK(load_one(&g, "objects/a/b/x.lua", 1) != ERR_OK);
  CHECK_SEES(g.problems.data, "objects/x.lua is called 'x' too; if you have moved the file, load all");
  CHECK_TEXT(stage_run(&g, "local x = pc:find_one{ object = 'x' } pc:tell(x.n .. ' ' .. x.m)"), "1 7");
  CHECK_OK(load_all(&g, IN_OBJECTS));
  CHECK(object_find(&g.w, "x", 1)->by_id.id == id && object_find(&g.w, "x", 1)->ref_total == refs);
  CHECK_TEXT(stage_run(&g, "local x = pc:find_one{ object = 'x' } pc:tell(x.n .. ' ' .. x.m)"), "1 7");
  stage_file(&g, "objects/a/b/x.lua", "object { id = 'x', n = 2, m = 5 }");
  CHECK_OK(load_one(&g, "objects/a/b/x.lua", 1));
  CHECK_TEXT(stage_run(&g, "local x = pc:find_one{ object = 'x' } pc:tell(x.n .. ' ' .. x.m)"), "2 7");
  /* First the old one goes, then the new one comes: that works one by one, too. */
  move("objects/a/b/x.lua", "objects/x.lua");
  CHECK_OK(load_one(&g, "objects/a/b/x.lua", 1));
  CHECK_OK(load_one(&g, "objects/x.lua", 1));
  CHECK_TEXT(stage_run(&g, "local x = pc:find_one{ object = 'x' } pc:tell(x.n .. ' ' .. x.m)"), "2 7");
  stage_close(&g);
}

static void t_moved_lib(void)
{
  stage g;
  stage_basic(&g);
  stage_file(&g, "lib/a/b.lua", "function f() return 'one' end");
  stage_file(&g, "lib/b.lua", "function f() return 'other' end");
  stage_file(&g, "commands/c/go.lua", "local b = use('lib/a/b') function cmd_go(pc) pc:tell(b.f() .. ' ' .. use('lib/b').f()) end");
  CHECK_OK(load_all(&g, IN_LIB));
  CHECK_TEXT(type(&g, "go"), "one other");
  stage_file(&g, "lib/a/b.lua", "function f() return 'two' end");
  CHECK_OK(load_one(&g, "lib/a/b.lua", 1));
  CHECK_TEXT(type(&g, "go"), "two other");
  move("lib/a/b.lua", "lib/a/c.lua");
  CHECK(load_all(&g, IN_LIB) != ERR_OK);
  CHECK_SEES(g.problems.data, "lib/a/b.lua");
  CHECK_TEXT(type(&g, "go"), "two other");
  stage_close(&g);
}

/* Paths that somebody types, or a script uses ------------------------------- */

static const char *const attacks[] = {
  "objects/../objects/a/x.lua", "objects//a/x.lua", "objects/a//x.lua", "/objects/a/x.lua", "./objects/a/x.lua", "objects/./a/x.lua", "objects/a/../x.lua", "objects/a/", "objects/a", "objects/a/x",
  "objects/a/x.lua/", "objects/a/x.lua/x.lua", "objects/a/.lua", "objects/.lua", "objects/a/x.lua\n", "objects/A/x.lua", "objects/a/%s%n.lua", "maps/a/x.lua", "content/objects/a/x.lua",
  "objects/../../../../../../etc/passwd", "objects/../../mud.conf.lua", "objects/a/x.lua.lua", "objects/ a/x.lua", "", "/", "//", "..", "objects/a\\x.lua", "a/chargen.lua", "chargen/x.lua",
  LONG_64 "/" LONG_64 "/" LONG_64 "/" LONG_64 ".lua", "objects/" LONG_64 "/" LONG_64 "/x.lua", "lib/../objects/a/x.lua"
};

static void t_attacks(void)
{
  const char *path = attacks[test_row() / 2];
  stage g;
  int commit;
  stage_basic(&g);
  stage_file(&g, "objects/a/x.lua", "object { id = 'x' }");
  CHECK_OK(load_all(&g, IN_OBJECTS));
  if (test_row() % 2 == 0) {
    for (commit = 0; commit < 2; commit++) {
      CHECK(load_one(&g, path, commit) == ERR_ARG);
      CHECK_SEES(g.problems.data, "that is not the path of a script");
    }
  } else {
    char code[2000], text[1400];
    size_t i, n = 0;
    for (i = 0; path[i]; i++) n += (size_t)sprintf(text + n, "\\%03u", (unsigned)(unsigned char)path[i]);
    text[n] = 0;
    (void)snprintf(code, sizeof code, "local ok, why = pcall(use, '%.1300s') pc:tell(ok and 'used' or 'refused')", text);
    CHECK_TEXT(stage_run(&g, code), "refused");
    if (strncmp(path, "objects/", 8) == 0) {
      (void)snprintf(code, sizeof code, "local ok, why = pcall(use, 'lib/%.1300s') pc:tell(ok and 'used' or 'refused')", text + 32);
      CHECK_TEXT(stage_run(&g, code), "refused");
    }
  }
  CHECK_TEXT(stage_run(&g, "pc:tell(tostring(world.object('x') ~= nil))"), "true");
  stage_close(&g);
}

/* The folder itself changes under a running server. */
static void t_folder_goes(void)
{
  static const char *const paths_in[] = { "objects/a/x.lua", "commands/a/x.lua", "lib/a/x.lua" };
  const int place = (int)(test_row() / 5), kind = (int)(test_row() % 5);
  char folder[200], away[1200];
  stage g;
  err e;
  stage_basic(&g);
  stage_file(&g, paths_in[place], good_text(place, paths_in[place]));
  CHECK_OK(load_all(&g, place));
  (void)snprintf(folder, sizeof folder, "%s/a", places[place]);
  (void)snprintf(away, sizeof away, "%s", test_path("away"));
  CHECK(rename(at(folder), away) == 0);
  switch (kind) {
    case 0: break;
    case 1: CHECK_OK(file_write_all(at(folder), "x", 1)); break;
    case 2: CHECK(symlink("a", at(folder)) == 0); break;
    case 3: CHECK(mkfifo(at(folder), 0600) == 0); break;
    default: CHECK(symlink("..", at(folder)) == 0); break;                      /* all of content/, over and over */
  }
  e = load_all(&g, place);
  if (kind == 4) { CHECK(e == ERR_LIMIT); CHECK_SEES(g.problems.data, DEEP); found(&g, place, "a/x.lua", 1); }
  else { CHECK_OK(e); found(&g, place, "a/x.lua", 0); }
  if (kind) (void)remove(at(folder));
  CHECK(rename(away, at(folder)) == 0);
  CHECK_OK(load_all(&g, place));
  found(&g, place, "a/x.lua", 1);
  stage_close(&g);
}

/* What nothing loads is most likely a mistake, and a silent one. */
static const struct { const char *path; int named; } strays[] = {
  { "help.lua", 1 }, { "charge.lua", 1 }, { "Chargen.lua", 1 }, { "prompt2.lua", 1 }, { "coin.lua", 1 }, { "command/x.lua", 1 }, { "object/x.lua", 1 }, { "Objects2/a/b/c/x.lua", 1 }, { "map/x.lua", 1 },
  { "scripts/x.lua", 1 }, { "a b/x.lua", 1 }, { "%s%n/x.lua", 1 }, { "{red}/x.lua", 1 }, { "objects.lua/x.lua", 1 }, { "chargen/chargen.lua", 1 }, { "maps2/prompt.lua", 1 }, { LONG_64 ".lua", 1 }, { LONG_64 "/" LONG_64 "/x.lua", 1 },
  { "notes.txt", 0 }, { "notes.lua.txt", 0 }, { "docs/readme.md", 0 }, { "docs/a/b/plan.txt", 0 }, { ".git/x.lua", 0 }, { ".x.lua", 0 }, { ".lua", 0 }, { "docs/.x.lua", 0 }, { "docs/.git/x.lua", 0 }, { "x.lua/notes.txt", 0 }, { "maps/readme.txt", 0 }
};

static void t_strays(void)
{
  const char *path = strays[test_row()].path;
  game g;
  err e;
  char *z;
  bag_content(&g);
  {
    char full[300];
    (void)snprintf(full, sizeof full, "content/%s", path);
    /* macOS mostly takes Chargen.lua for chargen.lua, which is no stray. */
    if (file_exists(test_path(full))) { CHECK(strcmp(path, "Chargen.lua") == 0); return; }
    leave(full);
    CHECK(file_exists(test_path(full)));
  }
  e = game_open(&g);
  if (!strays[test_row()].named) { CHECK_OK(e); game_close(&g); return; }
  CHECK(e != ERR_OK);
  buf_add_c(&g.why, 0);
  for (z = g.why.data; *z; z++) CHECK((unsigned char)*z >= 32 || *z == '\n');
  CHECK_SEES(g.why.data, path);
  CHECK_SEES(g.why.data, "nothing loads this file");
  buf_free(&g.why);
}

/* So many of them, and folders that never end or cannot be read. */
static void t_stray_storm(void)
{
  game g;
  int i;
  char path[80];
  bag_content(&g);
  switch (test_row()) {
    case 0: for (i = 0; i < 3000; i++) { (void)sprintf(path, "content/x%d.lua", i); leave(path); } break;
    case 1: for (i = 0; i < 300; i++) { (void)sprintf(path, "content/f%d/x.lua", i); leave(path); } break;
    case 2: CHECK_OK(dir_make(at("docs"))); CHECK(symlink(".", at("docs/again")) == 0); break;
    case 3: CHECK_OK(dir_make(at("docs"))); CHECK(symlink("..", at("docs/up")) == 0); break;
    case 4: CHECK(mkfifo(at("pipe.lua"), 0600) == 0); CHECK_OK(dir_make(at("docs"))); CHECK(mkfifo(at("docs/pipe.lua"), 0600) == 0); break;
    case 5: CHECK(symlink("nowhere.lua", at("gone.lua")) == 0); CHECK(symlink("nowhere", at("docs")) == 0); break;
    case 6: CHECK_OK(dir_make(at("maps"))); CHECK(symlink("maps", at("karten")) == 0); break;
    default: CHECK(symlink("objects", at("things")) == 0); break;
  }
  if (game_open(&g) == ERR_OK) { CHECK(test_row() == 4 || test_row() == 5); game_close(&g); return; }
  CHECK(test_row() < 4 || test_row() > 5);
  CHECK(g.why.len > 0 && g.why.len < 10000);
  buf_free(&g.why);
}

/* They are found when everything is loaded again, too, and what runs goes on. */
static void t_stray_later(void)
{
  game g;
  client a;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  leave("content/command/fly.lua");
  expect(&g, &a, "@script reload all", "command/fly.lua");
  CHECK(client_saw(&a, "nothing loads this file"));
  expect(&g, &a, "count", "coins 3");
  expect(&g, &a, "@script reload commands/count.lua", "is running");
  hide("command/fly.lua");
  expect(&g, &a, "@script reload all", "is running");
  expect(&g, &a, "count", "coins 3");
  client_close(&a);
  game_close(&g);
}

static void t_load_sweep(void)
{
  stage g;
  err e;
  TRY(stage_open(&g), done);
  stage_file(&g, "objects/floor.lua", "object { id = 'floor' }");
  stage_file(&g, "objects/a/x.lua", "object { id = 'x' }");
  stage_file(&g, "commands/a/b/go.lua", "local u = use('lib/a/l') function cmd_go(pc) pc:tell(u.f()) end");
  stage_file(&g, "lib/a/l.lua", "function f() return 'Yes.' end");
  stage_file(&g, "maps/a/m.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', 'x' } }, rows = { '..' } }");
  e = script_load(g.s, NULL, 1, &g.problems);
  if (e == ERR_OK) e = script_maps_try(g.s, &g.problems);
  if (e != ERR_OK) CHECK(test_sweeping());
done:
  stage_close(&g);
}

/* Trying all maps ---------------------------------------------------------- */

#define DOT "legend = { ['.'] = 'floor' }, rows = { '.' } }"
static const struct { const char *path, *text, *problem; } maps[] = {
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, " DOT, NULL }, { "maps/a/b/x.lua", "map { origin = { x = 0, y = 0 }, " DOT, NULL },
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', 'thing', { 'bag', count = 3 }, 'rat' } }, rows = { '.....', '.....' } }", NULL },
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', 'angry' } }, rows = { '..' } }", NULL },      /* undone alone, as always */
  { "maps/a/x.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'watr' }, rows = { '.' } }", "maps/a/x.lua: row 1, column 1: there is no object 'watr'" },
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', 'nothing' } }, rows = { '.' } }", "there is no object 'nothing'" },
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, region = 'nowhere', " DOT, "there is no region 'nowhere'" },
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '.?' } }", "is not in the legend" },
  { "maps/x.lua", "map { origin = { x = 8388607, y = 0 }, legend = { ['.'] = 'floor' }, rows = { '..' } }", "over the edge of the world" },
  { "maps/x.lua", "map { origin = { x = 0 }, " DOT, "origin" }, { "maps/x.lua", "map {}", "origin" }, { "maps/x.lua", "", "there is no map { } in this file" }, { "maps/x.lua", "map {", "maps/x.lua" },
  { "maps/x.lua", "while true do end", "maps/x.lua: stopped: " }, { "maps/x.lua", "error({})", "maps/x.lua" }, { "maps/x.lua", "\033Lua", "maps/x.lua" }, { "maps/x.lua", "object { id = 'x' }", "maps/x.lua" },
  { "maps/x.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = { 'floor', 'chain' } }, rows = { '.' } }", "x: nothing was changed: " },
  { "maps/x.lua", "local r = ('.'):rep(900) local t = {} for i = 1, 900 do t[i] = r end map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'floor' }, rows = t }", "too large to import at once" },
  { "maps/all.lua", "map { origin = { x = 0, y = 0 }, " DOT, "no map may be called 'all'" }, { "maps/a/all.lua", "map { origin = { x = 0, y = 0 }, " DOT, "no map may be called 'all'" },
  { "maps/X.lua", "map { origin = { x = 0, y = 0 }, " DOT, NAMES }, { "maps/a/ok.lua", "map { origin = { x = 9, y = 9 }, " DOT, "maps/ok.lua: maps/a/ok.lua is called 'ok' too" }
};

static void t_try(void)
{
  const char *problem = maps[test_row()].problem;
  stage g;
  err e;
  without_players(&g);
  mem_set_limit(MEM_UNDO, 33554432);
  stage_file(&g, "objects/angry.lua", "object { id = 'angry' } listen { activity = 'create', scope = 'self', handler = 'h' } function h() error('no') end");
  stage_file(&g, "objects/chain.lua", "object { id = 'chain' } listen { activity = 'create', scope = 'self', handler = 'h' } function h(self) self.location:create('chain') end");
  stage_file(&g, "maps/ok.lua", "map { origin = { x = 100, y = 100 }, " DOT);
  stage_file(&g, maps[test_row()].path, maps[test_row()].text);
  CHECK_OK(load_all(&g, IN_OBJECTS));
  buf_clear(&g.problems);
  e = script_maps_try(g.s, &g.problems);
  buf_add_c(&g.problems, 0);
  if (problem) { CHECK_SEES(g.problems.data, problem); CHECK(e != ERR_OK); CHECK(!strstr(g.problems.data, "100, 100")); }
  else { if (e != ERR_OK) fprintf(stderr, "  %s", g.problems.data); CHECK_OK(e); CHECK_TEXT(g.problems.data, ""); }
  g.problems.len--;
  stage_close(&g);
}

/* Hundreds of bad maps: there is an end to what is told. */
static void t_try_many(void)
{
  stage g;
  char path[80];
  int i;
  without_players(&g);
  for (i = 0; i < 400; i++) { (void)sprintf(path, "maps/f%d/m%d.lua", i % 9, i); stage_file(&g, path, "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'watr' }, rows = { '.' } }"); }
  CHECK_OK(load_all(&g, IN_OBJECTS));
  buf_clear(&g.problems);
  CHECK(script_maps_try(g.s, &g.problems) != ERR_OK);
  buf_add_c(&g.problems, 0);
  CHECK_SEES(g.problems.data, "The other maps were not looked at.");
  CHECK(strlen(g.problems.data) < 12000);
  stage_close(&g);
}

/* A world larger than memory is tried in parts. */
static void t_try_large(void)
{
  stage g;
  char path[80], text[400];
  int i;
  without_players(&g);
  mem_set_limit(MEM_WORLD, 8 * 1048576);
  for (i = 0; i < 6; i++) {
    (void)sprintf(path, "maps/m%d.lua", i);
    (void)sprintf(text, "local r = ('.'):rep(320) local t = {} for i = 1, 320 do t[i] = r end map { origin = { x = %d, y = 1000 }, legend = { ['.'] = 'floor' }, rows = t }", i * 320);
    stage_file(&g, path, text);
  }
  CHECK_OK(load_all(&g, IN_OBJECTS));
  buf_clear(&g.problems);
  if (script_maps_try(g.s, &g.problems) != ERR_OK) { buf_add_c(&g.problems, 0); fprintf(stderr, "  %s", g.problems.data); CHECK(0); }
  CHECK(mem_used(MEM_WORLD) < 7 * 1048576);
  mem_set_limit(MEM_WORLD, 0);
  stage_close(&g);
}

/* The first start ---------------------------------------------------------- */

#define FLAG "SELECT coalesce((SELECT value FROM meta WHERE key = 'first_import'), -1)"

/* Six maps, of which not even three fit into memory together. */
static void large_content(game *g)
{
  char path[80], text[400];
  int i;
  bag_content(g);
  g->cfg.v[CFG_WORLD_MEMORY_MB] = 8;
  for (i = 0; i < 6; i++) {
    (void)sprintf(path, "maps/f%d/m%d.lua", i % 2, i);
    (void)sprintf(text, "local r = ('.'):rep(319) .. 'c' local t = {} for i = 1, 320 do t[i] = r end map { origin = { x = %d, y = 1000 }, legend = { ['.'] = 'floor', c = { 'floor', 'coin' } }, rows = t }", i * 320);
    write_file(g, path, text);
  }
}

static void is_whole(game *g, unsigned long more)
{
  settle(g);
  CHECK_U(ask_db(g, "SELECT count(*) FROM map_placements"), 6 * 320);
  CHECK_U(total_of(g, "coin"), 6 * 320 + more);
  CHECK_U(ask_db(g, "SELECT count(DISTINCT map) FROM map_placements"), 6);
}

static void t_large(void)
{
  game g;
  large_content(&g);
  CHECK_OK(game_open(&g));
  CHECK(mem_used(MEM_WORLD) < 8 * 1048576);
  is_whole(&g, 0);
  CHECK_U(ask_db(&g, FLAG), 0);
  game_close(&g);
  CHECK_OK(game_open(&g));                                 /* and it does not begin again */
  is_whole(&g, 0);
  game_close(&g);
}

/* A small world is stored in one go, and says nothing about it. */
static void t_small(void)
{
  game g;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  settle(&g);
  CHECK(ask_db(&g, FLAG) == -1);
  game_close(&g);
}

/* A bad map in the middle: the start fails, and goes on where it was. */
static void t_large_bad(void)
{
  game g;
  int i;
  large_content(&g);
  write_file(&g, "maps/m4_bad.lua", "map { origin = { x = 0, y = 0 }, legend = { ['.'] = 'watr' }, rows = { '.' } }");
  for (i = 0; i < 2; i++) {
    CHECK(server_open(&g.v, &g.cfg, &g.why) != ERR_OK);
    buf_add_c(&g.why, 0);
    CHECK_SEES(g.why.data, "there is no object 'watr'");
    buf_clear(&g.why);
  }
  hide("maps/m4_bad.lua");
  CHECK_OK(game_open(&g));
  is_whole(&g, 0);
  CHECK_U(ask_db(&g, FLAG), 0);
  game_close(&g);
}

/* The power goes out while it imports, again and again. */
static void t_large_killed(void)
{
  game g;
  int tries = 0, status, done = 0;
  large_content(&g);
  while (!done && tries < 40) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
      if (server_open(&g.v, &g.cfg, &g.why) != ERR_OK) _exit(3);
      _exit(0);                                            /* open, but never closed */
    }
    time_sleep_ms(50 + (unsigned)test_below(200) * (unsigned)(tries + 1));
    (void)kill(pid, SIGKILL);
    CHECK(waitpid(pid, &status, 0) == pid);
    if (WIFEXITED(status)) { CHECK_U(WEXITSTATUS(status), 0); done = 1; }
    tries++;
  }
  CHECK_OK(game_open(&g));
  is_whole(&g, 0);
  game_close(&g);
}

/* The disk fails at some point. What was stored stays, and the next start ends it. */
static void t_large_disk(void)
{
  const unsigned long nth = (unsigned long)test_row() * 3 + 1;
  game g;
  err e;
  large_content(&g);
  fault_arm(FAULT_DB, nth * nth);
  fault_repeat(1);
  e = server_open(&g.v, &g.cfg, &g.why);
  fault_stop();
  if (e == ERR_OK) { is_whole(&g, 0); game_close(&g); return; }
  buf_clear(&g.why);
  CHECK_OK(game_open(&g));
  is_whole(&g, 0);
  game_close(&g);
}

/* A number that somebody wrote into the database does no harm. */
static void t_flag(void)
{
  static const char *const values_of[] = { "1", "-1", "9223372036854775807", "2" };
  char sql[200];
  game g;
  client a;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  settle(&g);
  (void)snprintf(sql, sizeof sql, "INSERT INTO meta VALUES('first_import', %s)", values_of[test_row()]);
  (void)ask_db(&g, sql);
  game_close(&g);
  CHECK_OK(game_open(&g));
  settle(&g);
  CHECK_U(ask_db(&g, FLAG), 0);
  plays(&g, &a, "anna");
  expect(&g, &a, "count", "coins 3 purse 1 bag 7.");
  client_close(&a);
  game_close(&g);
}

/* An admin and all maps ---------------------------------------------------- */

static void say_yes(game *g, client *c, const char *line, const char *effect, const char *then)
{
  expect(g, c, line, "Type yes to do it: ");
  if (!client_saw(c, effect)) { fprintf(stderr, "  %s: %.*s\n", line, (int)c->in.len, c->in.data); CHECK(0); }
  expect(g, c, "yes", then);
}

static void three_maps(game *g)
{
  bag_content(g);
  write_file(g, "maps/one.lua", "map { origin = { x = 0, y = 10 }, legend = { ['.'] = { 'floor', 'coin' } }, rows = { '..' } }");
}

static void more_maps(game *g)
{
  write_file(g, "maps/far/two.lua", "map { origin = { x = 0, y = 20 }, legend = { ['.'] = { 'floor', 'coin' } }, rows = { '...' } }");
  write_file(g, "maps/far/away/three.lua", "map { origin = { x = 0, y = 30 }, legend = { ['.'] = { 'floor', { 'coin', count = 10 } } }, rows = { '.' } }");
}

static void t_all(void)
{
  game g;
  client a;
  uint64_t coins;
  three_maps(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  more_maps(&g);
  coins = total_of(&g, "coin");
  expect(&g, &a, "@map list", "two");
  CHECK(client_saw(&a, "maps/far/two.lua") && client_saw(&a, "maps/far/away/three.lua") && client_saw(&a, "maps/one.lua"));
  expect(&g, &a, "@map check all", "All 4 maps are good.");
  CHECK(client_saw(&a, "objects placed: 3") && client_saw(&a, "placed before: 2"));
  settle(&g);
  CHECK_U(total_of(&g, "coin"), coins);
  say_yes(&g, &a, "@map import all", "again: m, one, three, two", "All 4 maps are imported.");
  settle(&g);
  CHECK_U(total_of(&g, "coin"), coins + 13);
  say_yes(&g, &a, "@map import all", "Imports 4 maps", "All 4 maps are imported.");
  settle(&g);
  CHECK_U(total_of(&g, "coin"), coins + 13);
  /* Moving a map places nothing again, whichever way it is named. */
  move("maps/far/two.lua", "maps/near/by/two.lua");
  say_yes(&g, &a, "@map import two", "placed before: 3", "objects placed: 0");
  say_yes(&g, &a, "@map import near/by/two", "placed before: 3", "objects placed: 0");
  expect(&g, &a, "@map check far/two", "maps/far/two.lua: there is no such file");
  CHECK_U(total_of(&g, "coin"), coins + 13);
  CHECK(ask_until(&g, "SELECT count(*) FROM audit WHERE action = '@map import' AND outcome = 'succeeded'", 4) == 4);
  client_close(&a);
  game_close(&g);
  CHECK_OK(game_open(&g));
  CHECK_U(total_of(&g, "coin"), coins + 13);
  game_close(&g);
}

/* One bad map spoils no other. */
static void t_all_but_one(void)
{
  game g;
  client a;
  uint64_t coins;
  three_maps(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  more_maps(&g);
  write_file(&g, "maps/n.lua", "map { origin = { x = 0, y = 40 }, legend = { ['.'] = { 'floor', 'watr' } }, rows = { '.' } }");
  write_file(&g, "maps/far/o.lua", "this is not {red}Lua");
  coins = total_of(&g, "coin");
  expect(&g, &a, "@map check all", "4 of 6 maps are good, and 2 not:");
  CHECK(client_saw(&a, "maps/n.lua: row 1, column 1: there is no object 'watr'") && client_saw(&a, "maps/far/o.lua"));
  say_yes(&g, &a, "@map import all", "Imports 6 maps", "4 of 6 maps are imported, and 2 not:");
  settle(&g);
  CHECK_U(total_of(&g, "coin"), coins + 13);
  CHECK(ask_until(&g, "SELECT count(*) FROM audit WHERE action = '@map import' AND outcome = 'failed'", 1) == 1);
  client_close(&a);
  game_close(&g);
}

/* What is asked first, and what cannot be asked at all. */
static void t_all_refused(void)
{
  static const struct { const char *path, *text, *says; } bad[] = {
    { "maps/A.lua", "map {}", "maps/A.lua: a file or folder name may only" }, { "maps/far/one.lua", "map {}", "is called 'one' too" }, { "maps/all.lua", "map {}", "no map may be called 'all'" },
    { "maps/a/b/c/d/e/f/g/h/i/x.lua", "map {}", DEEP }
  };
  game g;
  client a;
  size_t i;
  three_maps(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    write_file(&g, bad[i].path, bad[i].text);
    expect(&g, &a, "@map check all", bad[i].says);
    expect(&g, &a, "@map import all", bad[i].says);
    CHECK(!client_saw(&a, "Type yes"));
    expect(&g, &a, "@map list", bad[i].says);
    expect(&g, &a, "@map check m", i == 3 ? DEEP : "terrain to change: 0");     /* the others are not to blame */
    hide(bad[i].path);
  }
  CHECK(rmdir(at("maps/a/b/c/d/e/f/g/h/i")) == 0);
  /* While the question waits, a map comes: it is asked again. */
  expect(&g, &a, "@map import all", "Type yes to do it: ");
  more_maps(&g);
  expect(&g, &a, "yes", "Type yes to do it: ");
  CHECK(client_saw(&a, "three"));
  expect(&g, &a, "no", "Nothing was done.");
  CHECK(rename(at("maps"), at("elsewhere")) == 0);
  expect(&g, &a, "@map list", "There are no maps.");
  expect(&g, &a, "@map check all", "There are no maps.");
  expect(&g, &a, "@map import all", "There are no maps.");
  client_close(&a);
  game_close(&g);
}

/* Fifty maps take several ticks. In the middle of it something happens. */
enum { ADMIN_LEAVES, SCRIPTS_CHANGE, MAPS_GO, DISK_FAILS, SERVER_STOPS, TWO_AT_ONCE, PLAYERS_PLAY, IMPORTANT_OBJECT_GOES, IN_THE_MIDDLE };

static void t_in_the_middle(void)
{
  const int what = (int)(test_row() / 2), import = (int)(test_row() % 2);
  const char *order = import ? "@map import all" : "@map check all";
  game g;
  client a, b, c;
  char path[80], text[400];
  uint64_t coins;
  int i, seen;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  boss(&g, &c, "carl");
  plays(&g, &b, "anna");
  for (i = 0; i < 50; i++) {
    (void)sprintf(path, "maps/f%d/m%d.lua", i % 5, i);
    (void)sprintf(text, "local r = ('.'):rep(99) .. 'c' local t = {} for i = 1, 100 do t[i] = r end map { origin = { x = %d, y = 1000 }, legend = { ['.'] = 'floor', c = { 'floor', 'coin' } }, rows = t }", i * 100);
    write_file(&g, path, text);
  }
  settle(&g);
  coins = total_of(&g, "coin");
  if (import) expect(&g, &a, order, "Type yes to do it: ");
  buf_clear(&a.in);
  if (import) SEND(&a, "yes\r\n"); else { client_send(&a, order, strlen(order)); SEND(&a, "\r\n"); }
  if (import) for (i = 0; i < 2000 && total_of(&g, "coin") == coins; i++) server_round(g.v, 1); else rounds(&g, 2);
  if (import) CHECK(total_of(&g, "coin") > coins && total_of(&g, "coin") < coins + 5000);
  client_read(&a);
  CHECK(!client_saw(&a, "51 maps are"));
  switch (what) {
    case ADMIN_LEAVES: client_close(&a); break;
    case SCRIPTS_CHANGE: for (i = 0; i < 5; i++) CHECK_OK(script_load(server_admin(g.v)->scripts, NULL, 1, &g.why)); break;
    case MAPS_GO: CHECK(rename(at("maps"), at("elsewhere")) == 0); break;
    case DISK_FAILS:
      (void)ask_db(&g, "CREATE TRIGGER no_save BEFORE INSERT ON chunks BEGIN SELECT RAISE(ABORT, 'full'); END");
      store_hurry(server_store(g.v));
      break;
    case SERVER_STOPS:
      client_close(&a);
      client_close(&b);
      client_close(&c);
      game_close(&g);
      CHECK_OK(game_open(&g));                             /* whole maps, and the rest can follow */
      CHECK((total_of(&g, "coin") - coins) % 100 == 0);
      boss(&g, &a, "dora");
      if (import) {
        expect(&g, &a, order, "Type yes to do it: ");
        expect(&g, &a, "yes", "All 51 maps are imported.");
        settle(&g);
        CHECK_U(total_of(&g, "coin"), coins + 5000);
      } else expect(&g, &a, order, "All 51 maps are good.");
      client_close(&a);
      game_close(&g);
      return;
    case TWO_AT_ONCE:
      if (import) expect(&g, &c, order, "Type yes to do it: ");
      if (import) expect(&g, &c, "yes", "All 51 maps are imported."); else expect(&g, &c, order, "All 51 maps are good.");
      break;
    case IMPORTANT_OBJECT_GOES:
      hide("objects/coin.lua");
      hide("objects/bag.lua");
      write_file(&g, "chargen.lua", "function chargen() return { name = 'Eve', start = { x = 0, y = 0, z = 0 } } end");
      CHECK_OK(script_load(server_admin(g.v)->scripts, NULL, 1, &g.why));
      break;
    default:
      for (i = 0; i < 20; i++) expect(&g, &b, "more", "Now ");
  }
  for (i = 0, seen = 0; i < 6000 && !seen; i++) {
    server_round(g.v, 2);
    if (what == ADMIN_LEAVES) { seen = import ? total_of(&g, "coin") >= coins + 5000 : i > 500; continue; }
    client_read(&a);
    seen = client_saw(&a, "51 maps") || client_saw(&a, " must wait. ");
  }
  CHECK(seen);
  switch (what) {
    case MAPS_GO: case IMPORTANT_OBJECT_GOES: CHECK(client_saw(&a, " of 51 maps ") && client_saw(&a, " not:")); break;
    case DISK_FAILS:
      if (import) {
        CHECK(client_saw(&a, "Nothing can be stored at the moment, so the other "));
        (void)ask_db(&g, "DROP TRIGGER no_save");
        settle(&g);
        CHECK((total_of(&g, "coin") - coins) % 100 == 0);
        expect(&g, &a, order, "Type yes to do it: ");
        expect(&g, &a, "yes", "All 51 maps are imported.");
      }
      break;
    default: break;
  }
  if (what != IMPORTANT_OBJECT_GOES && what != MAPS_GO && import) { settle(&g); CHECK_U(total_of(&g, "coin"), coins + 5000 + (what == PLAYERS_PLAY ? 100 : 0)); }
  if (what == DISK_FAILS && !import) (void)ask_db(&g, "DROP TRIGGER no_save");
  if (what != IMPORTANT_OBJECT_GOES) expect(&g, &b, "count", what == PLAYERS_PLAY ? "coins 103 " : "coins 3 ");
  if (what != ADMIN_LEAVES) client_close(&a);
  client_close(&b);
  client_close(&c);
  game_close(&g);
}

/* More maps than fit into memory, for a server that runs. */
static void t_all_large(void)
{
  game g;
  client a, b;
  int i;
  bag_content(&g);
  g.cfg.v[CFG_WORLD_MEMORY_MB] = 8;
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  plays(&g, &b, "anna");
  for (i = 0; i < 6; i++) {
    char path[80], text[400];
    (void)sprintf(path, "maps/m%d.lua", i);
    (void)sprintf(text, "local r = ('.'):rep(319) .. 'c' local t = {} for i = 1, 320 do t[i] = r end map { origin = { x = %d, y = 1000 }, legend = { ['.'] = 'floor', c = { 'floor', 'coin' } }, rows = t }", i * 320);
    write_file(&g, path, text);
  }
  expect(&g, &a, "@map check all", "All 7 maps are good.");
  say_yes(&g, &a, "@map import all", "Imports 7 maps", "All 7 maps are imported.");
  expect(&g, &b, "count", "coins 3 purse 1 bag 7.");
  is_whole(&g, 10);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* So many that a question cannot name them all. */
static void t_all_many(void)
{
  game g;
  client a;
  int i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  for (i = 0; i < 400; i++) {
    char path[80], text[300];
    (void)sprintf(path, "maps/f%d/m%d.lua", i % 20, i);
    (void)sprintf(text, "map { origin = { x = %d, y = 100 }, legend = { ['.'] = 'floor' }, rows = { '.' } }", i);
    write_file(&g, path, text);
  }
  expect(&g, &a, "@map import all", "Imports 401 maps");
  CHECK(client_saw(&a, "and 301 more"));
  expect(&g, &a, "yes", "All 401 maps are imported.");
  expect(&g, &a, "q", "Choose 1-");
  client_close(&a);
  game_close(&g);
}

const test_case suite_folders[] = {
  { "tree", t_tree, 0 },
  { "deep", t_deep, 0 },
  { "loops", t_loops, T_ROWS(ARRAY_LEN(loops) * 3) },
  { "long_names", t_long_names, 0 },
  { "tree_moves", t_tree_moves, 0 },
  { "tree_sweep", t_tree_sweep, T_SWEEP },
  { "paths", t_paths, T_ROWS(ARRAY_LEN(paths) * PLACES) },
  { "twins", t_twins, T_ROWS(ARRAY_LEN(twins) * 2) },
  { "many_twins", t_many_twins, 0 },
  { "alias", t_alias, 0 },
  { "moved", t_moved, 0 },
  { "moved_lib", t_moved_lib, 0 },
  { "attacks", t_attacks, T_ROWS(ARRAY_LEN(attacks) * 2) },
  { "folder_goes", t_folder_goes, T_ROWS(3 * 5) },
  { "strays", t_strays, T_ROWS(ARRAY_LEN(strays)) },
  { "stray_storm", t_stray_storm, T_ROWS(8) },
  { "stray_later", t_stray_later, 0 },
  { "load_sweep", t_load_sweep, T_SWEEP },
  { "try", t_try, T_ROWS(ARRAY_LEN(maps)) },
  { "try_many", t_try_many, 0 },
  { "try_large", t_try_large, 0 },
  { "large", t_large, T_LONG },
  { "small", t_small, 0 },
  { "large_bad", t_large_bad, T_LONG },
  { "large_killed", t_large_killed, T_LONG },
  { "large_disk", t_large_disk, T_LONG | T_ROWS(8) },
  { "flag", t_flag, T_ROWS(4) },
  { "all", t_all, 0 },
  { "all_but_one", t_all_but_one, 0 },
  { "all_refused", t_all_refused, 0 },
  { "in_the_middle", t_in_the_middle, T_ROWS(IN_THE_MIDDLE * 2) },
  { "all_large", t_all_large, T_LONG },
  { "all_many", t_all_many, 0 },
  { NULL, NULL, 0 }
};
