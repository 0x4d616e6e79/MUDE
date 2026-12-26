/* SPDX-License-Identifier: GPL-2.0-only */
/* Administration: by those who may, and mostly by those who may not. */
#include <stdlib.h>
#include <sys/stat.h>
#define link link_in_unistd                    /* the world has a link of its own */
#include <unistd.h>
#undef link

#include "game.h"

#include "sqlite3.h"

#include "account.h"
#include "admin_int.h"
#include "db.h"
#include "fault.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "signin.h"

static const admin_command *const all[] = { help_commands, server_commands, people_commands, net_commands, world_commands, script_commands };

/* A line for each command, with words that fit it. */
static const admin_command *command_line(size_t i, char out[300])
{
  size_t t;
  for (t = 0; t < ARRAY_LEN(all); t++) {
    const admin_command *c;
    for (c = all[t]; c->noun; c++) {
      if (i-- > 0) continue;
      if (c->example) strcpy(out, c->example);
      else (void)snprintf(out, 300, "@%s%s%s", c->noun, c->verb ? " " : "", c->verb ? c->verb : "");
      return c;
    }
  }
  return NULL;
}

/* A line that asks nothing: everything is over when the answer is there. */
static void say_yes(game *g, client *c, const char *line, const char *effect, const char *then)
{
  expect(g, c, line, "Type yes to do it: ");
  if (!client_saw(c, effect)) { fprintf(stderr, "  %s: %.*s\n", line, (int)c->in.len, c->in.data); CHECK(0); }
  expect(g, c, "yes", then);
}

/* The password was given so long ago that it does not count any more. */
static void forget(game *g)
{
  size_t i;
  for (i = 0; i < server_net(g->v)->count; i++) if (visitor_of(server_net(g->v)->sessions[i])) visitor_of(server_net(g->v)->sessions[i])->proven_ms = 0;
}

/* Turns pages until the text is there. */
static void leaf(game *g, client *c, const char *line, const char *z)
{
  int i;
  expect(g, c, line, "");
  for (i = 0; i < 60; i++) {
    if (wait_either(g, c, z, "q to stop -- ") && client_saw(c, z)) return;
    expect(g, c, "", "");
  }
  fprintf(stderr, "  %s: %s is not on any page\n", line, z);
  CHECK(0);
}

static size_t running(const game *g)
{
  const admin *a = server_admin(g->v);
  const link *l;
  size_t n = 0;
  for (l = a->ops.next; l != &a->ops; l = l->next) n++;
  return n;
}

/* Until no command is on its way. */
static void finish(game *g)
{
  int i;
  for (i = 0; i < 2000 && running(g); i++) server_round(g->v, 2);
  CHECK(i < 2000);
}

static int64_t audited(game *g, const char *action, const char *outcome)
{
  char sql[200];
  settle(g);
  (void)snprintf(sql, sizeof sql, "SELECT count(*) FROM audit WHERE action LIKE '%s' AND outcome LIKE '%s'", action, outcome);
  return ask_db(g, sql);
}

/* It can be written again, and is tried again after a minute at the latest. */
static void audit_again(game *g)
{
  int i;
  for (i = 0; i < 5 && (i == 0 || server_admin(g->v)->log->failed); i++) {
    rounds(g, 20);                                         /* what failed before may not be known yet */
    time_test_advance_ms(70000);
    settle_log(g);
  }
  CHECK(!server_admin(g->v)->log->failed && !server_admin(g->v)->log->next);
}

static session *of(game *g, const char *name) { pc *p = player(g, name); CHECK(p != NULL && p->user != NULL); return p->user; }

/* What it is for ----------------------------------------------------------- */

static void t_server(void)
{
  game g;
  client a, b;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  leaf(&g, &a, "@help", "@audit [account] [action] [since]");
  leaf(&g, &a, "@help motd", "Market day!");
  expect(&g, &a, "@help nonsense", "no help about that");
  expect(&g, &a, "@status", "Last backup  never");
  leaf(&g, &a, "@stats", "Batches saved");
  expect(&g, &a, "@stats time", "Main loop, since the start");
  expect(&g, &a, "@save", "Everything is saved.");
  CHECK(!store_is_dirty(server_store(g.v)));
  expect(&g, &a, "@db check", "The database is good.");
  expect(&g, &a, "@motd set {bold}Market day!{/}\\nCome {{ all.", "Come { all.");
  expect(&g, &a, "@motd show", "Market day!\r\nCome { all.");
  sign_up(&g, &b, "bob");
  client_close(&b);
  arrive(&g, &b);
  expect(&g, &b, "bob", "Password: ");
  expect(&g, &b, PASS, "Choose 1-4: ");
  CHECK(client_saw(&b, "Market day!\r\nCome { all."));
  expect(&g, &a, "@motd clear", "is gone");
  expect(&g, &a, "@motd show", "There is no message");
  expect(&g, &a, "@say Hello {red}you{/}.", "[Server] Hello you.");
  CHECK(wait_for(&g, &b, "[Server] Hello you."));
  expect(&g, &a, "@who", "Time used");
  CHECK(client_saw(&a, "account_menu") && client_saw(&a, "Bob"));
  CHECK(audited(&g, "@%", "succeeded") == 4 && audited(&g, "@%", "started") == 0);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

static void t_people(void)
{
  game g;
  client a, b;
  char password[PASSWORD_MADE_MAX + 1], line[200];
  const char *p;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  forget(&g);
  /* A new account, with a password for one sign-in. */
  expect(&g, &a, "@account create alice", "Your password: ");
  expect(&g, &a, PASS, "sign-in:");
  CHECK(wait_for(&g, &a, "Choose 1-5: "));
  buf_add_c(&a.in, 0);
  p = strstr(a.in.data, "sign-in:");
  CHECK(p != NULL);
  for (p += 8; *p == ' ' || *p == '\r' || *p == '\n'; p++) { }
  CHECK(strlen(p) > 17);
  memcpy(password, p, 17);
  password[17] = 0;
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE name = 'Alice' AND level = 0 AND must_change = 1"), 1);
  (void)snprintf(line, sizeof line, "SELECT count(*) FROM audit WHERE target LIKE '%%%.5s%%'", password);
  CHECK_U(ask_db(&g, line), 0);
  arrive(&g, &b);
  expect(&g, &b, "alice", "Password: ");
  expect(&g, &b, password, "Your password was for one use only.");
  expect(&g, &b, PASS, "again: ");
  expect(&g, &b, PASS, "Choose 1-4: ");
  enter_new(&g, &b, "zara");
  expect(&g, &a, "@account show alice", "Characters");
  if (!client_saw(&a, "Zara") || !client_saw(&a, "signed in now")) { fprintf(stderr, "  %.*s\n", (int)a.in.len, a.in.data); CHECK(0); }
  /* No password now: it was given a moment ago. */
  say_yes(&g, &a, "@account level alice admin", "becomes an admin", "Done.");
  expect(&g, &b, "@status", "Running for");
  say_yes(&g, &a, "@account level alice player", "no longer an admin", "Done.");
  expect(&g, &b, "@status", "Unknown command.");
  say_yes(&g, &a, "@account rename alice carol", "is called Carol", "Done.");
  CHECK(wait_for(&g, &b, "Sign in as Carol"));
  expect(&g, &a, "@account note carol She likes {bold}tea.", "Done.");
  expect(&g, &a, "@account note carol", "She likes {bold}tea.");
  expect(&g, &a, "@account mute carol 2h Too loud", "Done.");
  CHECK(wait_for(&g, &b, "Reason: Too loud") && player(&g, "zara")->muted_until > time_wall_sec());
  expect(&g, &a, "@account show carol", "muted until");
  expect(&g, &a, "@account unmute carol", "Done.");
  CHECK(player(&g, "zara")->muted_until == 0);
  say_yes(&g, &a, "@account lock carol forever Spam", "its character leaves the world", "Done.");
  CHECK(wait_for(&g, &b, "has been locked"));
  client_close(&b);
  CHECK(player(&g, "zara") == NULL);
  expect(&g, &a, "@account list locked", "locked forever");
  CHECK(!client_saw(&a, "Boss"));
  say_yes(&g, &a, "@account unlock carol", "can sign in again", "Done.");
  expect(&g, &a, "@account unlock carol", "is not locked");
  expect(&g, &a, "@char list ara", "Zara");
  expect(&g, &a, "@char show zara", "#");
  CHECK(client_saw(&a, "coin x3") && client_saw(&a, "coin x7") && client_saw(&a, "purse"));
  say_yes(&g, &a, "@char rename zara yara", "is called Yara", "Done.");
  expect(&g, &a, "@char move yara 1 0 0", "Done.");
  sign_in(&g, &b, "carol");
  expect(&g, &b, "1", "Here you are.");
  expect(&g, &b, "where", "At 1.");
  expect(&g, &a, "@char move yara 0 0 0", "Done.");
  expect(&g, &b, "where", "At 0.");
  expect(&g, &a, "@char give yara coin 4", "Done.");
  expect(&g, &b, "count", "coins 7 ");
  (void)snprintf(line, sizeof line, "@char take yara #%lu", UL(player(&g, "yara")->body->first->by_id.id));
  say_yes(&g, &a, line, "Yara loses ", "Done.");
  say_yes(&g, &a, "@char transfer yara boss", "from the account Carol to the account Boss", "Done.");
  if (!wait_for(&g, &b, "given this character to another account") || !wait_for(&g, &b, "Choose 1-4: ")) { fprintf(stderr, "  %.*s\n", (int)b.in.len, b.in.data); CHECK(0); }
  expect(&g, &a, "@account show boss", "Yara");
  settle(&g);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM characters c JOIN accounts a ON a.account_id = c.account_id WHERE c.name = 'Yara' AND a.name = 'Boss'"), 1);
  say_yes(&g, &a, "@account delete carol", "with no characters", "Done.");
  CHECK(wait_for(&g, &b, "has been deleted"));
  client_close(&b);
  say_yes(&g, &a, "@char delete yara", "deleted for good", "Done.");
  settle(&g);
  CHECK(count_rows(&g, "accounts") == 1 && count_rows(&g, "characters") == 0 && count_rows(&g, "account_notes") == 0);
  CHECK(audited(&g, "@%", "started") == 0 && audited(&g, "@account delete", "succeeded") == 1);
  client_close(&a);
  game_close(&g);
}

/* An account goes with everything in it, also when its character is far from any memory. */
static void t_delete_full(void)
{
  game g;
  client a, b;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &b, "anna");
  expect(&g, &b, "quit", "Choose 1-5: ");
  expect(&g, &b, "2", "Your name? ");
  expect(&g, &b, "berta", "Here you are.\r\n> ");
  boss(&g, &a, "boss");
  CHECK_U(total_of(&g, "coin"), 20);
  forget(&g);
  expect(&g, &a, "@account delete anna", "with Anna and Berta and");
  expect(&g, &a, "yes", "Your password: ");
  expect(&g, &a, PASS, "Done.");
  CHECK(wait_for(&g, &b, "has been deleted"));
  settle(&g);
  CHECK(total_of(&g, "coin") == 0 && count_rows(&g, "characters") == 0 && count_rows(&g, "accounts") == 1);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

static void t_world(void)
{
  game g;
  client a, b;
  char line[200];
  uint64_t id;
  ref *r;
  bag_content(&g);
  write_file(&g, "objects/grass.lua", "object { id = 'grass', glyph = ',' }");
  write_file(&g, "objects/meadow.lua", "object { id = 'meadow' }");
  CHECK_OK(game_open(&g));
  write_file(&g, "maps/n.lua", "map { origin = { x = 0, y = 5 }, legend = { [','] = 'grass' }, rows = { ',,' } }");
  plays(&g, &b, "bob");
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@look", "Terrain");
  CHECK(client_saw(&a, "floor") && client_saw(&a, "Bob #"));
  expect(&g, &a, "@map list", "n");
  expect(&g, &a, "@map check n", "terrain to change: 2");
  say_yes(&g, &a, "@map import n", "terrain to change: 2", "terrain");
  expect(&g, &a, "@goto 1 5 0", "Done.");
  CHECK(player(&g, "boss")->at.y == 5);
  expect(&g, &a, "@summon bob", "Done.");
  CHECK(player(&g, "bob")->at.y == 5);
  expect(&g, &a, "@goto 0 0 0", "Done.");
  expect(&g, &a, "@goto bob", "Done.");
  expect(&g, &a, "@spawn coin 5 1 5 0", "Done.");
  expect(&g, &a, "@spawn coin 1 5 0", "Done.");
  expect(&g, &a, "@spawn purse here", "Done.");
  expect(&g, &a, "@look here", "coin x6");
  r = chunk_loaded(server_world(g.v), &player(&g, "boss")->at)->at[chunk_index(&player(&g, "boss")->at)]->first;
  while (r->obj != object_find(server_world(g.v), "purse", 5)) r = r->next;
  id = r->by_id.id;
  (void)snprintf(line, sizeof line, "@ref show #%lu", UL(id));
  expect(&g, &a, line, "Values of the object");
  (void)snprintf(line, sizeof line, "@ref set #%lu value 12", UL(id));
  expect(&g, &a, line, "purse { value = 12 }");
  (void)snprintf(line, sizeof line, "@ref set #%lu label \"a {red} one\"", UL(id));
  expect(&g, &a, line, "label = \"a {red} one\"");
  (void)snprintf(line, sizeof line, "@ref unset %lu label", UL(id));
  expect(&g, &a, line, "purse { value = 12 }\r\n");
  (void)snprintf(line, sizeof line, "@ref move #%lu bob", UL(id));
  expect(&g, &a, line, "Done.");
  expect(&g, &b, "count", "purse 1");                      /* its own is asked first, or this one */
  CHECK(container_root(world_ref(server_world(g.v), id)->in) == player(&g, "bob")->body);
  (void)snprintf(line, sizeof line, "@ref move #%lu 0 0 0", UL(id));
  expect(&g, &a, line, "Done.");
  (void)snprintf(line, sizeof line, "@ref delete #%lu", UL(id));
  say_yes(&g, &a, line, "This is deleted: ", "Done.");
  CHECK(world_ref(server_world(g.v), id) == NULL);
  expect(&g, &a, "@terrain set grass 0 0 0", "Done.");
  expect(&g, &a, "@region set meadow 0 0 0", "Done.");
  expect(&g, &a, "@look 0 0 0", "meadow");
  CHECK(client_saw(&a, "grass"));
  expect(&g, &a, "@object list co", "coin");
  expect(&g, &a, "@object show bag", "what it holds: 7 coin");
  expect(&g, &a, "@object find coin", "In the whole world: 26");
  expect(&g, &a, "@object delete coin", "Its script is loaded");
  expect(&g, &a, "@chunk list", "Locations with things");
  expect(&g, &a, "@chunk show 0 0 0", "Fullest locations");
  settle(&g);
  /* All of it is there after a new start. */
  client_close(&a);
  client_close(&b);
  server_close(g.v);
  CHECK_OK(game_open(&g));
  sign_in(&g, &a, "boss");
  expect(&g, &a, "@look 0 0 0", "meadow");
  CHECK(client_saw(&a, "grass"));
  client_close(&a);
  game_close(&g);
}

/* An object whose script is gone: found, emptied, forgotten, and its name is free again. */
static void t_forget_object(void)
{
  game g;
  client a;
  char path[600];
  bag_content(&g);
  write_file(&g, "objects/toy.lua", "object { id = 'toy' }");
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@char give me toy 2", "Done.");
  (void)snprintf(path, sizeof path, "%s/content/objects/toy.lua", g.cfg.base_dir);
  CHECK_OK(file_remove(path));
  expect(&g, &a, "@script reload all", "The new version is running");
  expect(&g, &a, "@char show me", "(script missing)");
  expect(&g, &a, "@char give me toy", "script of that object is missing");
  expect(&g, &a, "@object delete toy", "still 2 copies");
  { char line[80]; ref *r = player(&g, "boss")->body->first; while (r->obj->has_def) r = r->next;
    (void)snprintf(line, sizeof line, "@char take me %lu", UL(r->by_id.id)); say_yes(&g, &a, line, "Boss loses", "Done."); }
  say_yes(&g, &a, "@object delete toy", "forgets the object toy", "Done.");
  CHECK(object_find(server_world(g.v), "toy", 3) == NULL);
  settle(&g);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM objects WHERE name = 'toy'"), 0);
  expect(&g, &a, "@object show toy", "no object toy");
  write_file(&g, "objects/toy.lua", "object { id = 'toy' }");
  expect(&g, &a, "@script reload all", "The new version is running");
  expect(&g, &a, "@char give me toy 2", "Done.");
  client_close(&a);
  game_close(&g);
}

/* The check of this step: a broken script is found and mended while everybody plays on. */
static void t_broken_script(void)
{
  char line[80];
  game g;
  client a, b;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &b, "bob");
  boss_plays(&g, &a, "boss");
  /* It loads, but fails when it runs. */
  write_file(&g, "commands/count.lua", "command {}\nfunction cmd_count(pc)\n  pc:tell('coins ' .. nothing.at_all)\nend");
  expect(&g, &a, "@script check commands/count.lua", "No problems");
  expect(&g, &b, "count", "coins 3");
  expect(&g, &a, "@script reload commands/count.lua", "The new version is running");
  buf_clear(&b.in);
  SEND(&b, "count\r\n");
  rounds(&g, 20);
  client_read(&b);
  CHECK(!client_saw(&b, "nothing") && !client_saw(&b, "count.lua"));
  /* The admin finds it, */
  expect(&g, &a, "@status", "1 errors");
  expect(&g, &a, "@script list count", "commands/count.lua");
  expect(&g, &a, "@script errors commands/count.lua", "commands/count.lua:3:");
  expect(&g, &a, "@log script 5 count.lua", "count.lua:3:");
  /* takes it away, */
  say_yes(&g, &a, "@script disable commands/count.lua", "until it is enabled", "Done.");
  expect(&g, &b, "count", ">");
  expect(&g, &a, "@script list count", "disabled");
  /* makes a mistake, which changes nothing, */
  write_file(&g, "commands/count.lua", "command {}\nfunction cmd_count(pc)\n  pc:tell('coins')\n");
  expect(&g, &a, "@script check commands/count.lua", "It has problems:");
  expect(&g, &a, "@script reload commands/count.lua", "Nothing was changed.");
  expect(&g, &a, "@script reload all", "commands/count.lua");
  CHECK(client_saw(&a, "Nothing was changed."));
  expect(&g, &b, "more", "Now 2");
  /* and mends it. Nobody was disconnected. */
  write_file(&g, "commands/count.lua", "command {}\nfunction cmd_count(pc)\n  pc:tell('Everything is good.')\nend");
  expect(&g, &a, "@script reload commands/count.lua", "The new version is running");
  expect(&g, &b, "count", "Everything is good.");
  expect(&g, &a, "@audit boss script", "@script reload");
  expect(&g, &a, "@script trace bob 60", "For 60 seconds");
  expect(&g, &b, "away", "Moved.");
  if (!wait_for(&g, &a, "* fact enter of #") || !client_saw(&a, "nobody listens")) { fprintf(stderr, "  %.*s\n", (int)a.in.len, a.in.data); CHECK(0); }
  /* By number as well, and only of what is there. */
  (void)sprintf(line, "@script trace #%lu 60", UL(player(&g, "bob")->body->first->by_id.id));
  expect(&g, &a, line, "For 60 seconds");
  expect(&g, &a, "@script trace 999999 60", "no ");
  expect(&g, &a, "@script trace # 60", "#");
  expect(&g, &a, "@script trace bob 0", "1 to 3600");
  expect(&g, &a, "@script trace nobody 60", "nobody");
  CHECK(server_net(g.v)->count == 2 && !a.eof && !b.eof);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* Those who may not -------------------------------------------------------- */

static int stops, stop_code;
static void count_stop(void *ctx, int code) { (void)ctx; stops++; stop_code = code; }

/* Neither a command nor an entry of one, whatever was typed. */
static void nothing_happened(game *g)
{
  settle(g);
  CHECK(running(g) == 0 && !server_admin(g->v)->stopping && stops == 0);
  CHECK_U(ask_db(g, "SELECT count(*) FROM audit WHERE action LIKE '@%'"), 0);
}

/* Every command, typed by a player at every step of the way in. */
static void t_outsiders(void)
{
  static const char *const names[] = { "login", "sign_up", "password", "menu", "delete", "chargen", "playing", "question" };
  game g;
  client c;
  char line[300];
  int64_t accounts;
  size_t i, step;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  plays(&g, &c, "alice");                                  /* whom the examples are about */
  client_close(&c);
  plays(&g, &c, "bob");
  expect(&g, &c, "quit", "Choose 1-5: ");
  settle(&g);
  accounts = count_rows(&g, "accounts");
  for (step = 0; step < ARRAY_LEN(names); step++) {
    for (i = 0; command_line(i, line); i++) {
      const char *answer = "Unknown command.";
      time_test_advance_ms(step < 3 ? 3600000 : 1000);
      if (step < 3) {
        client_close(&c);
        arrive(&g, &c);
        if (step == 0) answer = ": ";
        if (step == 1) { expect(&g, &c, "new", "Name for"); answer = "Name for your account"; }
        if (step == 2) { expect(&g, &c, "bob", "Password: "); answer = "do not belong together"; }
      } else if (i == 0) {
        if (step == 3) { client_close(&c); time_test_advance_ms(7200001); sign_in(&g, &c, "bob"); }
        if (step == 4) expect(&g, &c, "3", "keep them all: ");
        if (step == 5) { expect(&g, &c, "", "Choose 1-5: "); expect(&g, &c, "2", "Your name? "); }
        if (step == 6) { hang_up(&g, &c); sign_in(&g, &c, "bob"); expect(&g, &c, "1", "Here you are."); }
        if (step == 7) { expect(&g, &c, "later", ">"); seconds(&g, 3); CHECK(wait_for(&g, &c, "Who? ")); }
      }
      if (step == 5) answer = "Your name? ";
      buf_clear(&c.in);
      client_send(&c, line, strlen(line));
      SEND(&c, "\r\n");
      if (!wait_for(&g, &c, answer)) { fprintf(stderr, "  %s: %s: %.*s\n", names[step], line, (int)c.in.len, c.in.data); CHECK(0); }
      CHECK(!client_saw(&c, "Usage") && !client_saw(&c, "admin"));
      CHECK(running(&g) == 0);
      if (step >= 3) CHECK(!c.eof);
    }
    CHECK(i > 70);
    nothing_happened(&g);
  }
  CHECK(player(&g, "bob") != NULL && count_rows(&g, "accounts") == accounts);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE level <> 0 OR locked_until <> 0 OR muted_until <> 0"), 0);
  /* Each try in the menu and during play is on record, without the words behind it. */
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'command' AND outcome = 'refused' AND account = 'Bob' AND target LIKE '@%'"), (step - 4) * i);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE target LIKE '%Alice%' OR target LIKE '% %' AND action = 'command'"), 0);
  client_close(&c);
  game_close(&g);
}

/* An admin on a line that others can read. */
static void t_insecure(void)
{
  game g;
  client a, b;
  char line[300];
  size_t i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  plays(&g, &b, "bob");
  boss_plays(&g, &a, "boss");
  of(&g, "boss")->secure = 0;
  for (i = 0; command_line(i, line); i++) { time_test_advance_ms(1000); expect(&g, &a, line, "need a secure"); CHECK(!client_saw(&a, "Usage")); }
  expect(&g, &a, "quit", "Choose 1-6: ");
  for (i = 0; command_line(i, line); i += 7) { time_test_advance_ms(1000); expect(&g, &a, line, "need a secure"); }
  nothing_happened(&g);
  CHECK(audited(&g, "admin command", "refused") > 70);
  /* The setting decides, at once. */
  server_admin(g.v)->cfg->v[CFG_ADMIN_REQUIRE_TLS] = 0;
  expect(&g, &a, "@status", "Running for");
  expect(&g, &a, "@account lock bob 1h", "Type yes");
  server_admin(g.v)->cfg->v[CFG_ADMIN_REQUIRE_TLS] = 1;        /* while it asks */
  expect(&g, &a, "yes", "need a secure");
  CHECK(player(&g, "bob") != NULL);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE locked_until <> 0"), 0);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* Somebody stops being an admin at every point of a command. */
static void t_demoted(void)
{
  game g;
  client a, b, c;
  int step;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  plays(&g, &c, "anna");
  boss_plays(&g, &b, "bob");
  forget(&g);
  expect(&g, &a, "@account create dora", "Your password: ");
  expect(&g, &a, PASS, "sign-in:");
  for (step = 0; step < 6; step++) {
    if (step == 0) { expect(&g, &b, "@session watch anna", "Your password: "); expect(&g, &b, PASS, "You see what"); expect(&g, &c, "more", "Now "); CHECK(wait_for(&g, &b, "| Now ")); }
    if (step == 1) expect(&g, &b, "@account lock anna 1h", "Type yes");
    if (step == 2) { visitor_of(of(&g, "bob"))->proven_ms = 0; expect(&g, &b, "@account create eve", "Your password: "); }
    if (step == 3) { visitor_of(of(&g, "bob"))->proven_ms = 0; expect(&g, &b, "@account delete anna", "Type yes"); expect(&g, &b, "yes", "Your password: "); }
    if (step == 4) expect(&g, &b, "@script trace anna 600", "you see every activity");
    say_yes(&g, &a, "@account level bob player", "no longer an admin", "Done.");
    CHECK(player(&g, "bob")->level == 0);
    buf_clear(&b.in);
    if (step == 0 || step == 4) { expect(&g, &c, "away", "Moved."); expect(&g, &c, "more", "Now "); rounds(&g, 10); client_read(&b); CHECK(!client_saw(&b, "Now ") && !client_saw(&b, "*")); }
    if (step == 1) expect(&g, &b, "yes", "Unknown command.");
    if (step == 2 || step == 3) expect(&g, &b, PASS, "Unknown command.");
    if (step == 5) expect(&g, &b, "@who", "Unknown command.");
    finish(&g);
    CHECK(!client_saw(&b, "sign-in:"));
    expect(&g, &b, "@status", "Unknown command.");
    say_yes(&g, &a, "@account level bob admin", "becomes an admin", "Done.");
    CHECK(server_net(g.v)->count == 3 && of(&g, "anna")->watcher == NULL);
  }
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE name = 'Eve' OR locked_until <> 0"), 0);
  /* Signing out ends it, too: the connection stays, the rights do not. */
  expect(&g, &b, "@session watch anna", "You see what");
  expect(&g, &b, "quit", "Choose 1-6: ");
  expect(&g, &b, "5", "signed out.");
  time_test_advance_ms(200);
  rounds(&g, 5);
  expect(&g, &c, "more", "Now ");
  rounds(&g, 5);
  client_read(&b);
  CHECK(!client_saw(&b, "| Now ") && of(&g, "anna")->watcher == NULL);
  client_close(&a);
  client_close(&b);
  client_close(&c);
  game_close(&g);
}

/* There is always somebody who can sign in and administer. */
static void t_last_admin(void)
{
  static const char *const lines[] = { "@account level boss player", "@account lock boss 7d", "@account lock boss forever", "@account delete boss" };
  static const char *const other[] = { "@account level bob player", "@account lock bob 1h", "@account delete bob" };
  game g;
  client a, b;
  size_t i;
  int n;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  boss(&g, &b, "bob");
  /* Not oneself, not even while there are others. */
  for (i = 0; i < ARRAY_LEN(lines); i++) expect(&g, &a, lines[i], "to your own account");
  CHECK(audited(&g, "@account%", "refused") == (int64_t)ARRAY_LEN(lines));
  /* Two who go for each other at one moment: whoever comes second is refused. Both ways round. */
  for (i = 0; i < 2 * ARRAY_LEN(other) - 1; i++) {
    int bob_first = (int)(i % 2);
    visitor_of(session_of_account(server_admin(g.v), 1))->proven_ms = visitor_of(session_of_account(server_admin(g.v), 2))->proven_ms = time_mono_ms();
    expect(&g, &a, other[i / 2], "Type yes");
    expect(&g, &b, lines[i == 4 ? 3 : i / 2], "Type yes");
    buf_clear(&a.in);
    buf_clear(&b.in);
    SEND(&a, "yes\r\n");
    SEND(&b, "yes\r\n");
    CHECK(server_net(g.v)->count == 2);
    both_here(server_net(g.v)->sessions[0], server_net(g.v)->sessions[1]);
    server_net(g.v)->turn = (size_t)(server_net(g.v)->sessions[0] == session_of_account(server_admin(g.v), 1) ? bob_first : !bob_first);
    rounds(&g, 40);
    finish(&g);
    client_read(&a);
    client_read(&b);
    CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE level >= 100 AND locked_until = 0"), 1);
    CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE level >= 100 AND locked_until = 0 AND name = 'Bob'"), bob_first);
    CHECK(wait_for(&g, bob_first ? &b : &a, "Done."));
    client_read(bob_first ? &a : &b);
    CHECK(!client_saw(bob_first ? &a : &b, "Done."));
    /* Everything as before. */
    (void)ask_db(&g, "UPDATE accounts SET level = 100, locked_until = 0");
    if (i == 4) break;
    client_close(&a);
    client_close(&b);
    for (n = 0; n < 1500 && server_net(g.v)->count > 0; n++) server_round(g.v, 2);
    sign_in(&g, &a, "boss");
    CHECK(wait_for(&g, &a, "Choose 1-5: "));
    sign_in(&g, &b, "bob");
    CHECK(wait_for(&g, &b, "Choose 1-5: "));
  }
  /* The one who is left. A locked admin does not count. */
  client_close(&b);
  sign_up(&g, &b, "carl");
  client_close(&b);
  (void)ask_db(&g, "UPDATE accounts SET level = 100, locked_until = -1 WHERE name = 'Carl'");
  for (i = 0; i < ARRAY_LEN(lines); i++) expect(&g, &a, lines[i], "to your own account");
  expect(&g, &a, "@account level carl player", "Type yes");
  expect(&g, &a, "yes", "Done.");
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE level >= 100"), 1);
  client_close(&a);
  game_close(&g);
}

/* The password check cannot be left out. */
static void t_password(void)
{
  static const char *const asks[] = { "@account create eve", "@account password anna", "@account level anna admin", "@account delete anna", "@char transfer anna boss",
    "@char delete anna", "@session watch anna", "@shutdown 0", "@restart 0", "@object delete coin" };
  static const char *const wrong[] = { "", "yes", "@status", "seven green teapots sin", "SEVEN GREEN TEAPOTS SING" };
  game g;
  client a, b;
  size_t i, k;
  bag_content(&g);
  g.cfg.v[CFG_SESSION_IDLE_SEC] = 100000000;
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  plays(&g, &b, "anna");
  write_file(&g, "objects/coin.lua", "object { id = 'coin' }");
  boss_plays(&g, &a, "boss");
  for (i = 0; i < ARRAY_LEN(asks); i++) {
    int asked = 0;
    time_test_advance_ms(7200001);
    for (k = 0; k < ARRAY_LEN(wrong); k++) {
      time_test_advance_ms(400000);
      buf_clear(&a.in);
      client_send(&a, asks[i], strlen(asks[i]));
      SEND(&a, "\r\n");
      if (!wait_either(&g, &a, ": ", "Its script is loaded")) { fprintf(stderr, "  %s: %.*s\n", asks[i], (int)a.in.len, a.in.data); CHECK(0); }
      if (client_saw(&a, "Its script")) break;
      if (client_saw(&a, "Type yes")) expect(&g, &a, "yes", "Your password: ");
      CHECK(client_saw(&a, "Your password: "));
      expect(&g, &a, wrong[k], "Nothing was done.");
      asked = 1;
    }
    CHECK(asked || i == ARRAY_LEN(asks) - 1);
  }
  finish(&g);
  CHECK(stops == 0 && !server_admin(g.v)->stopping && player(&g, "anna") != NULL && of(&g, "anna")->watcher == NULL);
  CHECK(count_rows(&g, "accounts") == 2 && ask_db(&g, "SELECT count(*) FROM accounts WHERE level > 0") == 1);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE must_change <> 0"), 0);
  CHECK(audited(&g, "@%", "refused") >= 40 && audited(&g, "@%", "succeeded") == 0);
  /* Right, for five minutes, on this session only. */
  time_test_advance_ms(7200001);
  expect(&g, &a, "@account create eve", "Your password: ");
  expect(&g, &a, PASS, "sign-in:");
  time_test_advance_ms(290000);
  rounds(&g, 2);
  expect(&g, &a, "@account create fay", "sign-in:");
  hang_up(&g, &a);
  sign_in(&g, &a, "boss");
  expect(&g, &a, "@account create gus", "sign-in:");       /* signing in is giving it */
  time_test_advance_ms(300001);
  rounds(&g, 2);
  expect(&g, &a, "@account create hal", "Your password: ");
  client_close(&a);
  finish(&g);
  CHECK_U(count_rows(&g, "accounts"), 5);
  client_close(&b);
  game_close(&g);
}

/* What is not on record does not happen, and what cannot be recorded as done is not done. */
static void t_no_audit(void)
{
  static const char *const lines[] = {
    "@account mute anna 1h", "@account note anna Something", "@account rename anna eve", "@account lock anna 1h", "@account level anna admin", "@account create gus",
    "@motd set Hello", "@maintenance on", "@ban add 192.0.2.0/24 1h", "@char move anna 1 0 0", "@char give anna coin", "@char rename anna eve", "@char delete anna",
    "@terrain set coin 0 0 0", "@spawn coin 5 0 0 0", "@goto 1 0 0", "@script reload all", "@account delete anna", "@region set coin", "@account password anna"
  };
  /* These store nothing, and without them nobody could look after it. */
  static const char *const work[][2] = {
    { "@say Hello", "Hello" }, { "@config set rate.cmd_per_sec 500", "Type yes" }, { "yes", "Done" }, { "@char show anna", "coin" }, { "@save", "saved" }, { "@shutdown 5", "Type yes" }, { "yes", "" },
    { "@shutdown cancel", "cancel" }, { "@session watch anna", "You see what" }, { "@session stop", "Done" }, { "@session hold anna 1m", "Done" }, { "@session release anna", "Done" }, { "@audit Boss", "sign-in" }
  };
  static const char *const later[] = { "@say", "@config set", "@char show", "@save", "@shutdown", "@shutdown cancel", "@session watch", "@session stop", "@session hold", "@session release", "@audit" };
  game g;
  client a, b;
  size_t i;
  int which;
  int64_t accounts;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  plays(&g, &b, "anna");
  boss_plays(&g, &a, "boss");
  accounts = count_rows(&g, "accounts");
  settle(&g);
  for (which = 0; which < 2; which++) {
    if (which == 0) (void)ask_db(&g, "CREATE TRIGGER no_audit BEFORE INSERT ON audit BEGIN SELECT RAISE(ABORT, 'full'); END");
    else {
      (void)ask_db(&g, "DROP TRIGGER no_audit");
      settle(&g);
      audit_again(&g);
      /* What was done without an entry has one now. */
      for (i = 0; i < ARRAY_LEN(later); i++) if (audited(&g, later[i], "succeeded") != 1) { fprintf(stderr, "  %s is on record %ld times, %ld entries\n", later[i], (long)audited(&g, later[i], "%"), (long)count_rows(&g, "audit")); CHECK(0); }
      CHECK(audited(&g, "@account%", "succeeded") == 0 && audited(&g, "@spawn", "succeeded") == 0 && audited(&g, "@%", "started") == 0);
      (void)ask_db(&g, "CREATE TRIGGER no_audit BEFORE UPDATE ON audit WHEN NEW.outcome = 'succeeded' BEGIN SELECT RAISE(ABORT, 'full'); END");
    }
    for (i = 0; i < ARRAY_LEN(lines); i++) {
      if (which == 1 && i == 9) break;                     /* the rest changes more than the database */
      time_test_advance_ms(1000);
      visitor_of(of(&g, "boss"))->proven_ms = time_mono_ms();
      buf_clear(&a.in);
      client_send(&a, lines[i], strlen(lines[i]));
      SEND(&a, "\r\n");
      if (!wait_either(&g, &a, "Type yes to do it: ", which ? "Nothing was changed" : "so nothing was done")) { fprintf(stderr, "  %s: %.*s\n", lines[i], (int)a.in.len, a.in.data); CHECK(0); }
      if (client_saw(&a, "Type yes")) expect(&g, &a, "yes", which ? "Nothing was changed" : "so nothing was done");
      finish(&g);
      CHECK(!client_saw(&a, "sign-in:"));
    }
    for (i = 0; which == 0 && i < ARRAY_LEN(work); i++) {
      time_test_advance_ms(1000);
      visitor_of(of(&g, "boss"))->proven_ms = time_mono_ms();
      expect(&g, &a, work[i][0], work[i][1]);
      if (!client_saw(&a, "Type yes")) finish(&g);
      if (client_saw(&a, "nothing was done")) { fprintf(stderr, "  refused: %s\n", work[i][0]); CHECK(0); }
    }
    CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE muted_until <> 0 OR locked_until <> 0 OR must_change <> 0 OR name NOT IN ('Anna', 'Boss')"), 0);
    CHECK(ask_db(&g, "SELECT count(*) FROM accounts WHERE level > 0") == 1 && count_rows(&g, "accounts") == accounts && count_rows(&g, "account_notes") == 0 && count_rows(&g, "bans") == 0);
    CHECK_U(ask_db(&g, "SELECT count(*) FROM settings"), 0);
    CHECK(player(&g, "anna") && player(&g, "anna")->at.x == 0 && player(&g, "anna")->muted_until == 0 && of(&g, "anna")->watcher == NULL && stops == 0);
    CHECK(!server_admin(g.v)->sn->closed && server_admin(g.v)->sn->motd[0] == 0 && server_net(g.v)->lim.ban_count == 0 && !server_admin(g.v)->stopping);
    CHECK_U(total_of(&g, "coin"), 20);
    CHECK(visitor_of(of(&g, "anna"))->acc->level == 0 && strcmp(visitor_of(of(&g, "anna"))->acc->name, "Anna") == 0);
    /* Players notice nothing. */
    expect(&g, &b, "count", "coins 3");
  }
  /* A change of the world is made in memory first. It is not lost, and the next one waits. */
  expect(&g, &a, "@char give anna coin", "cannot be stored at the moment");
  CHECK_U(total_of(&g, "coin"), 21);
  expect(&g, &a, "@char give anna coin", "so nothing was changed");
  expect(&g, &a, "@char delete anna", "so nothing was changed");
  expect(&g, &b, "more", "Now 2");
  (void)ask_db(&g, "DROP TRIGGER no_audit");
  settle(&g);
  expect(&g, &a, "@char give anna coin", "Done.");
  CHECK(audited(&g, "@char give", "succeeded") == 2 && total_of(&g, "coin") == 27);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* Scripts have no way in. */
static void t_from_lua(void)
{
  static const char *const files[][2] = {
    { "commands/@status.lua", "command {} function cmd_status(pc) pc:tell('mine') end" },
    { "commands/hack.lua", "command { aliases = { '@who' } } function cmd_hack(pc) pc:tell('mine') end" },
    { "commands/hack.lua", "command { name = '@who' } function cmd_hack(pc) pc:tell('mine') end" }
  };
  game g;
  client a, b;
  size_t i;
  bag_content(&g);
  write_file(&g, "commands/cheat.lua", "command {} function cmd_cheat(pc) local n = 0\n"
    "  local function try(f) if pcall(f) then n = n + 1 end end\n"
    "  try(function() pc.level = 100 end) try(function() pc:set('level', 100) assert(pc.level == 100) end) try(function() rawset(pc, 'level', 100) end)\n"
    "  try(function() getmetatable(pc).level = 100 end) try(function() pc.is_muted = false end) try(function() pc.name = 'Boss' end)\n"
    "  pc:tell('worked ' .. n .. ', level ' .. pc.level .. '.') end");
  write_file(&g, "commands/cheat2.lua", "command {} function cmd_cheat2(pc) local n = 0\n"
    "  pc:act('@shutdown 0') for _, f in ipairs{ 'run', 'command', 'do_command', 'execute', 'input' } do if pcall(function() pc[f](pc, '@shutdown 0') end) then n = n + 1 end end\n"
    "  pc:tell('@shutdown 0') pc:tell('\\r\\n@shutdown 0\\r\\n') pc:tell('worked ' .. n .. '.') end");
  write_file(&g, "commands/quiz.lua", "command {} function cmd_quiz(pc) pc:tell('Got ' .. pc:ask('Say: ', {})) end");
  write_file(&g, "commands/hide.lua", "command {} function cmd_hide(pc) pc:tell('Got ' .. #pc:ask('Secret: ', { secret = true })) end");
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  plays(&g, &b, "bob");
  boss_plays(&g, &a, "boss");
  expect(&g, &b, "cheat", "worked 0, level 0.");
  expect(&g, &a, "cheat", "worked 0, level 100.");
  expect(&g, &b, "cheat2", "worked 0.");
  expect(&g, &a, "cheat2", "worked 0.");
  CHECK(player(&g, "bob")->level == 0);
  /* A script that asks an admin gets its answer, and a command stays a command. */
  expect(&g, &a, "quiz", "Say: ");
  expect(&g, &a, "@status", "Running for");
  expect(&g, &a, "well", "Got well");
  expect(&g, &a, "hide", "Secret: ");
  expect(&g, &a, "@shutdown 0", "Got 11");
  for (i = 0; i < ARRAY_LEN(files); i++) {
    char path[600];
    write_file(&g, files[i][0], files[i][1]);
    expect(&g, &a, "@script reload all", "Nothing was changed.");
    expect(&g, &b, "@status", "Unknown command.");
    expect(&g, &a, "@who", "Time used");
    (void)snprintf(path, sizeof path, "%s/content/%s", g.cfg.base_dir, files[i][0]);
    CHECK_OK(file_remove(path));
  }
  settle(&g);
  CHECK(stops == 0 && !server_admin(g.v)->stopping);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action LIKE '@shutdown%'"), 0);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* Watching ----------------------------------------------------------------- */

static void t_watch(void)
{
  game g;
  client a, b, c;
  bag_content(&g);
  write_file(&g, "commands/hide.lua", "command {} function cmd_hide(pc) local s = pc:ask('Secret: ', { secret = true }) pc:tell('Got ' .. #s) end");
  CHECK_OK(game_open(&g));
  sign_up(&g, &b, "bob");
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@session watch boss", "That is your own session.");
  expect(&g, &a, "@session watch nobody", "Nobody called nobody is playing.");
  expect(&g, &a, "@session watch 99", "There is no session 99.");
  forget(&g);
  expect(&g, &a, "@session watch 1", "Your password: ");
  expect(&g, &a, PASS, "You see what session 1 sees");
  /* What is typed and what is seen, but nothing that is hidden. */
  buf_clear(&a.in);
  expect(&g, &b, "3", "password now: ");
  expect(&g, &b, PASS, "New password: ");
  expect(&g, &b, "a brand new password", "again: ");
  expect(&g, &b, "a brand new password", "is changed.");
  expect(&g, &b, "1", "Your name? ");
  expect(&g, &b, "bob", "Here you are.");
  expect(&g, &b, "hide", "Secret: ");
  expect(&g, &b, "hunter2 hunter2", "Got 15");
  expect(&g, &b, "say {bold}hey", ">");
  rounds(&g, 5);
  client_read(&a);
  CHECK(client_saw(&a, "< 3\r\n") && client_saw(&a, "< bob\r\n") && client_saw(&a, "| Here you are.") && client_saw(&a, "| Got 15") && client_saw(&a, "< say {bold}hey"));
  CHECK(!client_saw(&a, "teapots") && !client_saw(&a, "brand") && !client_saw(&a, "hunter2"));
  CHECK(audited(&g, "@session watch", "succeeded") == 1);
  /* A second admin watches the first; nothing goes in circles. */
  boss(&g, &c, "carl");
  forget(&g);
  expect(&g, &c, "@session watch bob", "Your password: ");
  expect(&g, &c, PASS, "Boss is watching this session.");
  expect(&g, &c, "@session watch boss", "You see what");
    { char line[60]; (void)snprintf(line, sizeof line, "@session watch %lu", UL(newest(&g)->id)); expect(&g, &a, line, "Your password: "); expect(&g, &a, PASS, "You see what"); }
  CHECK(of(&g, "bob")->watcher == NULL);
  buf_clear(&c.in);
  buf_clear(&a.in);
  expect(&g, &a, "look", "Here you are.");
  expect(&g, &c, "@who", "Time used");
  rounds(&g, 20);
  client_read(&a);
  client_read(&c);
  CHECK(a.in.len < 6000 && c.in.len < 6000);
  /* A one-time password is for one pair of eyes. */
  buf_clear(&c.in);
  expect(&g, &a, "@account create dora", "sign-in:");
  rounds(&g, 5);
  client_read(&c);
  CHECK(client_saw(&c, "< @account create dora") && !client_saw(&c, "good for one sign-in"));
  /* Either end may go at any time. */
  hang_up(&g, &c);
  CHECK(of(&g, "boss")->watcher == NULL);
  expect(&g, &a, "@session stop", "You are watching nobody.");
  expect(&g, &a, "@session watch bob", "You see what");
  expect(&g, &a, "@session stop", "Done.");
  expect(&g, &a, "@session watch bob", "You see what");
  hang_up(&g, &b);
  expect(&g, &a, "@session stop", "You are watching nobody.");
  sign_up(&g, &b, "eve");
  { char line[60]; (void)snprintf(line, sizeof line, "@session watch %lu", UL(newest(&g)->id)); expect(&g, &a, line, "You see what"); }
  hang_up(&g, &a);
  expect(&g, &b, "x", "Please type one of the numbers");
  client_close(&b);
  game_close(&g);
}

/* Sessions and bans -------------------------------------------------------- */

static void t_sessions(void)
{
  static const struct { int32_t colors; uint8_t utf8, reader, no_map; const char *want; } terminals[] = {
    { 0, 0, 0, 0, "colors none, no UTF-8\r\n" }, { 16, 1, 0, 0, "colors 16, UTF-8\r\n" }, { 256, 1, 1, 0, "colors 256, UTF-8, screen reader\r\n" }, { 1 << 24, 0, 1, 1, "colors all, no UTF-8, screen reader, no map" }
  };
  size_t i;
  game g;
  client a, b;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &b, "bob");
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@session show bob", "Terminal");
  expect(&g, &a, "@session show me", "Boss");
  for (i = 0; i < ARRAY_LEN(terminals); i++) {
    session *s = of(&g, "bob");
    s->caps.colors = terminals[i].colors;
    s->caps.utf8 = terminals[i].utf8;
    s->caps.reader = terminals[i].reader;
    s->caps.no_map = terminals[i].no_map;
    expect(&g, &a, "@session show bob", terminals[i].want);
  }
  expect(&g, &a, "@tell bob Come {bold}here{/}.", "Done.");
  CHECK(wait_for(&g, &b, "[Staff] Boss tells you: Come here."));
  expect(&g, &a, "@tell 1 hello", "Give the name of a character.");
  expect(&g, &a, "@session hold bob 1m", "Done.");
  buf_clear(&b.in);
  SEND(&b, "more\r\n");
  seconds(&g, 30);
  client_read(&b);
  CHECK(!client_saw(&b, "Now "));
  expect(&g, &a, "@session release bob", "Done.");
  CHECK(wait_for(&g, &b, "Now 2"));
  expect(&g, &a, "@session release bob", "not on hold");
  expect(&g, &a, "@session hold bob forever", "Done.");
  expect(&g, &a, "@session hold boss 1h", "That is your own session.");
  expect(&g, &a, "@session kick boss", "That is your own session.");
  expect(&g, &a, "@session kick bob {red}Enough{/}", "Done.");
  CHECK(wait_for(&g, &b, "Reason: {red}Enough{/}"));
  rounds(&g, 5);
  client_read(&b);
  CHECK(b.eof && player(&g, "bob") != NULL);               /* as after any lost connection */
  client_close(&b);
  /* Bans. Everybody here comes from one address, so none can be about that. */
  expect(&g, &a, "@ban add 127.0.0.1 1h", "Your own address");
  expect(&g, &a, "@ban add 0.0.0.0/0 1h", "Your own address");
  expect(&g, &a, "@ban add 127.0.0.0/8 forever", "Your own address");
  expect(&g, &a, "@ban add 300.1.1.1 1h", "That is no address");
  expect(&g, &a, "@ban add 192.0.2.0/33 1h", "That is no address");
  expect(&g, &a, "@ban add 192.0.2.7/24 soon", "is not a duration");
  expect(&g, &a, "@ban list", "Nobody is banned.");
  /* The admin sits somewhere else, and the others are thrown out. */
  sign_in(&g, &b, "bob");
  CHECK(net_addr_parse("192.0.2.9", 9, &of(&g, "boss")->addr));
  say_yes(&g, &a, "@ban add 127.0.0.1/8 1h Too {many} of you", "Nobody can connect from 127.0.0.0/8", "Done. 1 session disconnected.");
  CHECK(wait_for(&g, &b, "Your address has been banned."));
  client_close(&b);
  expect(&g, &a, "@ban list", "Too {many} of you");
  CHECK_OK(client_open(&b, server_port(g.v)));
  rounds(&g, 10);
  client_read(&b);
  CHECK(b.eof);
  client_close(&b);
  /* It outlives the server, and ends with the hour. */
  settle(&g);
  client_close(&a);
  server_close(g.v);
  CHECK_OK(game_open(&g));
  CHECK_OK(client_open(&b, server_port(g.v)));
  rounds(&g, 10);
  client_read(&b);
  CHECK(b.eof);
  client_close(&b);
  (void)ask_db(&g, "UPDATE bans SET until = 1000");
  server_close(g.v);
  CHECK_OK(game_open(&g));
  sign_in(&g, &a, "boss");
  expect(&g, &a, "@ban list", "Nobody is banned.");
  expect(&g, &a, "@ban remove 192.0.2.0/24", "is not banned");
  say_yes(&g, &a, "@ban add 192.0.2.77/24 forever", "192.0.2.0/24", "Done. 0 sessions disconnected.");
  say_yes(&g, &a, "@ban add 2001:db8::/32 7d", "2001:db8::/32", "Done.");
  expect(&g, &a, "@ban remove 192.0.2.1/24", "Done.");
  expect(&g, &a, "@ban list", "2001:db8::/32");
  CHECK(!client_saw(&a, "192.0.2") && count_rows(&g, "bans") == 2);
  client_close(&a);
  game_close(&g);
}

/* Maintenance, settings and the countdown ---------------------------------- */

static void t_maintenance(void)
{
  game g;
  client a, b, c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &b, "bob");
  boss(&g, &a, "boss");
  say_yes(&g, &a, "@maintenance on Back at {bold}eight{/}.", "only admins can sign in", "Done.");
  expect(&g, &b, "more", "Now 2");                         /* who plays goes on playing */
  arrive(&g, &c);
  expect(&g, &c, "new", "No new accounts can be made at the moment.");
  client_close(&c);
  client_close(&a);
  client_close(&b);
  settle(&g);
  server_close(g.v);
  CHECK_OK(game_open(&g));                                 /* it outlives the server */
  arrive(&g, &b);
  expect(&g, &b, "bob", "Password: ");
  expect(&g, &b, "a wrong password", "do not belong together");
  CHECK(!client_saw(&b, "eight"));
  expect(&g, &b, "bob", "Password: ");
  expect(&g, &b, PASS, "Back at eight.");
  CHECK(!client_saw(&b, "Welcome back"));
  client_close(&b);
  sign_in(&g, &a, "boss");
  expect(&g, &a, "@status", "only admins can sign in");
  say_yes(&g, &a, "@maintenance off", "Everybody can sign in", "Done.");
  sign_in(&g, &b, "bob");
  client_close(&a);
  client_close(&b);
  CHECK_U(count_rows(&g, "settings"), 0);
  game_close(&g);
}

static void t_settings(void)
{
  static const char *const bad[][2] = {
    { "@config set nothing.here 5", "There is no such setting." }, { "@config set rate.cmd_per_sec", "Usage: " }, { "@config set rate.cmd_per_sec 0", "rate.cmd_per_sec" },
    { "@config set rate.cmd_per_sec 99999999999999999999", "rate.cmd_per_sec" }, { "@config set rate.cmd_per_sec 5x", "rate.cmd_per_sec" },
    { "@config set net.port 4000", "cannot change while the server runs" }, { "@config set admin.require_tls maybe", "admin.require_tls" }
  };
  game g;
  client a;
  char path[600];
  size_t i;
  bag_content(&g);
  (void)snprintf(path, sizeof path, "%s/mud.conf.lua", g.cfg.base_dir);
  CHECK_OK(file_write_all(path, "return { rate = { cmd_per_sec = 7 }, net = { port = 4000 } }", sizeof "return { rate = { cmd_per_sec = 7 }, net = { port = 4000 } }" - 1));
  strcpy(g.cfg.path, path);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    expect(&g, &a, bad[i][0], bad[i][1]);
    CHECK(!client_saw(&a, "Type yes"));
    CHECK(server_admin(g.v)->cfg->v[CFG_RATE_CMD_PER_SEC] == 1000);
  }
  say_yes(&g, &a, "@config set rate.cmd_per_sec 900", "rate.cmd_per_sec: 1000 becomes 900", "Done.");
  expect(&g, &a, "@config get rate.cmd_per_sec", "rate.cmd_per_sec = 900");
  expect(&g, &a, "@config list rate.", "rate.cmd_burst");
  CHECK(!client_saw(&a, "net."));
  /* The file: all of it or nothing. What needs a restart is said, and stays. */
  expect(&g, &a, "@config reload", "rate.cmd_per_sec: 900 becomes 7");
  CHECK(client_saw(&a, "needs a restart"));
  expect(&g, &a, "no", "Nothing was done.");
  CHECK_OK(file_write_all(path, "return { rate = { cmd_per_sec = 8, cmd_burst = -5 } }", sizeof "return { rate = { cmd_per_sec = 8, cmd_burst = -5 } }" - 1));
  expect(&g, &a, "@config reload", "Nothing was changed.");
  CHECK(client_saw(&a, "rate.cmd_burst"));
  CHECK_OK(file_write_all(path, "return { rate = {", sizeof "return { rate = {" - 1));
  expect(&g, &a, "@config reload", "Nothing was changed.");
  CHECK_OK(file_write_all(path, "while true do end", sizeof "while true do end" - 1));
  expect(&g, &a, "@config reload", "Nothing was changed.");
  CHECK_OK(file_remove(path));
  expect(&g, &a, "@config reload", "Nothing was changed.");
  CHECK(server_admin(g.v)->cfg->v[CFG_RATE_CMD_PER_SEC] == 900);
  /* It is another by the time yes is typed. */
  CHECK_OK(file_write_all(path, "return { rate = { cmd_per_sec = 8 } }", sizeof "return { rate = { cmd_per_sec = 8 } }" - 1));
  expect(&g, &a, "@config reload", "900 becomes 8");
  CHECK_OK(file_write_all(path, "return { rate = { cmd_per_sec = 9 } }", sizeof "return { rate = { cmd_per_sec = 9 } }" - 1));
  expect(&g, &a, "yes", "900 becomes 9");
  expect(&g, &a, "yes", "Done.");
  CHECK(server_admin(g.v)->cfg->v[CFG_RATE_CMD_PER_SEC] == 9 && server_admin(g.v)->cfg->v[CFG_NET_PORT] == 0);
  client_close(&a);
  game_close(&g);
}

static void t_countdown(void)
{
  game g;
  client a, b;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  plays(&g, &b, "bob");
  boss(&g, &a, "boss");
  expect(&g, &a, "@shutdown", "Usage: @shutdown <minutes> [reason]");
  expect(&g, &a, "@shutdown -1", "is not a number from 0 to 1440");
  expect(&g, &a, "@shutdown 1441", "is not a number from 0 to 1440");
  expect(&g, &a, "@shutdown cancel", "There is no countdown to a shutdown.");
  forget(&g);
  expect(&g, &a, "@shutdown 5 New {bold}hardware{/}.", "2 people are signed in.");
  expect(&g, &a, "yes", "Your password: ");
  expect(&g, &a, PASS, "Done.");
  CHECK(wait_for(&g, &b, "The server stops in 5 minutes. New hardware."));
  expect(&g, &a, "@restart cancel", "There is no countdown to a restart.");
  buf_clear(&b.in);
  seconds(&g, 181);
  CHECK(wait_for(&g, &b, "in 2 minutes"));
  expect(&g, &a, "@shutdown cancel", "Done.");
  CHECK(wait_for(&g, &b, "goes on running."));
  seconds(&g, 200);
  CHECK(stops == 0);
  /* A second one replaces the first. */
  time_test_advance_ms(1);
  expect(&g, &a, "@shutdown 1", "Type yes");
  expect(&g, &a, "yes", ": ");
  if (client_saw(&a, "Your password: ")) expect(&g, &a, PASS, "Done.");
  expect(&g, &a, "@restart 1", "This replaces the countdown");
  expect(&g, &a, "yes", "Done.");
  buf_clear(&b.in);
  seconds(&g, 59);
  CHECK(wait_for(&g, &b, "in 10 seconds") && client_saw(&b, "in 30 seconds") && stops == 0);
  seconds(&g, 3);
  CHECK(stops == 1 && stop_code == RESTART_CODE);
  CHECK(wait_for(&g, &b, "restarts now"));
  seconds(&g, 10);
  CHECK(stops == 1);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* Backups ------------------------------------------------------------------ */

static unsigned backups_seen;
static char last_backup[80];
static err see(void *ctx, const char *name) { (void)ctx; backups_seen++; strcpy(last_backup, name); return ERR_OK; }

static unsigned count_backups(const game *g)
{
  char dir[600];
  (void)snprintf(dir, sizeof dir, "%s/backups", g->cfg.var_dir);
  backups_seen = 0;
  CHECK_OK(dir_each(dir, "", see, NULL));
  return backups_seen;
}

static err see_made(void *ctx, const char *name) { backups_seen += strncmp(name, ctx, strlen(ctx)) == 0; return ERR_OK; }

static void t_backup(void)
{
  game g, old;
  client a, b;
  char path[700], from[700];
  buffer why;
  char *data;
  size_t n;
  int i;
  bag_content(&g);
  g.cfg.v[CFG_DB_BACKUP_KEEP] = 3;
  CHECK_OK(game_open(&g));
  plays(&g, &b, "bob");
  boss(&g, &a, "boss");
  expect(&g, &a, "@backup list", "There are no backups yet.");
  /* While somebody plays and everything is being changed. */
  buf_clear(&a.in);
  SEND(&a, "@backup now\r\n");
  for (i = 0; i < 20; i++) expect(&g, &b, "more", "Now ");
  CHECK(wait_for(&g, &a, "The backup is ready: "));
  expect(&g, &a, "@backup list", "mud-");
  CHECK_U(count_backups(&g), 1);
  (void)snprintf(from, sizeof from, "%s/backups/%s", g.cfg.var_dir, last_backup);
  /* It is a whole game: another server starts from it. */
  memset(&old, 0, sizeof old);
  old.cfg = g.cfg;
  strcpy(old.cfg.var_dir, test_path("other"));
  CHECK_OK(dir_make(old.cfg.var_dir));
  (void)snprintf(path, sizeof path, "%s/mud.db", old.cfg.var_dir);
  CHECK_OK(file_read_all(from, 100000000, &data, &n));
  CHECK_OK(file_write_all(path, data, n));
  free(data);
  settle(&g);
  client_close(&a);
  client_close(&b);
  game_close(&g);
  buf_init(&old.why, MEM_GENERAL, 0);
  CHECK_OK(game_open(&old));
  sign_in(&old, &b, "bob");
  expect(&old, &b, "1", "Here you are.");
  expect(&old, &b, "count", "purse ");
  client_close(&b);
  game_close(&old);
  /* Only so many are kept, and what is no backup is left alone. */
  buf_init(&g.why, MEM_GENERAL, 0);
  CHECK_OK(game_open(&g));
  sign_in(&g, &a, "boss");
  expect(&g, &a, "@status", "Last backup  20");
  (void)snprintf(path, sizeof path, "%s/backups/mine.db", g.cfg.var_dir);
  CHECK_OK(file_write_all(path, "x", sizeof "x" - 1));
  (void)snprintf(path, sizeof path, "%s/backups/mud-20200101-000000.db.part", g.cfg.var_dir);
  CHECK_OK(file_write_all(path, "x", sizeof "x" - 1));
  for (i = 0; i < 4; i++) { time_test_advance_ms(2000); expect(&g, &a, "@backup now", "The backup is ready: "); }
  CHECK_U(count_backups(&g), 4);
  /* Every day by itself, and not more often. */
  seconds(&g, 70);
  settle(&g);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = '@backup now' AND outcome = 'succeeded'"), 5);
  n = (size_t)server_admin(g.v)->backup_at;
  time_test_advance_ms(86400000);
  rounds(&g, 5);
  for (i = 0; i < 1000 && server_admin(g.v)->backing_up; i++) server_round(g.v, 2);
  CHECK(server_admin(g.v)->backup_at >= (int64_t)n + 86000);
  n = (size_t)server_admin(g.v)->backup_at;
  seconds(&g, 100);
  CHECK((size_t)server_admin(g.v)->backup_at == n);
  client_close(&a);
  game_close(&g);
  buf_init(&why, MEM_GENERAL, 0);
  buf_free(&why);
}

/* The clock was wrong for some time: there are backups from years to come. They
 * keep neither the daily one from being made nor a new one from being kept. */
static void t_backup_clock(void)
{
  static const char *const names[] = {
    "mud-20200101-000000.db", "mud-20210101-000000.db", "mud-20980101-000000.db", "mud-20980102-000000.db", "mud-20980103-000000.db", "mud-20980104-000000.db", "mud-99991231-235959.db"
  };
  static const char *const others[] = { "mud-20981301-000000.db", "mud-00000000-000000.db", "mud-20980101-000000.db.old", "mud-2098010a-000000.db", "mud.db", "mud-20980101_000000.db" };
  const unsigned later = (unsigned)test_row();             /* so many of those from the future */
  game g;
  client a;
  char path[700], made[80];
  unsigned i, k;
  game_config(&g);
  small_content(&g);
  g.cfg.v[CFG_DB_BACKUP_KEEP] = 3;
  (void)snprintf(path, sizeof path, "%s/backups", g.cfg.var_dir);
  CHECK_OK(dir_make(g.cfg.var_dir));
  CHECK_OK(dir_make(path));
  for (i = 0; i < 2 + later; i++) { (void)snprintf(path, sizeof path, "%s/backups/%s", g.cfg.var_dir, names[i]); CHECK_OK(file_write_all(path, "x", 1)); }
  for (i = 0; i < ARRAY_LEN(others); i++) { (void)snprintf(path, sizeof path, "%s/backups/%s", g.cfg.var_dir, others[i]); CHECK_OK(file_write_all(path, "x", 1)); }
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  CHECK_U(count_backups(&g), 2 + later + ARRAY_LEN(others));
  seconds(&g, 70);                                         /* the daily one is due, whatever the names say */
  for (i = 0; i < 2000 && (server_admin(g.v)->backing_up || !server_admin(g.v)->backup_tried); i++) server_round(g.v, 2);
  for (k = 0; k < 6; k++) {
    int64_t at = server_admin(g.v)->backup_at;
    wall_date d;
    CHECK(at > 0 && at <= time_wall_sec());
    time_utc(at, &d);
    (void)snprintf(made, sizeof made, "mud-%04d%02d%02d-", d.year, d.month, d.day);
    (void)snprintf(path, sizeof path, "%s/backups", g.cfg.var_dir);
    backups_seen = 0;
    CHECK_OK(dir_each(path, ".db", see_made, made));
    if (backups_seen != (k + 1 < 3 ? k + 1 : 3)) { fprintf(stderr, "  after %u: %u of today are kept\n", k + 1, backups_seen); CHECK(0); }
    CHECK_U(count_backups(&g), 3 + ARRAY_LEN(others));
    time_test_advance_ms(2000);
    expect(&g, &a, "@backup now", "The backup is ready: ");
  }
  client_close(&a);
  game_close(&g);
}

static int times_seen(const client *c, const char *z)
{
  size_t len = strlen(z), i;
  int n = 0;
  for (i = 0; i + len <= c->in.len; i++) n += memcmp(c->in.data + i, z, len) == 0;
  return n;
}

/* It does not work, and nobody can miss that. */
static void t_backup_fails(void)
{
  game g;
  client a;
  int i;
  char path[600];
  bag_content(&g);
  (void)snprintf(path, sizeof path, "%s", g.cfg.var_dir);
  CHECK_OK(dir_make(path));
  (void)snprintf(path, sizeof path, "%s/backups", g.cfg.var_dir);
  CHECK_OK(file_write_all(path, "in the way", sizeof "in the way" - 1));
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  expect(&g, &a, "@backup now", "The backup failed: ");
  expect(&g, &a, "@status", "the last try failed: ");
  buf_clear(&a.in);
  for (i = 0; i < 5; i++) {                                /* nothing is thrown away: the message comes when it wants */
    int n;
    time_test_advance_ms(900000);
    SEND(&a, "@motd show\r\n");
    for (n = 0; n < 1500 && times_seen(&a, "message of the day") <= i; n++) { server_round(g.v, 2); client_read(&a); }
    CHECK(n < 1500);
  }
  CHECK(wait_for(&g, &a, "The daily backup failed: "));
  CHECK(audited(&g, "@backup now", "failed") == 1);
  CHECK_OK(file_remove(path));
  expect(&g, &a, "@backup now", "The backup is ready: ");
  expect(&g, &a, "@status", "Last backup  20");
  CHECK(!client_saw(&a, "failed"));
  client_close(&a);
  game_close(&g);
}

/* Whatever is typed -------------------------------------------------------- */

/* An admin who types any words behind any command, in any order, and goes away in between. */
static void t_garbage(void)
{
  static const char *const words[] = { "boss", "anna", "bob", "me", "here", "coin", "purse", "bag", "floor", "#1", "1", "0", "-1", "2", "3", "7d", "forever", "30m", "0m", "999999d", "admin", "player",
    "locked", "unseen", "all", "commands/look.lua", "../look.lua", "m", "value", "{bold}x{/}", "{", "\"", "%s%n", "99999999999999999999", "18446744073709551615", "4611686018427387904", "#13835058055282163712",
    "-2147483648", "1048576", "192.0.2.0/24", "::/0", "::", "rate.cmd_burst", "db.save_ms", "true", "*", "'", "\xc3\xa9", "\xff", "nobody", "zara", "eve", "carl", "yes", "cancel", "", "1e999", "nan", "." };
  game g;
  client c[3];
  char line[1200], verb[300];
  size_t i, k, n, count = 0, commands = 0, fresh = 0;
  static const char *const names[] = { "boss", "anna", "bob" };
  bag_content(&g);
  g.cfg.v[CFG_SESSION_IDLE_SEC] = 100000000;
  while (command_line(commands, line)) commands++;
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  boss_plays(&g, &c[0], names[0]);
  boss_plays(&g, &c[1], names[1]);
  plays(&g, &c[2], names[2]);
  for (i = 0; i < 3000; i++) {
    client *me = &c[test_below(2)];
    if (test_below(300) == 0 || me->eof) {
      /* Away in the middle of anything, and another one comes: the last may be deleted, renamed or locked. */
      char name[8];
      (void)snprintf(name, sizeof name, "adm%c%c", (char)('a' + fresh / 26), (char)('a' + fresh % 26));
      fresh++;
      client_close(me);
      time_test_advance_ms(7200001);                       /* some passwords were wrong */
      time_sleep_ms(2);                                    /* the other's last line may be on its way */
      rounds(&g, 3);
      server_admin(g.v)->sn->closed = 0;
      for (k = 0; k < CFG_COUNT; k++) if (!config_needs_restart((config_id)k)) server_admin(g.v)->cfg->v[k] = g.cfg.v[k];
      boss_plays(&g, me, name);
      continue;
    }
    if (test_below(6) == 0) { if (test_below(2)) SEND(me, "yes\r\n"); else SEND(me, PASS "\r\n"); }
    (void)command_line(test_below(commands), verb);
    /* The noun and the verb, then anything; or the example, with a word changed. */
    for (n = 0, k = 0; verb[n] && k < 2; n++) if (verb[n] == ' ') k++;
    if (test_below(3)) verb[n] = 0;
    strcpy(line, verb);
    for (k = test_below(6); k > 0; k--) { strcat(line, test_below(20) ? " " : "  "); strcat(line, words[test_below(ARRAY_LEN(words))]); }
    client_send(me, line, strlen(line));
    SEND(me, "\r\n");
    time_test_advance_ms(test_below(2000));
    rounds(&g, 1 + (unsigned)test_below(3));
    client_read(me);
    buf_clear(&me->in);
    client_read(&c[2]);
    buf_clear(&c[2].in);
    count++;
    if (i % 500 == 0) { char why[200]; if (!world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  %s: %s\n", line, why); CHECK(0); } }
  }
  CHECK(count > 2000);
  time_test_advance_ms(130000);
  rounds(&g, 5);
  finish(&g);
  settle(&g);
  CHECK(ask_db(&g, "SELECT count(*) FROM audit WHERE action LIKE '@%' AND outcome = 'succeeded'") > 100);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE target LIKE '%teapots%'"), 0);
  for (i = 0; i < 3; i++) client_close(&c[i]);
  game_close(&g);
}

/* Every command with one hostile word in every place, asked and agreed to. */
static const char *const hostile_words[] = {
  "", "0", "-1", "99999999999999999999", "1e999", "%n%s%x", "{bold}{", "\"", "'; DROP TABLE accounts; --", "../../../etc/passwd",
  "\303\251\033[2J", "boss", "me", "here", "*", "wwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwww"
};
#define ORDERS 100                                         /* at least as many as there are commands */

static void order(game *g, client *c, const char *line, int agree)
{
  static const char *const bad[] = { "(null)", "%s", "%lu", "nil value", "SQL", "sqlite", "constraint" };
  size_t i, k;
  int turn;
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  SEND(c, "\r\n");
  for (turn = 0; turn < 4; turn++) {
    rounds(g, 2);
    for (i = 0; i < 1500; i++) {                           /* until it is over, or asks something */
      client_read(c);
      if (c->eof || (!running(g) && c->in.len) || client_saw(c, "Type yes to do it: ") || client_saw(c, "Your password: ")) break;
      server_round(g->v, 2);
    }
    if (i == 1500) { fprintf(stderr, "  %s\n  %.*s\n", line, (int)c->in.len, c->in.data); CHECK(0); }
    time_test_advance_ms(300);
    rounds(g, 2);
    client_read(c);
    if (c->eof || turn == 3) break;
    if (client_saw(c, "Type yes to do it: ")) { buf_clear(&c->in); if (agree) SEND(c, "yes\r\n"); else SEND(c, "no\r\n"); }
    else if (client_saw(c, "Your password: ")) { buf_clear(&c->in); SEND(c, PASS "\r\n"); }
    else if (client_saw(c, "q to stop")) { buf_clear(&c->in); SEND(c, "q\r\n"); }
    else break;
  }
  CHECK(c->in.len > 0 || c->eof);
  if (getenv("MUD_MESSAGES")) {
    FILE *f = fopen(getenv("MUD_MESSAGES"), "a");
    if (f) { (void)fprintf(f, "%s => %.*s\n", line, (int)c->in.len, c->in.data); (void)fclose(f); }
  }
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    if (!client_saw(c, bad[i]) || strstr(line, bad[i]) || strstr(line, "help") || strstr(line, "@log") || strstr(line, "@ref")) continue;
    fprintf(stderr, "  %s\n  %.*s\n", line, (int)c->in.len, c->in.data);
    test_failed(__FILE__, __LINE__, "the answer is for people");
  }
  for (k = 0; k < CFG_COUNT; k++) if (!config_needs_restart((config_id)k)) server_admin(g->v)->cfg->v[k] = g->cfg.v[k];
}

/* The real game, with the people that @help talks about. */
static void famous_world(game *g, client *me, client *alice, client *bob)
{
  game_config(g);
  g->cfg.v[CFG_SESSION_IDLE_SEC] = 100000000;
  CHECK_OK(game_open(g));
  server_admin(g->v)->stop = count_stop;
  join(g, me, "1", "boss");
  hang_up(g, me);
  make_admin(g, "boss");
  sign_in(g, me, "boss");
  expect(g, me, "1", " > ");
  join(g, alice, "1", "alice");
  join(g, bob, "2", "bob");
}

/* An example for each command, with a reference and a session that exist. */
/* What an admin reads ------------------------------------------------------- */

/* lines are typed one after the other, separated by |. The answer to the last
 * holds every piece of want, separated by |; one that starts with ~ must not be
 * there. $T is the terrain where Alice stands, $C her coins, $B her bag, $A
 * herself, $R the region. */
typedef struct answer { const char *lines, *want; } answer;

static const answer answers[] = {
  { "@ref show $T", "floor|terrain without values of its own|0 0 0|Values of the object" },
  { "@ref set $T color red|@ref show $T", "terrain at|0 0 0|color|red" },
  { "@ref show $R", "town|region without values of its own|0 0 0" },
  { "@ref show $C", "coin|Copies|3|Alice|none" },
  { "@ref show $B", "bag|It holds|coin|purse" },
  { "@ref show #999999", "|~Copies" },
  { "@ref show $A", "|~Copies" },
  { "@ref set $B flag true|@ref show $B", "flag = true" },
  { "@ref set $B flag false|@ref show $B", "flag = false" },
  { "@ref set $B size 12|@ref show $B", "size = 12" },
  { "@ref set $B size -12|@ref show $B", "size = -12" },
  { "@ref set $B size 1.5|@ref show $B", "size = 1.5" },
  { "@ref set $B size 999999999999999999|@ref show $B", "size = 999999999999999999" },
  { "@ref set $B size 9999999999999999999|@ref show $B", "size = 1e+19" },
  { "@ref set $B size 1e999|@ref show $B", "size = \"1e999\"" },
  { "@ref set $B size \"12\"|@ref show $B", "size = \"12\"" },
  { "@ref set $B size .5|@ref show $B", "size = 0.5" },
  { "@ref set $B size -|@ref show $B", "size = \"-\"" },
  { "@ref set $B other $C|@ref show $B", "other = #1001" },
  { "@ref set $B other #abc", "|~other" },
  { "@ref set $B size {red}x|@ref show $B", "size = \"{red}x\"" },
  { "@ref set $B size 5|@ref unset $B size|@ref show $B", "none|~size" },
  { "@ref unset $B size", "|~wrong" },
  { "@ref set $R size 5", "A region has only the values of its object." },
  { "@ref set $B count 5", "Scripts could not read this key" },
  { "@ref set $C size 5|@ref show $B", "It holds" },
  { "ring|@ref show $L", "bell|Timer|in 1 h 1 min|started by #1000" },
  { "ring|@object show bell", "ring, in reach|poke, itself, from players|tick, here, from others than players|hum, within 3 locations|sing, within 1 location|buzz, within 0 locations|~sing, within 1 locations" },
  { "@ref show #18446744073709551616", "is not the number of a reference" },
  { "@ref show #18446744073709551615", "There is no reference" },
  { "@ref show #99999999999999999999999999999999999999999999", "is not the number of a reference" },
  { "@ref show #0", "There is no reference #0" },
  { "@ref show #", "is not the number of a reference" },
  { "@ref show 1001", "coin|Copies" },
  { "@ref show #-1001", "is not the number of a reference" },
  { "@ref show #1001.5", "is not the number of a reference" },
  { "@ref delete $T", "|~floor" },
  { "@ref move $T Alice", "|~Alice" }
};

static void t_answers(void)
{
  const answer *r = &answers[test_row()];
  game g;
  client c;
  char line[200], ids[5][24];
  const char *p = r->lines;
  const pc *a;
  bag_content(&g);
  write_file(&g, "objects/town.lua", "object { id = 'town', name = 'The {red}Town' }");
  write_file(&g, "objects/bell.lua", "object { id = 'bell' }\nfunction on(self) end\nlisten { activity = 'ring', handler = 'on' }\nlisten { activity = 'poke', scope = 'self', actor = 'pc', handler = 'on' }\n"
             "listen { activity = 'tick', scope = 'here', actor = 'npc', handler = 'on' }\nlisten { activity = 'hum', scope = 3, handler = 'on' }\n"
             "listen { activity = 'sing', scope = 1, handler = 'on' }\nlisten { activity = 'buzz', scope = 0, handler = 'on' }\n");
  write_file(&g, "commands/ring.lua", "command {} function cmd_ring(pc) pc:create('bell'):after(3700) pc:tell('Rung.') end");
  CHECK_OK(game_open(&g));
  boss(&g, &c, "alice");
  expect(&g, &c, "1", "Your name? ");
  expect(&g, &c, "Alice", "Here you are.");
  a = player(&g, "Alice");
  expect(&g, &c, "@region set town", "> ");
  (void)sprintf(ids[0], "#%lu", UL(location_id(ID_TERRAIN, &a->at)));
  (void)sprintf(ids[1], "#%lu", UL(location_id(ID_REGION, &a->at)));
  (void)sprintf(ids[2], "#%lu", UL(a->body->first->by_id.id));
  (void)sprintf(ids[3], "#%lu", UL(a->body->first->next->by_id.id));
  (void)sprintf(ids[4], "#%lu", UL(a->by_id.id));
  for (;;) {
    size_t n = strcspn(p, "|"), i, used = 0;
    static const char letters[] = "TRCBA";
    for (i = 0; i < n; i++) {
      const char *at = p[i] == '$' ? strchr(letters, p[i + 1]) : NULL;
      if (p[i] == '$' && p[i + 1] == 'L') { char id[24]; (void)sprintf(id, "#%lu", UL(a->body->last->by_id.id)); strcpy(line + used, id); used += strlen(id); i++; }
      else if (at) { strcpy(line + used, ids[at - letters]); used += strlen(ids[at - letters]); i++; }
      else line[used++] = p[i];
    }
    line[used] = 0;
    expect(&g, &c, line, "> ");
    if (!p[n]) break;
    p += n + 1;
  }
  fprintf(stderr, "%s\n%.*s\n", r->lines, (int)c.in.len, c.in.data);
  for (p = r->want; ; ) {
    char want[120];
    size_t n = strcspn(p, "|");
    (void)sprintf(want, "%.*s", (int)n, p);
    if (want[0] == '~' ? client_saw(&c, want + 1) : !client_saw(&c, want)) { fprintf(stderr, "  want: %s\n", want); CHECK(0); }
    if (!p[n]) break;
    p += n + 1;
  }
  client_close(&c);
  game_close(&g);
}

static const admin_command *example_line(game *g, size_t i, char out[300])
{
  char text[300], *p;
  const admin_command *c = command_line(i, text);
  const pc *bob = player(g, "bob");
  if (!c) return NULL;
  p = strstr(text, "#1234");
  if (p) (void)snprintf(out, 300, "%.*s#%lu%s", (int)(p - text), text, UL(bob->body->first->by_id.id), p + 5);
  else if (strcmp(text, "@session show 12") == 0) (void)snprintf(out, 300, "@session show %lu", UL(newest(g)->id));
  else strcpy(out, text);
  return c;
}

/* The server ends right after an order, with the answer of the database, of a
 * helper thread or of the admin still on its way. */
static void t_closing(void)
{
  const size_t row = test_row() / 8;
  unsigned late = (unsigned)(test_row() % 8);
  game g;
  client a, alice, bob;
  char line[300];
  famous_world(&g, &a, &alice, &bob);
  if (example_line(&g, row, line)) {
    buf_clear(&a.in);
    client_send(&a, line, strlen(line));
    SEND(&a, "\r\n");
    if (wait_either(&g, &a, "Type yes to do it: ", "> ") && client_saw(&a, "Type yes")) SEND(&a, "yes\r\n");
    for (; late > 0; late--) { time_sleep_ms(1); server_round(g.v, 0); }      /* each step of an order takes a round */
  }
  server_close(g.v);                                       /* game_close would wait for what is on its way */
  buf_free(&g.why);
  client_close(&a);
  client_close(&alice);
  client_close(&bob);
  CHECK_OK(game_open(&g));                                 /* and it starts again */
  game_close(&g);
}

/* Which command a word means: a whole name or alias first, then the only one
 * that begins so. Nobody hears of a command that is not for them. */
static const struct { const char *line, *player, *admin; } words[] = {
#define SAME(line, answer) { line, answer, answer }
#define WHICH "Which command do you mean? Please type more of it."
#define NONE "Unknown command."
  SAME("stone", "stone!"), SAME("STONE", "stone!"), SAME("StOnE", "stone!"), SAME("ston", "stone!"), SAME("STON", "stone!"), SAME("   stone", "stone!"), SAME("stone x y", "stone!"),
  SAME("sto", WHICH), SAME("sto ne", WHICH), SAME("STO", WHICH), SAME("st", WHICH), SAME("s", WHICH), SAME("stop", "stop!"), SAME("hal", "stop!"), SAME("rock", "stone!"), SAME("roc", "stone!"),
  SAME("sta", "sta!"), SAME("star", "stare!"), SAME("stac", "stack!"), SAME("stare", "stare!"), SAME("stares", NONE), SAME("stone.", NONE), SAME("'stone", NONE), SAME("sto*", NONE), SAME("sto%", NONE),
  SAME("pil", "pile!"), SAME("pi", "pile!"), SAME("pillow", "pile!"), SAME("xy", "xy!"), SAME("x", "xx!"), SAME("xyz", "xyz!"),
  { "sec", "second!", WHICH }, { "secr", NONE, "secret!" }, { "secret", NONE, "secret!" }, { "sesame", NONE, "secret!" }, { "sesa", NONE, "secret!" }, { "se", "second!", WHICH },
  { "@stone", NONE, "There is no such command." }, { "@sto", NONE, "There is no such command." }, SAME("sto@", NONE), SAME("chargen", NONE), SAME("prompt", NONE), SAME("cmd_stone", NONE), SAME("commands/stone", NONE), SAME("stone.lua", NONE),
  SAME("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NONE), SAME("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NONE), SAME("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NONE)
#undef SAME
#undef WHICH
#undef NONE
};

static void t_words(void)
{
  static const char *const files[][2] = {
    { "stone", "aliases = { 'rock' }" }, { "stop", "aliases = { 'halt' }" }, { "sta", "" }, { "stare", "" }, { "stack", "" }, { "second", "" },
    { "secret", "level = 100, aliases = { 'sesame' }" }, { "pile", "aliases = { 'pillow', 'pill' }" }, { "xx", "aliases = { 'x' }" }, { "xy", "" }, { "xyz", "" }
  };
  game g;
  client a, b;
  size_t i;
  bag_content(&g);
  for (i = 0; i < ARRAY_LEN(files); i++) {
    char name[60], text[200];
    (void)sprintf(name, "commands/%s.lua", files[i][0]);
    (void)sprintf(text, "command { %s } function cmd_%s(pc) pc:tell('%s!') end", files[i][1], files[i][0], files[i][0]);
    write_file(&g, name, text);
  }
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  plays(&g, &b, "anna");
  expect(&g, &a, words[test_row()].line, words[test_row()].admin);
  expect(&g, &b, words[test_row()].line, words[test_row()].player);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* A server that runs for days. */
static void t_uptime(void)
{
  static const struct { unsigned minutes; const char *shown; } rows[] = {
    { 2, "2 min" }, { 59, "59 min" }, { 60, "1 h 0 min" }, { 1439, "23 h 59 min" },
    { 1440, "1 days 0 h" }, { 3180, "2 days 5 h" }, { 1440 * 45, "45 days 0 h" }
  };
  game g;
  client c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  time_test_advance_ms(rows[test_row()].minutes * 60000u);
  boss_plays(&g, &c, "boss");
  buf_clear(&c.in);
  SEND(&c, "@status\r\n");
  CHECK(wait_either(&g, &c, rows[test_row()].shown, rows[test_row()].shown));
  client_close(&c);
  game_close(&g);
}

/* The one whom an order is about leaves at any moment between the yes and the end. */
static void t_just_ended(void)
{
  static const char *const orders[] = { "@session kick %lu", "@session show %lu", "@session hold %lu 5m", "@session watch %lu" };
  game g;
  client a, b;
  session *bob;
  char line[80];
  int i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  plays(&g, &b, "bob");
  bob = newest(&g);
  (void)sprintf(line, orders[test_row() % 4], UL(bob->id));
  buf_clear(&a.in);
  client_send(&a, line, strlen(line));
  SEND(&a, "\r\n");
  CHECK(wait_either(&g, &a, "Type yes to do it: ", "> "));
  if (client_saw(&a, "Type yes")) SEND(&a, "yes\r\n");
  for (i = (int)test_row() / 4; i > 0; i--) { time_sleep_ms(1); server_round(g.v, 0); }
  if (server_net(g.v)->count == 2) session_close(bob, "Bye.", time_mono_ms());
  client_close(&b);
  rounds(&g, 30);
  CHECK(wait_either(&g, &a, "> ", "> "));
  buf_clear(&a.in);
  SEND(&a, "@status\r\n");                                 /* the admin works on */
  CHECK(wait_either(&g, &a, "Running for", "Running for"));
  client_close(&a);
  game_close(&g);
}

/* The ban is stored, and the server ends before it reads that. */
static void t_late_ban(void)
{
  game g;
  client a;
  int i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  buf_clear(&a.in);
  SEND(&a, "@ban add 192.0.2.0/24 7d Flooding.\r\n");
  CHECK(wait_either(&g, &a, "Type yes to do it: ", "Type yes to do it: "));
  SEND(&a, "yes\r\n");
  for (i = 0; i < 3000 && count_rows(&g, "bans") == 0; i++) { server_round(g.v, 0); time_sleep_ms(2); }
  CHECK(count_rows(&g, "bans") == 1);
  test_note("bans, known", 1, UL(server_net(g.v)->lim.ban_count));
  server_close(g.v);
  buf_free(&g.why);
  client_close(&a);
  CHECK_OK(game_open(&g));
  CHECK(server_net(g.v)->lim.ban_count == 1);              /* it counts after the next start */
  game_close(&g);
}

/* What @help shows as an example works just like that. */
static void t_examples(void)
{
  static const char *const wrong[] = { "Usage: ", "There is no ", "There are no ", "is not ", "Nothing was ", "Something went wrong", "failed", "must be", "cannot", "no such" };
  /* These have nothing to work on in a new world. */
  static const char *const empty[] = { "@account list locked", "@account unlock", "@account unmute", "@script enable", "@script errors", "@ban", "@backup", "@map check", "@shutdown cancel", "@restart cancel", "@config reload", "@session unwatch",
    "@motd", "@maintenance off", "@account create", "@audit", "@ref unset", "@object delete", "@log", "@session release", "@session list", "@stats", "@object list" };
  game g;
  client me, alice, bob;
  char line[300];
  size_t i;
  famous_world(&g, &me, &alice, &bob);
  if (example_line(&g, test_row(), line)) {
    order(&g, &me, line, 1);
    for (i = 0; i < ARRAY_LEN(empty) && strncmp(line, empty[i], strlen(empty[i])) != 0; i++) continue;
    if (i == ARRAY_LEN(empty)) for (i = 0; i < ARRAY_LEN(wrong); i++) if (client_saw(&me, wrong[i])) {
      fprintf(stderr, "  %s\n  %.*s\n", line, (int)me.in.len, me.in.data);
      test_failed(__FILE__, __LINE__, "the example works");
    }
  }
  settle(&g);
  client_close(&me);
  client_close(&alice);
  client_close(&bob);
  game_close(&g);
}

static void t_orders(void)
{
  size_t row = test_row() / ARRAY_LEN(hostile_words), i, k, n, words;
  const char *bad = hostile_words[test_row() % ARRAY_LEN(hostile_words)];
  char example[300], line[900], why[200];
  game g;
  client me, other, third;
  size_t start[20];
  if (!command_line(row, example)) return;
  CHECK(!command_line(ORDERS, line));
  if (test_row() % 2) {
    famous_world(&g, &me, &third, &other);
    (void)example_line(&g, row, example);
    client_close(&third);
  } else {
    bag_content(&g);
    g.cfg.v[CFG_SESSION_IDLE_SEC] = 100000000;
    CHECK_OK(game_open(&g));
    server_admin(g.v)->stop = count_stop;
    boss_plays(&g, &me, "boss");
    boss_plays(&g, &other, "carl");
  }
  for (words = 0, i = 0; example[i] && words < 20; i++) if (example[i] != ' ' && (i == 0 || example[i - 1] == ' ')) start[words++] = i;
  for (i = 0; i <= words + 1; i++) {
    int agree = (int)((i + test_row()) & 1);
    if (i == words + 1) (void)snprintf(line, sizeof line, "%s", example);
    else if (i == words) (void)snprintf(line, sizeof line, "%s %s %s %s", example, bad, bad, bad);
    else {
      k = start[i];
      n = strcspn(example + k, " ");
      (void)snprintf(line, sizeof line, "%.*s%s%s", (int)k, example, bad, example + k + n);
      if (i == 0) (void)snprintf(line, sizeof line, "@%s%s", bad, example + n);
    }
    if (me.eof) break;                                     /* it may well shut itself out */
    order(&g, &me, line, agree);
    if (!world_check(server_world(g.v), why, sizeof why)) { fprintf(stderr, "  %s: %s\n", line, why); CHECK(0); }
  }
  settle(&g);
  CHECK(ask_db(&g, "SELECT count(*) FROM accounts WHERE level >= 100") > 0);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE target LIKE '%teapots%' OR action LIKE '%teapots%'"), 0);
  server_admin(g.v)->sn->closed = 0;
  client_close(&me);
  client_close(&other);
  time_test_advance_ms(130000);
  rounds(&g, 10);
  sign_up(&g, &me, "dora");                                /* it still serves */
  client_close(&me);
  game_close(&g);
}

/* The admin goes at every point of a long command. What was begun ends well, and nothing else begins. */
static void t_gone(void)
{
  static const char *const lines[] = { "@account delete anna", "yes", PASS };
  game g;
  client a, b;
  unsigned step, i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  client_close(&a);
  for (step = 0; step < 12; step++) {
    int64_t before;
    plays(&g, &b, "anna");
    hang_up(&g, &b);
    before = count_rows(&g, "accounts");
    sign_in(&g, &a, "boss");
    CHECK(wait_for(&g, &a, "Choose 1-5: "));
    forget(&g);
    for (i = 0; i < 3 && i <= step; i++) {
      buf_clear(&a.in);
      client_send(&a, lines[i], strlen(lines[i]));
      SEND(&a, "\r\n");
      if (i < 2 && i < step) CHECK(wait_for(&g, &a, i == 0 ? "Type yes" : "Your password: "));
    }
    if (step > 2) rounds(&g, step - 2);
    hang_up(&g, &a);
    time_test_advance_ms(200000);
    finish(&g);
    settle(&g);
    CHECK(step > 2 || count_rows(&g, "accounts") == before);
    /* All or nothing: an account without its characters, or characters without theirs, are both wrong. */
    CHECK(count_rows(&g, "accounts") == 1 ? count_rows(&g, "characters") == 0 && total_of(&g, "coin") == 0 : count_rows(&g, "characters") == 1 && total_of(&g, "coin") == 10);
    CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE outcome = 'started'"), 0);
    if (count_rows(&g, "accounts") == 2) {
      sign_in(&g, &a, "boss");
      say_yes(&g, &a, "@account delete anna", "with Anna", "Done.");
      client_close(&a);
      settle(&g);
    }
  }
  game_close(&g);
}

/* Something else happens between the question and the answer. */
static void t_changed_meanwhile(void)
{
  game g;
  client a, b, c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  boss(&g, &c, "carl");
  plays(&g, &b, "anna");
  /* The character left with other things than those that were shown: the question comes again. */
  expect(&g, &a, "@char delete anna", "It is in the world now.");
  expect(&g, &b, "quit", "Choose 1-5: ");
  settle(&g);
  expect(&g, &a, "yes", "Type yes to do it: ");
  CHECK(!client_saw(&a, "in the world now"));
  expect(&g, &a, "nonsense", "Nothing was done.");
  /* The account is another by now, or gone. */
  expect(&g, &a, "@account level anna admin", "Type yes");
  say_yes(&g, &c, "@account rename anna eve", "is called Eve", "Done.");
  expect(&g, &a, "yes", "There is no account anna.");
  expect(&g, &a, "@account lock eve 1h", "Type yes");
  say_yes(&g, &c, "@account delete eve", "with Anna", "Done.");
  expect(&g, &a, "yes", "There is no account eve.");
  /* Both take the same name. */
  buf_clear(&a.in);
  buf_clear(&c.in);
  SEND(&a, "@account create dora\r\n");
  SEND(&c, "@account create dora\r\n");
  rounds(&g, 30);
  finish(&g);
  client_read(&a);
  client_read(&c);
  CHECK(client_saw(&a, "sign-in:") != client_saw(&c, "sign-in:"));
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE name = 'Dora'"), 1);
  /* Another command takes the place of a question, and too long a wait ends it. */
  expect(&g, &a, "@account lock dora 1h", "Type yes");
  expect(&g, &a, "@status", "Nothing was done about your last command.");
  expect(&g, &a, "yes", "Please type one of the numbers");
  expect(&g, &a, "@account lock dora 1h", "Type yes");
  time_test_advance_ms(121000);
  rounds(&g, 3);
  CHECK(running(&g) == 0);
  expect(&g, &a, "yes", "Please type one of the numbers");
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE locked_until <> 0"), 0);
  client_close(&a);
  client_close(&b);
  client_close(&c);
  game_close(&g);
}

/* Everything can fail ------------------------------------------------------ */

static int type(game *g, client *c, const char *line, const char *answer)
{
  if (c->eof) return 0;
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  client_send(c, "\r\n", 2);
  return wait_for(g, c, answer);
}

static void sweep(const char *const (*lines)[2], size_t n)
{
  game g;
  client c;
  db *d;
  buffer why;
  size_t i;
  int done = 0;
  char password[PASSWORD_MADE_MAX];
  bag_content(&g);
  memset(&c, 0, sizeof c);
  c.fd = -1;
  buf_init(&why, MEM_GENERAL, 0);
  /* An admin with a password of its own, straight in the database. */
  TRY(db_open(&d, g.cfg.var_dir, NULL, &why), unopened);
  { err e = account_make_admin(d, &g.cfg, "boss", password, &why); db_close(d); TRY(e, unopened); }
  TRY(game_open(&g), closed);
  if (client_open(&c, server_port(g.v)) == ERR_OK) {
    c.plain = 1;
    SETTLE(&c);
    done = wait_for(&g, &c, "new: ") && type(&g, &c, "boss", "Password: ") && type(&g, &c, password, "New password: ") && type(&g, &c, PASS, "again: ") && type(&g, &c, PASS, "Choose 1-5: ") &&
           type(&g, &c, "1", "Your name? ") && type(&g, &c, "zara", "Here you are.");
    for (i = 0; i < n && done; i++) {
      done = type(&g, &c, lines[i][0], lines[i][1]);
      if (!done && !test_sweeping()) fprintf(stderr, "  %s: %.*s\n", lines[i][0], (int)c.in.len, c.in.data);
    }
  }
  CHECK(done || test_sweeping());
  client_close(&c);
  fault_stop();
  /* Nothing is left on its way, and the server serves the next one. */
  seconds(&g, 130);
  finish(&g);
  /* The fault may have kept maintenance from ending. What is stored agrees with what is so. */
  settle(&g);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM settings WHERE key = 'maintenance'"), (uint64_t)server_admin(g.v)->sn->closed);
  server_admin(g.v)->sn->closed = 0;
  /* Or a script from being enabled again. */
  CHECK_OK(script_disable(server_admin(g.v)->scripts, "commands/more.lua", 0));
  sign_up(&g, &c, "bobby");
  enter_new(&g, &c, "bobby");
  expect(&g, &c, "more", "Now ");
  settle(&g);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE outcome = 'started' AND action LIKE '@account%'"), 0);
  client_close(&c);
closed:
  game_close(&g);
unopened:
  buf_free(&why);
}

static void t_sweep_people(void)
{
  static const char *const lines[][2] = {
    { "@account create anna", "sign-in:" }, { "@account mute anna 1h", "Done." }, { "@account note anna Hello", "Done." }, { "@account show anna", "Characters" },
    { "@account rename anna eve", "Type yes" }, { "yes", "Done." }, { "@char give me coin 2", "Done." }, { "@char show me", "purse" }, { "@account level eve admin", "Type yes" }, { "yes", "Done." },
    { "@account lock eve 1h", "Type yes" }, { "yes", "Done." }, { "@account delete eve", "Type yes" }, { "yes", "Done." }, { "@audit * @account", "@account delete" }
  };
  sweep(lines, ARRAY_LEN(lines));
}

static void t_sweep_server(void)
{
  static const char *const lines[][2] = {
    { "@backup now", "The backup is ready" }, { "@backup list", "mud-" }, { "@db check", "is good" }, { "@motd set Hello", "Hello" }, { "@ban add 192.0.2.0/24 1h", "Type yes" }, { "yes", "Done." },
    { "@ban remove 192.0.2.0/24", "Done." }, { "@maintenance on", "Type yes" }, { "yes", "Done." }, { "@maintenance off", "Type yes" }, { "yes", "Done." }, { "@config set rate.cmd_burst 900", "Type yes" },
    { "yes", "Done." }, { "@stats", "Batches" }, { "@who", "Zara" }, { "@log server 5", "INFO" }
  };
  sweep(lines, ARRAY_LEN(lines));
}

static void t_sweep_world(void)
{
  static const char *const lines[][2] = {
    { "@spawn purse here", "Done." }, { "@look", "purse" }, { "@goto 1 0 0", "Done." }, { "@object clear purse", "Type yes" }, { "yes", "none is left" }, { "@spawn purse here", "Done." }, { "@terrain set floor", "Done." }, { "@map import m", "Type yes" }, { "yes", "terrain changed: 0" }, { "@object show bag", "holds" },
    { "@object find coin", "In the whole world" }, { "@chunk show", "Fullest" }, { "@script reload all", "The new version" }, { "@script check commands/look.lua", "No problems" },
    { "@script disable commands/more.lua", "Type yes" }, { "yes", "Done." }, { "@script enable commands/more.lua", "Type yes" }, { "yes", "Done." }, { "@script trace me 5", "you see every" }
  };
  sweep(lines, ARRAY_LEN(lines));
}

/* While the last save waits to be tried again, nothing that has to be stored
 * is begun, not even a question; everything else works. */
static void t_saving_fails(void)
{
  static const char *const refused[] = {
    "@account create gus", "@account lock anna 1h", "@account unlock carl", "@account mute anna 1h", "@account password anna", "@account level anna admin",
    "@account rename anna eve", "@account delete anna", "@account note anna Something", "@char rename anna eve", "@char move anna 1 0 0", "@char give anna coin 5",
    "@char delete anna", "@ban add 192.0.2.0/24 1h", "@maintenance on", "@motd set Hello", "@motd clear", "@spawn coin 5", "@terrain set floor", "@region set coin",
    "@goto 1 0 0", "@map import m", "@script reload all", "@object clear purse"
  };
  static const char *const work[][2] = {
    { "@status", "saving fails" }, { "@save", "" }, { "@who", "Anna" }, { "@account list", "Anna" }, { "@account show anna", "Anna" }, { "@char show anna", "coin" }, { "@config get db.save_ms", "db.save_ms" },
    { "@config set rate.cmd_per_sec 500", "Type yes" }, { "yes", "Done" }, { "@say Hold on", "Hold on" }, { "@tell anna Hi", "Done" }, { "@session hold anna 5m", "Done" }, { "@session release anna", "Done" },
    { "@script disable commands/away.lua", "Type yes" }, { "yes", "Done" }, { "@script trace anna 5", "you see every activity" }, { "@session watch anna", "You see what" }, { "@session stop", "Done" },
    { "@log server 5", "could not be saved" }, { "@audit carl", "new account" }, { "@db check", "good" }, { "@shutdown 5", "Type yes" }, { "yes", "" }, { "@shutdown cancel", "cancel" }, { "@session kick anna", "Done" }
  };
  game g;
  client a, b, c;
  size_t i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  server_admin(g.v)->stop = count_stop;
  sign_up(&g, &c, "carl");
  plays(&g, &b, "anna");
  boss_plays(&g, &a, "boss");
  say_yes(&g, &a, "@account lock carl forever", "Carl", "Done");
  expect(&g, &a, "@spawn purse here", "Done.");
  settle(&g);
  (void)ask_db(&g, "CREATE TRIGGER no_save BEFORE UPDATE ON containers BEGIN SELECT RAISE(ABORT, 'full'); END");
  (void)ask_db(&g, "CREATE TRIGGER no_save_2 BEFORE INSERT ON containers BEGIN SELECT RAISE(ABORT, 'full'); END");
  if (test_row()) (void)ask_db(&g, "CREATE TRIGGER no_save_3 BEFORE INSERT ON audit BEGIN SELECT RAISE(ABORT, 'full'); END");      /* nothing at all */
  expect(&g, &b, "more", "Now 2");
  store_hurry(server_store(g.v));
  for (i = 0; i < 500 && !server_store(g.v)->failed; i++) server_round(g.v, 2);
  CHECK(server_store(g.v)->failed != NULL);
  for (i = 0; i < ARRAY_LEN(refused); i++) {
    visitor_of(of(&g, "boss"))->proven_ms = time_mono_ms();
    expect(&g, &a, refused[i], "Nothing can be stored at the moment, so nothing was changed.");
    CHECK(!client_saw(&a, "Type yes"));
    CHECK(server_store(g.v)->failed != NULL);
  }
  for (i = 0; i < ARRAY_LEN(work); i++) {
    visitor_of(of(&g, "boss"))->proven_ms = time_mono_ms();
    if (strcmp(work[i][0], "@save") == 0) continue;        /* tried below */
    expect(&g, &a, work[i][0], work[i][1]);
    if (client_saw(&a, "Nothing can be stored")) { fprintf(stderr, "  refused: %s\n", work[i][0]); CHECK(0); }
  }
  CHECK(player(&g, "anna") && player(&g, "anna")->at.x == 0 && stops == 0);
  (void)ask_db(&g, "DROP TRIGGER no_save");
  (void)ask_db(&g, "DROP TRIGGER no_save_2");
  if (test_row()) (void)ask_db(&g, "DROP TRIGGER no_save_3");
  audit_again(&g);
  settle(&g);
  expect(&g, &a, "@motd set Hello", "Everybody who signs in sees");
  expect(&g, &a, "@spawn coin 5", "Done.");
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE outcome = 'started'"), 0);
  client_close(&a);
  client_close(&b);
  client_close(&c);
  game_close(&g);
}

static uint64_t purses_at(const game *g, int x)
{
  const container *c;
  const ref *r;
  location at;
  uint64_t n = 0;
  memset(&at, 0, sizeof at);
  at.x = x;
  c = world_container(server_world(g->v), location_id(ID_LOCATION, &at));
  for (r = c ? c->first : NULL; r; r = r->next) if (strcmp(r->obj->name->data, "purse") == 0) n += r->count;
  return n;
}

/* A count, a place, both or neither, in every form a place can have. */
static void t_spawn_forms(void)
{
  static const struct { const char *line; int n, x; const char *answer; } forms[] = {
    { "@spawn purse", 1, 1, "Done." }, { "@spawn purse here", 1, 1, "Done." }, { "@spawn purse 3", 3, 1, "Done." }, { "@spawn purse 4 here", 4, 1, "Done." },
    { "@spawn purse 0 0 0", 1, 0, "Done." }, { "@spawn purse 2 0 0 0", 2, 0, "Done." }, { "@spawn purse 0 here", 0, 0, "" }, { "@spawn purse -1 here", 0, 0, "" },
    { "@spawn purse here 5", 0, 0, "" }, { "@spawn purse here here", 0, 0, "" }, { "@spawn purse 1 2", 0, 0, "" }, { "@spawn purse 5 here 0", 0, 0, "" },
    { "@spawn purse 5 0 0 here", 0, 0, "" }, { "@spawn purse 1 0 0 0 0", 0, 0, "" }, { "@spawn purse 99999999999999999999 here", 0, 0, "" }, { "@spawn purse 1e3 here", 0, 0, "" }
  };
  game g;
  client a;
  size_t i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@goto 1 0 0", "Done.");
  for (i = 0; i < ARRAY_LEN(forms); i++) {
    uint64_t before = total_of(&g, "purse"), there = purses_at(&g, forms[i].x);
    time_test_advance_ms(1000);
    expect(&g, &a, forms[i].line, forms[i].n ? forms[i].answer : "\n> ");
    if (!forms[i].n && client_saw(&a, "Done.")) { fprintf(stderr, "  accepted: %s\n", forms[i].line); CHECK(0); }
    finish(&g);
    CHECK_U(total_of(&g, "purse") - before, forms[i].n);
    CHECK_U(purses_at(&g, forms[i].x) - there, forms[i].n);
  }
  client_close(&a);
  game_close(&g);
}

/* @script errors names what the server was doing. */
static void t_what_failed(void)
{
  game g;
  client a;
  char want[80];
  bag_content(&g);
  write_file(&g, "commands/bad.lua", "command {} function cmd_bad(pc) error('one') end");
  write_file(&g, "commands/slow.lua", "command {} function cmd_slow(pc) pc:tell('Waits.') wait(1) error('two') end");
  write_file(&g, "commands/begin.lua", "command {} function cmd_begin(pc) start(function() wait(1) error('three') end) pc:tell('Started.') end");
  write_file(&g, "commands/poke.lua", "command {} function cmd_poke(pc) pc:act{ action = 'poke' } pc:emit('boom') pc:find_one{ object = 'purse' }:after(1) pc:tell('Poked.') end");
  write_file(&g, "objects/purse.lua", "object { id = 'purse', value = 0 } listen { activity = 'boom', handler = 'h' } listen { activity = 'timer', scope = 'self', handler = 'h' } "
                                      "listen { activity = 'poke', handler = 'h' } function h(self, event) error('four') end");
  write_file(&g, "prompt.lua", "function prompt(pc) if pc:get('purse') == 1 then error('five') end return '> ' end");
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@spawn purse", "Done.");
  expect(&g, &a, "bad", "Something went wrong");
  expect(&g, &a, "slow", "Waits.");
  expect(&g, &a, "begin", "Started.");
  expect(&g, &a, "poke", "Poked.");
  seconds(&g, 3);
  (void)snprintf(want, sizeof want, "commands/bad.lua  during a command of #%lu", UL(player(&g, "boss")->by_id.id));
  expect(&g, &a, "@script errors commands/bad.lua", want);
  (void)snprintf(want, sizeof want, "commands/slow.lua  during a command of #%lu", UL(player(&g, "boss")->by_id.id));
  expect(&g, &a, "@script errors commands/slow.lua", want);
  (void)snprintf(want, sizeof want, "commands/begin.lua  during a task of #%lu", UL(player(&g, "boss")->by_id.id));
  expect(&g, &a, "@script errors commands/begin.lua", want);
  expect(&g, &a, "@script errors objects/purse.lua", "during fact boom of #");
  CHECK(client_saw(&a, "during fact timer of #") && client_saw(&a, "during request poke by #"));
  expect(&g, &a, "@script errors prompt.lua", "during the prompt");
  client_close(&a);
  game_close(&g);
}

/* Who the lines of the log are about, and that nobody is left over. */
static void t_log_names(void)
{
  game g;
  client a, b;
  buffer log;
  session *s;
  char want[80];
  bag_content(&g);
  write_file(&g, "commands/bad.lua", "command {} function cmd_bad(pc) error('one') end");
  write_file(&g, "commands/slow.lua", "command {} function cmd_slow(pc) pc:tell('Waits.') wait(1) error('two') end");
  CHECK_OK(game_open(&g));
  plays(&g, &a, "anna");
  plays(&g, &b, "bob");
  buf_init(&log, MEM_GENERAL, 0);
#define LOGGED(kind, filter, z) do { \
    buf_clear(&log); log_recent((kind), 1, (filter), strlen(filter), &log); buf_add_c(&log, 0); \
    if (!strstr(log.data, (z))) { fprintf(stderr, "  %s\n  not in: %s", (z), log.data); CHECK(0); } } while (0)
  s = of(&g, "bob");
  (void)snprintf(want, sizeof want, " s=%lu a=Bob ", UL(s->id));
  LOGGED(LOG_SERVER, "Bob enters the world", want);
  LOGGED(LOG_SERVER, "Bob signs in", want);
  expect(&g, &b, "bad", "Something went wrong");
  LOGGED(LOG_SCRIPT, "one", want);
  expect(&g, &b, "slow", "Waits.");
  expect(&g, &a, "count", "coins");
  seconds(&g, 3);
  CHECK(wait_for(&g, &b, "Something went wrong"));
  LOGGED(LOG_SCRIPT, "two", want);
  hang_up(&g, &b);
  LOGGED(LOG_SERVER, "Bob lost", want);
  seconds(&g, 61);                                         /* nobody is there any more */
  LOGGED(LOG_SERVER, "Bob leaves", " INFO  src/server.c");
  CHECK(!strstr(log.data, "s=") && !strstr(log.data, "a="));
  expect(&g, &a, "quit", "Choose 1-");
  expect(&g, &a, "5", "signed out");
  (void)snprintf(want, sizeof want, " s=%lu a=Anna ", UL(newest(&g)->id));
  LOGGED(LOG_SERVER, "Anna signs out", want);
  CHECK(newest(&g)->account[0] == 0);
  log_info("nobody at all");
  LOGGED(LOG_SERVER, "nobody at all", "nobody at all");
  CHECK(!strstr(log.data, "s=") && !strstr(log.data, "a=Anna"));
#undef LOGGED
  buf_free(&log);
  client_close(&a);
  game_close(&g);
}

/* @account show knows every place where a password can be wrong. */
static void t_wrong_passwords(void)
{
  game g;
  client a, b;
  const char *p;
  int n = 0;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &b, "anna");
  expect(&g, &b, "3", "password now: ");
  expect(&g, &b, "not my password", "That is not your password.");
  expect(&g, &b, "4", "signed out");
  expect(&g, &b, "anna", "Password: ");
  expect(&g, &b, "not my password", "do not belong together");
  boss_plays(&g, &a, "boss");
  forget(&g);
  expect(&g, &a, "@account create gus", "Your password: ");
  expect(&g, &a, "not my password", "Nothing was done.");
  settle(&g);
  expect(&g, &a, "@account show anna", "Failed sign-in");
  buf_add_c(&a.in, 0);
  for (p = a.in.data; (p = strstr(p, "Failed sign-in")) != NULL; p++) n++;
  CHECK_U(n, 2);
  time_test_advance_ms(1000);
  expect(&g, &a, "@account show boss", "Failed sign-in");
  expect(&g, &a, "@status", "version " MUD_VERSION);
  expect(&g, &a, "@log server 1000", "Boss");
  expect(&g, &a, "@log server 1001", "1000");
  CHECK(!client_saw(&a, "signs in"));
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* A name that nobody has is a mistake in typing: nothing was attempted. What
 * was tried and refused has an entry. */
static void t_typing_errors(void)
{
  static const char *const lines[] = {
    "@account lock nobody 1h", "@account rename anna boss", "@account rename anna x", "@account level nobody admin", "@account note nobody hello", "@char delete nobody",
    "@char give anna nothing", "@char give nobody coin", "@char move anna 1", "@char move anna 99999999 0 0", "@char transfer anna nobody", "@char rename anna boss",
    "@session kick 999", "@session kick nobody", "@ban remove 192.0.2.1", "@ban add x 1h", "@spawn nothing", "@spawn coin 0", "@ref set #1 a", "@ref delete #99999", "@ref delete coin",
    "@object delete nothing", "@terrain set nothing", "@goto nobody", "@summon nobody", "@script disable nothing.lua", "@config set nothing 1", "@config set rate.cmd_per_sec x", "@shutdown x", "@shutdown cancel"
  };
  game g;
  client a, b;
  size_t i;
  int64_t before;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &b, "anna");
  boss_plays(&g, &a, "boss");
  settle(&g);
  before = count_rows(&g, "audit");
  for (i = 0; i < ARRAY_LEN(lines); i++) {
    time_test_advance_ms(1000);
    expect(&g, &a, lines[i], "\n> ");
    finish(&g);
    settle(&g);
    if (count_rows(&g, "audit") == before) continue;
    fprintf(stderr, "  has an entry: %s\n", lines[i]);
    CHECK(0);
  }
  expect(&g, &a, "@account delete boss", "your own");
  CHECK(audited(&g, "@account delete", "refused") == 1);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* What was right when it was asked for may be wrong when it is confirmed. */
static void t_too_late(void)
{
  static const char *const lines[][3] = {
    { "@session kick $", "Type yes to do it: ", "That session has just ended." },
    { "@session show $", NULL, "That session has just ended." },
    { "@session watch $", "Type yes to do it: ", "That session has just ended." },
    { "@char goto anna", NULL, "" }
  };
  const char *const *l = lines[test_row()];
  game g;
  client a, b;
  char line[80];
  const char *at = strchr(l[0], '$');
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &b, "anna");
  boss_plays(&g, &a, "boss");
  (void)sprintf(line, "%.*s%lu", (int)(at ? (size_t)(at - l[0]) : strlen(l[0])), l[0], UL(of(&g, "anna")->id));
  if (!at) line[strlen(l[0])] = 0;
  if (l[1]) {
    buf_clear(&a.in);
    client_send(&a, line, strlen(line));
    SEND(&a, "\r\n");
    if (wait_either(&g, &a, l[1], "> ") && client_saw(&a, l[1])) {
      hang_up(&g, &b);
      expect(&g, &a, "yes", l[2]);
      CHECK(!client_saw(&a, "Done."));
    } else client_close(&b);                               /* it was done at once */
  } else hang_up(&g, &b);
  expect(&g, &a, line, "> ");                              /* and once more, when it is long gone */
  CHECK(!client_saw(&a, "Something went wrong"));
  finish(&g);
  expect(&g, &a, "count", "coins 3 purse 1 bag 7.");
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* What an admin does is written down, but not at any length. */
static void t_long_note(void)
{
  game g;
  client a;
  buffer line;
  int64_t most;
  bag_content(&g);
  g.cfg.v[CFG_INPUT_LINE_MAX] = 4096;
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  buf_init(&line, MEM_GENERAL, 0);
  buf_add_z(&line, "@say ");
  buf_add_repeat(&line, 'x', 1975 + test_row() - line.len);
  buf_add_z(&line, " the end of it is here");
  buf_add_z(&line, "\r\n");
  CHECK_OK(buf_err(&line));
  client_send(&a, line.data, line.len);
  buf_free(&line);
  CHECK(wait_for(&g, &a, "> "));
  if (client_saw(&a, "Type yes")) expect(&g, &a, "yes", "> ");
  finish(&g);
  settle(&g);
  most = ask_db(&g, "SELECT max(length(target)) FROM audit WHERE action = '@say'");
  if (most != (int64_t)(test_row() < 8 ? 1992 + test_row() : 2000)) { fprintf(stderr, "  %ld bytes are stored\n", (long)most); CHECK(0); }
  client_close(&a);
  game_close(&g);
}

/* The menu has an entry for those who may, and it is of no use to others. */
static void t_menu(void)
{
  game g;
  client a, b;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss(&g, &a, "boss");
  sign_up(&g, &b, "anna");
  expect(&g, &a, "5", "@status");
  expect(&g, &a, "", "@account");
  expect(&g, &a, "q", "Choose 1-5: ");
  expect(&g, &a, "administration", "Choose 1-5: ");
  expect(&g, &b, "5", "Please type one of the numbers");
  CHECK(!client_saw(&b, "@account"));
  expect(&g, &b, "Administration", "Please type one of the numbers");
  CHECK(!client_saw(&b, "@account"));
  /* Somebody who was an admin when the menu was shown. */
  expect(&g, &a, "@account level anna admin", "Type yes to do it: ");
  expect(&g, &a, "yes", "Done");
  buf_clear(&b.in);
  expect(&g, &b, "@account level boss player", "Type yes to do it: ");
  expect(&g, &b, "yes", "Done");
  expect(&g, &a, "5", "Choose 1-");
  CHECK(!client_saw(&a, "@account"));
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* What @script trace shows about each way an activity can end. */
static const char *const traced[][3] = {
  { "say('x')", "ring", "request ring by #" }, { "say('x')", "ring", "ear #$ heard it at distance 0, depth 1, and did 1 thing" }, { "event:cancel()", "ring", "and did nothing; it is cancelled" },
  { "local b = self.location for i = 1, 3 do b:create('coin') end", "ring", "and did 3 things" }, { "", "ring", "depth 1, and did nothing" }, { "error('no')", "ring", "depth 1, and failed" },
  { "say('x')", "hum", "fact ring of #" }, { "error('no')", "hum", "depth 1, and failed" }, { "say('x')", "quiet", "nobody listens" }, { "self:emit('ring')", "hum", "depth 5" }, { "say(('x'):rep(9000))", "ring", "heard it" }
};

static void t_trace(void)
{
  const char *const *r = traced[test_row()];
  game g;
  client a, b;
  char file[400], want[200];
  const char *at = strchr(r[2], '$');
  bag_content(&g);
  (void)sprintf(file, "object { id = 'ear' }\nfunction on(self, event) local function say(x) world.find_pc('Boss'):tell(x) end %s end\nlisten { activity = 'ring', handler = 'on' }", r[0]);
  write_file(&g, "objects/ear.lua", file);
  write_file(&g, "commands/make.lua", "command {} function cmd_make(pc) pc:tell('Ear ' .. pc.location:create('ear').id .. '.') end");
  write_file(&g, "commands/ring.lua", "command {} function cmd_ring(pc) pc:act('ring') pc:tell('Rung.') end");
  write_file(&g, "commands/hum.lua", "command {} function cmd_hum(pc) pc:emit('silence') pc.location:emit('ring') pc:tell('Rung.') end");
  write_file(&g, "commands/quiet.lua", "command {} function cmd_quiet(pc) pc:act('silence') pc:tell('Rung.') end");
  CHECK_OK(game_open(&g));
  plays(&g, &b, "anna");
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "make", "Ear ");
  (void)strcpy(want, r[2]);
  if (at) { const char *id = strstr(a.in.data, "Ear ") + 4; (void)sprintf(want, "%.*s%.*s%s", (int)(at - r[2]), r[2], (int)strcspn(id, "."), id, at + 1); }
  expect(&g, &a, "@script trace anna 60", "you see every activity");
  buf_clear(&a.in);
  buf_clear(&b.in);
  client_send(&b, r[1], strlen(r[1]));
  SEND(&b, "\r\n");
  if (!wait_for(&g, &a, want)) {
    /* It may have been wrapped. */
    size_t i, n = 0;
    for (i = 0; i < a.in.len; i++) if (a.in.data[i] != '\r') a.in.data[n++] = (char)(a.in.data[i] == '\n' ? ' ' : a.in.data[i]);
    a.in.len = n;
    if (!client_saw(&a, want)) { fprintf(stderr, "  seen: %.*s\n  want: %s\n", (int)(a.in.len > 3000 ? 3000 : a.in.len), a.in.data, want); CHECK(0); }
  }
  CHECK(!client_saw(&b, "heard it") && !client_saw(&b, "request"));       /* the one who is watched notices nothing */
  CHECK(a.in.len < 300000);
  client_close(&a);
  client_close(&b);
  game_close(&g);
}

/* What an error says is shown as it was, line by line, and can neither take over
 * the screen nor look like another entry of the log. */
static void t_error_text(void)
{
  static const char *const raised[][3] = {                 /* what is raised, what is shown, what must not be */
    { "error('one\\ntwo\\nthree')", "one\r\ntwo\r\nthree\r\n", "\\x0a" }, { "error('a\\n\\tb')", "a\r\n    b\r\n", "\\x09" }, { "error('\\27[2Jgone')", "\\x1b[2Jgone", "\033[2J" },
    { "error('x\\r\\n2026-12-26 21:34:38 ERROR faked')", "x\\x0d\r\n2026", "\\x0a" }, { "error('{red}x{/}')", "{red}x{/}", "\033" }, { "error('\\n\\n\\n')", "during a command", "\\x0a" }, { "error(('\\n'):rep(100000))", "during a command", "\\x0a" },
    { "error('')", "during a command", "\\x0a" }, { "error()", "during a command", "\\x0a" }, { "error({})", "during a command", "\\x0a" }, { "error('\\0null')", "during a command", "\\x0a" }, { "error('\\xff\\xfe')", "\\xff\\xfe", "\\x0a" },
    { "local t = nil t.x = 1", "attempt to index a nil value", "\\x0a" }
  };
  const char *const *r = raised[test_row()];
  game g;
  client a;
  char *text, *p;
  size_t len, lines = 0;
  bag_content(&g);
  {
    char file[300];
    (void)snprintf(file, sizeof file, "command {} function cmd_bad(pc) %s end", r[0]);
    write_file(&g, "commands/bad.lua", file);
  }
  CHECK_OK(log_open(test_path("var/log"), 1000000, 1));
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "bad", "Something went wrong");
  expect(&g, &a, "@script errors", r[1]);
  while (client_saw(&a, "for more")) { buf_clear(&a.in); SEND(&a, "q\r\n"); CHECK(wait_for(&g, &a, "> ")); }
  if (client_saw(&a, r[2])) { fprintf(stderr, "  %.*s\n", (int)a.in.len, a.in.data); CHECK(0); }
  client_close(&a);
  game_close(&g);
  log_close();
  CHECK_OK(file_read_all(test_path("var/log/script.log"), 1u << 24, &text, &len));
  for (p = text; p < text + len; p++) {
    if (p == text || p[-1] == '\n') { lines++; CHECK(len - (size_t)(p - text) > 26 && memcmp(p, "20", 2) == 0 && p[4] == '-'); }
    CHECK(*p == '\n' || (unsigned char)*p >= 32);
  }
  free(text);
  CHECK_U(lines, 1);
}

/* * is any account, and any action. */
static void t_audit_any(void)
{
  static const struct { const char *line, *seen, *not_seen; } asks[] = {
    { "@audit * *", "@char give", NULL }, { "@audit * * 1h", "@char give", NULL }, { "@audit boss *", "@char give", "Anna" }, { "@audit anna *", "new account", "@char give" }, { "@audit * *give", "", "@char give" },
    { "@audit * give", "@char give", "new account" }, { "@audit ** *", "", "@char give" }, { "@audit * **", "", "@char give" }, { "@audit * * *", "", "@char give" }, { "@audit * * 1h 2h", "", "@char give" }, { "@audit nobody *", "", "@char give" },
    { "@audit * %", "", "@char give" }, { "@audit * _", "", "@char give" }, { "@audit % *", "", "@char give" }, { "@audit *", "@char give", NULL }, { "@audit", "@char give", NULL }
  };
  game g;
  client a, b;
  size_t i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &b, "anna");
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@char give anna coin", "Done.");
  settle(&g);
  settle_log(&g);
  expect(&g, &a, "@save", "");
  settle(&g);
  expect(&g, &a, "@status", "Last save");
  CHECK(!client_saw(&a, "none since"));
  for (i = 0; i < ARRAY_LEN(asks); i++) {
    time_test_advance_ms(1000);
    expect(&g, &a, asks[i].line, *asks[i].seen ? asks[i].seen : "\r\n");
    rounds(&g, 20);
    client_read(&a);
    if (asks[i].not_seen && client_saw(&a, asks[i].not_seen)) { fprintf(stderr, "  %s: %.*s\n", asks[i].line, (int)a.in.len, a.in.data); CHECK(0); }
    if (client_saw(&a, "for more")) { buf_clear(&a.in); SEND(&a, "q\r\n"); CHECK(wait_for(&g, &a, "> ")); }
  }
  client_close(&a);
  client_close(&b);
  server_close(g.v);
  CHECK_OK(game_open(&g));
  sign_in(&g, &a, "boss");
  expect(&g, &a, "1", "> ");
  expect(&g, &a, "@status", "none since the start");
  client_close(&a);
  game_close(&g);
}

/* A handler that never comes to an end takes the whole order back. */
static void t_endless(void)
{
  static const char *const lines[] = { "@ref unset $ n", "@ref move $ boss", "@char give boss chain", "@ref move $ 1 0 0", "@ref set $ x 1", "@ref delete $", "@terrain set mire 0 0 0", "@char move boss 1 0 0" };
  game g;
  client a;
  char line[80], id[30];
  const char *l = lines[test_row()], *at = strchr(l, '$');
  uint64_t things;
  bag_content(&g);
  write_file(&g, "objects/chain.lua", "object { id = 'chain' }\nlocal function on(self, event) if world.data.armed then world.location(0, 0, 0):create('chain') end end\nfunction all(self, event) on(self, event) end\n"
             "listen { activity = 'create', handler = 'all' }\nlisten { activity = 'enter', handler = 'all' }\nlisten { activity = 'update', handler = 'all' }\nlisten { activity = 'delete', handler = 'all' }\nlisten { activity = 'leave', handler = 'all' }");
  write_file(&g, "objects/mire.lua", "object { id = 'mire' }\nfunction all(self) if world.data.armed then world.location(0, 0, 0):create('chain') end end\nlisten { activity = 'create', handler = 'all' }\nlisten { activity = 'enter', handler = 'all' }");
  write_file(&g, "commands/arm.lua", "command {} function cmd_arm(pc) local c = pc.location:create('chain', { n = 1 }) pc.location:create('chain') pc:tell('Number ' .. c.id .. '.') end");
  write_file(&g, "commands/go.lua", "command {} function cmd_go(pc) world.data.armed = true pc:tell('Now.') end");
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "arm", "Number ");
  (void)sprintf(id, "%.20s", strstr(a.in.data, "Number ") + 7);
  id[strcspn(id, ".")] = 0;
  expect(&g, &a, "go", "Now.");
  things = total_of(&g, "chain");
  (void)sprintf(line, "%.*s%s%s", (int)(at ? (size_t)(at - l) : strlen(l)), l, at ? id : "", at ? at + 1 : "");
  buf_clear(&a.in);
  client_send(&a, line, strlen(line));
  SEND(&a, "\r\n");
  CHECK(wait_either(&g, &a, "Type yes to do it: ", "> "));
  if (client_saw(&a, "Type yes")) expect(&g, &a, "yes", "> ");
  finish(&g);
  if (!client_saw(&a, "Nothing was changed")) { fprintf(stderr, "  %s: %.*s\n", line, (int)a.in.len, a.in.data); CHECK(0); }
  CHECK_U(total_of(&g, "chain"), things);
  CHECK(player(&g, "boss")->at.x == 0);
  expect(&g, &a, "count", "coins 3 purse 1 bag 7.");
  client_close(&a);
  game_close(&g);
}

/* While the server runs, a file becomes a pipe that nobody writes to, a
 * directory, a link to itself, or a device that never ends. */
static const struct { const char *path, *order, *says; } in_the_way[] = {
  { "mud.conf.lua", "@config reload", "Nothing was changed." },
  { "content/objects/coin.lua", "@script check objects/coin.lua", "" }, { "content/objects/coin.lua", "@script reload objects/coin.lua", "" }, { "content/objects/coin.lua", "@script reload all", "" },
  { "content/commands/look.lua", "@script reload all", "" }, { "content/chargen.lua", "@script reload all", "" }, { "content/commands", "@script reload all", "" }, { "content", "@script reload all", "" },
  { "content/maps/two.lua", "@map check two", "" }, { "content/maps/two.lua", "@map import two", "" }, { "content/maps", "@map list", "" },
  { "var/log", "@log server", "" }, { "var/backup", "@backup now", "" }
};

static void t_in_the_way(void)
{
  const size_t row = test_row() / 4;
  const int kind = (int)(test_row() % 4);
  char path[600];
  int i;
  game g;
  client a;
  bag_content(&g);
  CHECK_OK(dir_make(test_path("content/maps")));
  write_file(&g, "maps/two.lua", "map { origin = { x = 50, y = 50 }, legend = { ['.'] = 'floor' }, rows = { '..' } }");
  strcpy(g.cfg.path, test_path("mud.conf.lua"));
  CHECK_OK(file_write_all(g.cfg.path, "return {}", 9));
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  (void)snprintf(path, sizeof path, "%s", test_path(in_the_way[row].path));
  (void)rename(path, test_path("away"));
  if (kind == 0) CHECK(mkfifo(path, 0600) == 0);
  else if (kind == 1) CHECK(mkdir(path, 0700) == 0);
  else CHECK(symlink(kind == 2 ? path : "/dev/zero", path) == 0);
  for (i = 0; i < 3; i++) {
    buf_clear(&a.in);
    client_send(&a, in_the_way[row].order, strlen(in_the_way[row].order));
    SEND(&a, "\r\n");
    CHECK(wait_either(&g, &a, "Type yes to do it: ", "> "));
    if (client_saw(&a, "Type yes")) expect(&g, &a, "yes", "> ");
    if (!client_saw(&a, in_the_way[row].says)) { fprintf(stderr, "  %s: %.*s\n", in_the_way[row].order, (int)a.in.len, a.in.data); CHECK(0); }
    expect(&g, &a, "look", "> ");
    expect(&g, &a, "@save", "Everything is saved.");
  }
  /* As soon as the file is back, everything is as before. */
  CHECK(remove(path) == 0);
  (void)rename(test_path("away"), path);
  seconds(&g, 2);
  expect(&g, &a, "@script reload all", "The new version is running");
  expect(&g, &a, "@backup now", "> ");
  expect(&g, &a, "count", "coins ");
  client_close(&a);
  game_close(&g);
}

/* An admin clears a chunk, whatever hears of it. */
static const struct { const char *listens, *fill; unsigned long made, stay; } clearings[] = {
  { "", "for i = 1, 5 do pc.location:create('toy', { mark = i }) end", 5, 0 },
  { "", "pc.location:create('toy', nil, 100000)", 100000, 0 },
  { "", "for i = 0, 2999 do world.location(i % 32, i // 32 % 32, 0):create('toy', { mark = i }) end", 3000, 0 },
  { "", "for i = 0, 499 do local r = world.location(i % 32, i // 32 % 32, 0):create('box', { mark = i }) r.contents:create('toy', { mark = 1 }) end", 0, 500 },
  { "", "local at = world.location(32, 0, 0) for i = 1, 50 do at:create('toy', { mark = i }) pc:create('toy', { mark = i }) pc.location:create('toy', { mark = i }) end", 50, 100 },
  { "listen { activity = 'delete', scope = 'here', handler = 'heard' } function heard(self, event) self.n = (self.n or 0) + 1 end", "for i = 1, 900 do pc.location:create('toy', { mark = i }) end pc.location:create('ear')", 900, 0 },
  { "listen { activity = 'delete', scope = 20, handler = 'heard' } function heard(self, event) error('no') end", "for i = 0, 2999 do world.location(i % 20, i // 20 % 20, 0):create('toy', { mark = i }) end pc.location:create('ear')", 3000, 0 },
  { "listen { activity = 'delete', scope = 'here', handler = 'heard' } function heard(self, event) while true do end end", "for i = 1, 60 do pc.location:create('toy', { mark = i }) end pc.location:create('ear')", 60, 0 },
  { "listen { activity = 'delete', scope = 'here', handler = 'heard' } function heard(self, event) for i = 1, 30000 do end end", "for i = 1, 200 do pc.location:create('toy', { mark = i }) end pc.location:create('ear')", 200, 0 },
  { "listen { activity = 'delete', scope = 'here', handler = 'heard' } function heard(self, event) for r in self.container:each() do if r ~= self then r:delete() end end end", "for i = 1, 45 do pc.location:create('toy', { mark = i }) end pc.location:create('ear')", 0, 0 },
  { "listen { activity = 'delete', scope = 'here', handler = 'heard' } function heard(self, event) for i = 1, 4 do self.container:create('coin', { n = i }) end end", "for i = 1, 90 do pc.location:create('toy', { mark = i }) end pc.location:create('ear')", 90, 0 }
};

static void t_clear(void)
{
  const size_t row = test_row();
  char text[700];
  unsigned long done = 0, n;
  int i;
  game g;
  client a;
  bag_content(&g);
  g.cfg.v[CFG_ACT_QUEUE_MAX] = 100;
  g.cfg.v[CFG_OBJ_REFS_MAX] = 5000;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 1000;
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 20000000;
  write_file(&g, "objects/toy.lua", "object { id = 'toy' }");
  write_file(&g, "objects/box.lua", "object { id = 'box', holds = {} }");
  (void)snprintf(text, sizeof text, "object { id = 'ear' } %s", clearings[row].listens);
  write_file(&g, "objects/ear.lua", text);
  (void)snprintf(text, sizeof text, "command {} function cmd_fill(pc) %s pc:tell('Filled.') end", clearings[row].fill);
  write_file(&g, "commands/fill.lua", text);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "fill", "Filled.");
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 100;
  g.cfg.v[CFG_SCRIPT_COMMAND_INSTR] = 2000000;
  for (i = 0; i < 2000; i++) {
    const char *p;
    buf_clear(&a.in);
    SEND(&a, "@object clear toy\r\n");
    CHECK(wait_either(&g, &a, "Type yes to do it: ", "There is no toy"));
    if (client_saw(&a, "There is no toy")) break;
    expect(&g, &a, "yes", " are deleted");
    buf_add_c(&a.in, 0);
    a.in.len--;
    p = strstr(a.in.data, " are deleted");
    while (p > a.in.data && p[-1] >= '0' && p[-1] <= '9') p--;
    n = strtoul(p, NULL, 10);
    CHECK(n > 0);
    done += n;
  }
  fprintf(stderr, "  %lu deleted in %d steps\n", done, i);
  CHECK(i < 2000);
  if (clearings[row].made) CHECK_U(done, clearings[row].made);
  CHECK_U(total_of(&g, "toy"), clearings[row].stay);
  finish(&g);
  client_close(&a);
  game_close(&g);
}

/* A server started again with less memory than one place needs: nobody can go
 * there and everybody is told why. With enough of it an admin clears the place
 * from the menu, and then a little is enough again. */
static void t_too_full(void)
{
  game g;
  client a, me;
  int i;
  uint64_t little;
  bag_content(&g);
  g.cfg.v[CFG_WORLD_UNLOAD_SEC] = 1;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 30000;
  write_file(&g, "objects/toy.lua", "object { id = 'toy' }");
  write_file(&g, "commands/fill.lua", "command {} function cmd_fill(pc) for i = 1, 900 do pc.location:create('toy', { text = ('x'):rep(3000) .. i }) end pc:tell('Filled.') end");
  CHECK_OK(game_open(&g));
  boss(&g, &me, "boss");
  sign_up(&g, &a, "anna");
  expect(&g, &a, "", "Choose 1-");
  expect(&g, &a, "1", "Your name? ");
  expect(&g, &a, "Anna", "> ");
  little = mem_used(MEM_WORLD) + 1500000;
  expect(&g, &a, "fill", "Filled.");
  CHECK(mem_used(MEM_WORLD) > little);
  expect(&g, &a, "quit", "Choose 1-");
  settle(&g);
  for (i = 0; i < 20 && mem_used(MEM_WORLD) > little; i++) seconds(&g, 1);
  mem_set_limit(MEM_WORLD, little);
  CHECK(mem_used(MEM_WORLD) < little / 4 * 3);
  for (i = 0; i < 3; i++) {
    expect(&g, &a, "1", "Choose 1-");
    if (!client_saw(&a, "The world is too full at the moment. Please try again later.")) { fprintf(stderr, "  %.*s\n", (int)a.in.len, a.in.data); CHECK(0); }
    expect(&g, &me, "@object clear toy 0 0 0", "That place cannot be loaded now: out of memory.");
    seconds(&g, 1);
  }
  CHECK_U(ask_db(&g, "SELECT count(*) FROM pragma_quick_check WHERE quick_check <> 'ok'"), 0);
  mem_set_limit(MEM_WORLD, 256u << 20);
  for (i = 0; i < 100; i++) {
    buf_clear(&me.in);
    SEND(&me, "@object clear toy 0 0 0\r\n");
    CHECK(wait_either(&g, &me, "Type yes to do it: ", "There is no toy"));
    if (client_saw(&me, "There is no toy")) break;
    expect(&g, &me, "yes", " are deleted");
  }
  CHECK(i < 100);
  settle(&g);
  for (i = 0; i < 20 && mem_used(MEM_WORLD) > little; i++) seconds(&g, 1);
  mem_set_limit(MEM_WORLD, little);
  expect(&g, &a, "1", "> ");
  expect(&g, &a, "count", "coins 3 purse 1 bag 7.");
  client_close(&a);
  client_close(&me);
  game_close(&g);
}

/* What came from a spawner is cleared even if the spawner's place does not fit
 * into memory beside it. With enough memory the spawner knows. */
static void t_untold(void)
{
  const int enough = (int)test_row();
  game g;
  client me;
  int i;
  uint64_t one;
  char line[80];
  bag_content(&g);
  g.cfg.v[CFG_WORLD_UNLOAD_SEC] = 1;
  g.cfg.v[CFG_SCRIPT_COMMAND_MS] = 30000;                  /* on a slow machine, too */
  write_file(&g, "objects/toy.lua", "object { id = 'toy' }");
  write_file(&g, "objects/den.lua", "object { id = 'den' }");
  write_file(&g, "objects/pin.lua", "object { id = 'pin' }");
  write_file(&g, "commands/fill.lua", "command {} function cmd_fill(pc) local far = world.location(1000, 0, 0) local den = pc.location:create('den') far:create('pin')\n"
             "for i = 1, 200 do den:spawn('toy', { mark = i }):move_to(far) end\n"
             "for i = 1, 500 do pc.location:create('coin', { text = ('x'):rep(3000) .. i }) far:create('coin', { text = ('x'):rep(3000) .. i }) end pc:tell('Filled.') end");
  write_file(&g, "commands/more.lua", "command {} function cmd_more(pc) local far = world.location(1000, 0, 0) for i = 1, 3 do pc.location:find_one{ object = 'den' }:spawn('toy', { mark = i }):move_to(far) end pc:tell('More.') end");
  write_file(&g, "commands/den.lua", "command {} function cmd_den(pc) pc:tell('It has ' .. pc.location:find_one{ object = 'den' }.spawned .. '.') end");
  write_file(&g, "commands/far.lua", "command {} function cmd_far(pc) pc:move_to(world.location(-1000, 0, 0)) pc:tell('Moved.') end");
  write_file(&g, "commands/home.lua", "command {} function cmd_home(pc) pc:move_to(world.location(0, 0, 0)) pc:tell('Back.') end");
  write_file(&g, "commands/wipe.lua", "command {} function cmd_wipe(pc) local toy = world.location(1000, 0, 0):find_one{ object = 'toy' } pc:tell('refused: ' .. tostring(not pcall(toy.delete, toy))) end");
  CHECK_OK(game_open(&g));
  boss_plays(&g, &me, "boss");
  one = mem_used(MEM_WORLD);
  expect(&g, &me, "fill", "Filled.");
  expect(&g, &me, "den", "It has 200.");
  one += (mem_used(MEM_WORLD) - one) / 4 * 3;              /* one of the two fits */
  expect(&g, &me, "far", "Moved.");
  settle(&g);
  for (i = 0; i < 20; i++) seconds(&g, 1);
  CHECK(mem_used(MEM_WORLD) < one / 4);
  if (!enough) mem_set_limit(MEM_WORLD, one);
  if (!enough) {                                           /* only that order may leave the spawner out */
    say_yes(&g, &me, "@object clear pin 1000 0 0", " 1 of pin", "none is left.");
    expect(&g, &me, "wipe", "refused: true");
    CHECK_U(total_of(&g, "toy"), 200);
  }
  for (i = 0; i < 100; i++) {
    buf_clear(&me.in);
    SEND(&me, "@object clear toy 1000 0 0\r\n");
    CHECK(wait_either(&g, &me, "Type yes to do it: ", "There is no toy"));
    if (client_saw(&me, "There is no toy")) break;
    expect(&g, &me, "yes", " are deleted");
    settle(&g);
    client_read(&me);
    CHECK(client_saw(&me, "There is no memory to load the spawners of ") == !enough);
  }
  CHECK(i > 0 && i < 100);
  settle(&g);
  mem_set_limit(MEM_WORLD, 256u << 20);
  expect(&g, &me, "home", "Back.");
  (void)sprintf(line, "It has %s.", enough ? "0" : "200");
  expect(&g, &me, "den", line);
  expect(&g, &me, "more", "More.");                       /* the next time nothing is short */
  say_yes(&g, &me, "@object clear toy 1000 0 0", " 3 of toy", "3 are deleted, and none is left.");
  settle(&g);
  client_read(&me);
  CHECK(!client_saw(&me, "There is no memory"));
  expect(&g, &me, "den", line);
  client_close(&me);
  game_close(&g);
}

/* What cannot be read is not deleted, and nobody is sent round in circles. */
static void t_clear_unreadable(void)
{
  const unsigned bad = 1 + (unsigned)test_row();           /* of five */
  unsigned i;
  game g;
  client a;
  char line[120];
  ref *r, *bags[5];
  bag_content(&g);
  CHECK_OK(game_open(&g));
  boss_plays(&g, &a, "boss");
  expect(&g, &a, "@spawn bag 5 3 3 0", "Done.");
  settle(&g);
  { location at; chunk *c; at.x = at.y = 3; at.z = 0; CHECK_OK(chunk_get(server_world(g.v), &at, &c)); r = c->at[chunk_index(&at)]->first; }
  for (i = 0; i < 5; r = r->next) if (r->owns) bags[i++] = r;
  for (i = 0; i < bad; i++) bags[(i * 2) % 5]->owns->broken = 1;
  say_yes(&g, &a, "@object clear bag 0 0 0", "This is deleted, with everything in it: 5 of bag", "> ");
  (void)sprintf(line, "%u are deleted, and %u that cannot be read stay.", 5 - bad, bad);
  if (!client_saw(&a, line)) { fprintf(stderr, "  %.*s\n", (int)a.in.len, a.in.data); CHECK(0); }
  (void)sprintf(line, "0 are deleted, and %u that cannot be read stay.", bad);
  say_yes(&g, &a, "@object clear bag 0 0 0", " of bag", line);
  CHECK_U(total_of(&g, "bag"), 1 + bad);
  for (i = 0; i < bad; i++) bags[(i * 2) % 5]->owns->broken = 0;       /* repaired */
  say_yes(&g, &a, "@object clear bag 0 0 0", " of bag", "and none is left.");
  CHECK_U(total_of(&g, "bag"), 1);
  finish(&g);
  client_close(&a);
  game_close(&g);
}

const test_case suite_admin[] = {
  { "clear_unreadable", t_clear_unreadable, T_ROWS(5) },
  { "untold", t_untold, T_ROWS(2) },
  { "too_full", t_too_full, T_PLAIN },
  { "clear", t_clear, T_ROWS(ARRAY_LEN(clearings)) },
  { "in_the_way", t_in_the_way, T_ROWS(4 * ARRAY_LEN(in_the_way)) },
  { "too_late", t_too_late, T_ROWS(4) },
  { "menu", t_menu, T_PLAIN },
  { "long_note", t_long_note, T_ROWS(12) },
  { "error_text", t_error_text, T_ROWS(13) },
  { "audit_any", t_audit_any, T_PLAIN },
  { "trace", t_trace, T_ROWS(ARRAY_LEN(traced)) },
  { "endless", t_endless, T_ROWS(8) },
  { "answers", t_answers, T_ROWS(ARRAY_LEN(answers)) },
  { "server", t_server, T_PLAIN },
  { "people", t_people, T_PLAIN },
  { "delete_full", t_delete_full, T_PLAIN },
  { "world", t_world, T_PLAIN },
  { "forget_object", t_forget_object, T_PLAIN },
  { "broken_script", t_broken_script, T_PLAIN },
  { "outsiders", t_outsiders, T_LONG },
  { "insecure", t_insecure, T_PLAIN },
  { "demoted", t_demoted, T_PLAIN },
  { "last_admin", t_last_admin, T_PLAIN },
  { "password", t_password, T_PLAIN },
  { "no_audit", t_no_audit, T_PLAIN },
  { "from_lua", t_from_lua, T_PLAIN },
  { "watch", t_watch, T_PLAIN },
  { "sessions", t_sessions, T_PLAIN },
  { "maintenance", t_maintenance, T_PLAIN },
  { "settings", t_settings, T_PLAIN },
  { "countdown", t_countdown, T_PLAIN },
  { "backup", t_backup, T_PLAIN },
  { "backup_clock", t_backup_clock, T_ROWS(6) },
  { "backup_fails", t_backup_fails, T_PLAIN },
  { "garbage", t_garbage, T_LONG },
  { "examples", t_examples, T_ROWS(ORDERS) },
  { "closing", t_closing, T_ROWS(8 * ORDERS) },
  { "late_ban", t_late_ban, T_ROWS(10) },
  { "uptime", t_uptime, T_ROWS(7) },
  { "words", t_words, T_ROWS(ARRAY_LEN(words)) },
  { "just_ended", t_just_ended, T_ROWS(32) },
  { "orders", t_orders, T_ROWS(ORDERS * ARRAY_LEN(hostile_words)) },
  { "gone", t_gone, T_PLAIN },
  { "changed_meanwhile", t_changed_meanwhile, T_PLAIN },
  { "saving_fails", t_saving_fails, T_ROWS(2) },
  { "spawn_forms", t_spawn_forms, T_PLAIN },
  { "what_failed", t_what_failed, T_PLAIN },
  { "log_names", t_log_names, T_PLAIN },
  { "typing_errors", t_typing_errors, T_PLAIN },
  { "wrong_passwords", t_wrong_passwords, T_PLAIN },
  { "sweep_people", t_sweep_people, T_SWEEP },
  { "sweep_server", t_sweep_server, T_SWEEP },
  { "sweep_world", t_sweep_world, T_SWEEP },
  { NULL, NULL, 0 }
};
