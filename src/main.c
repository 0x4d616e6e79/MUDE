/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "sqlite3.h"

#include "account.h"
#include "admin.h"
#include "log.h"
#include "platform_file.h"
#include "platform_net.h"
#include "random.h"
#include "server.h"
#include "store.h"

static const char usage[] =
  "mud [--config file]      run the server\n"
  "    --check-config       read the configuration and stop\n"
  "    --check-content      load every script, try every map and stop\n"
  "    --check-db           read the whole database and stop\n"
  "    --make-admin <name>  make an account an admin; the server must not run\n"
  "    --version\n";

static int say(const char *what, buffer *b)
{
  fprintf(stderr, "%s\n%.*s", what, (int)b->len, b->data ? b->data : "");
  buf_free(b);
  return 1;
}

/* The code to end with: what was said may have got lost. */
static int said(void)
{
  if (fflush(stdout) == 0 && !ferror(stdout)) return 0;
  fputs("the answer cannot be written to the standard output\n", stderr);
  return 1;
}

static int check_content(const config *cfg)
{
  static world w;                                         /* large */
  script *s = NULL;
  buffer why;
  err e;
  buf_init(&why, MEM_GENERAL, 0);
  server_limits(cfg);
  e = world_init(&w, cfg);
  if (e == ERR_OK) {
    e = script_open(&s, &w, cfg, NULL);
    if (e == ERR_OK) {
      e = script_load(s, NULL, 1, &why);
      if (e == ERR_OK) e = script_maps_try(s, &why);
      script_close(s);
    }
    world_free(&w);
  }
  if (e != ERR_OK && why.len == 0) { buf_add_z(&why, err_text(e)); buf_add_c(&why, '\n'); }
  if (e != ERR_OK) return say("the content has problems:", &why);
  buf_free(&why);
  puts("the content is good");
  return said();
}

/* Both need the database for themselves, so they fail while a server runs. */
static int with_database(const config *cfg, const char *admin)
{
  char dir[CONFIG_TEXT_MAX * 2 + 8], password[PASSWORD_MADE_MAX];
  db *d;
  buffer why;
  err e;
  buf_init(&why, MEM_GENERAL, 0);
  config_path(cfg, cfg->var_dir, NULL, dir, sizeof dir);
  e = db_open(&d, dir, NULL, &why);
  if (e != ERR_OK) return say("the database cannot be opened:", &why);
  e = admin ? account_make_admin(d, cfg, admin, password, &why) : admin_check(db_main(d), &why);
  db_close(d);
  if (e != ERR_OK) return say(admin ? "that did not work:" : "the database has problems:", &why);
  buf_free(&why);
  if (!admin) { puts("the database is good"); return said(); }
  if (password[0]) {
    static const char tell[] = "The account is new. Its password, for one use: %s\n";
    if (printf(tell, password) < 0 || fflush(stdout) != 0) fprintf(stderr, tell, password);     /* nobody else knows it */
  }
  puts("It is an admin account now.");
  sys_wipe(password, sizeof password);
  return said();
}

int main(int argc, char **argv)
{
  config cfg;
  const char *file = NULL, *admin = NULL;
  int i, code, check_cfg = 0, check_scripts = 0, check_db = 0;
  char dir[CONFIG_TEXT_MAX * 2 + 8];
  server *v;
  buffer why;
  err e = process_init();
  if (e == ERR_OK) e = random_init();                      /* or every start would roll the same dice */
  if (e != ERR_OK) { fprintf(stderr, "the system does not work as it should: %s\n", err_text(e)); return 1; }
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) file = argv[++i];
    else if (strcmp(argv[i], "--check-config") == 0) check_cfg = 1;
    else if (strcmp(argv[i], "--check-content") == 0) check_scripts = 1;
    else if (strcmp(argv[i], "--check-db") == 0) check_db = 1;
    else if (strcmp(argv[i], "--make-admin") == 0 && i + 1 < argc) admin = argv[++i];
    else if (strcmp(argv[i], "--version") == 0) {
      printf("mud " MUD_VERSION ", with %s and SQLite %s\n", LUA_RELEASE, sqlite3_libversion());
      puts("This is free software under the GNU General Public License, version 2, and comes\nwithout any warranty. See the file LICENSE.");
      return said();
    } else { fputs(usage, stderr); return 2; }
  }
  buf_init(&why, MEM_GENERAL, 0);
  config_defaults(&cfg);
  if (!file && file_exists("mud.conf.lua")) file = "mud.conf.lua";
  if (file && config_read_file(&cfg, file, &why) != ERR_OK) return say("the configuration has problems:", &why);
  /* All that was asked for, up to the first that is not good. */
  if (check_cfg) puts("the configuration is good");
  if (check_scripts && (code = check_content(&cfg)) != 0) return code;
  if (check_db && (code = with_database(&cfg, NULL)) != 0) return code;
  if (admin) return with_database(&cfg, admin);
  if (check_cfg || check_scripts || check_db) return said();
  log_echo(1);
  config_path(&cfg, cfg.var_dir, "log", dir, sizeof dir);
  e = log_open(dir, (uint64_t)cfg.v[CFG_LOG_BYTES_MAX], (unsigned)cfg.v[CFG_LOG_KEEP]);
  if (e != ERR_OK) { fprintf(stderr, "cannot write logs in %s: %s\n", dir, err_text(e)); return 1; }
  (void)net_raise_fd_limit((size_t)cfg.v[CFG_NET_MAX_SESSIONS] + 64u);
  e = server_open(&v, &cfg, &why);
  if (e != ERR_OK) { log_close(); return say("the server cannot start:", &why); }
  buf_free(&why);
  e = signals_install(server_wake(v));
  if (e == ERR_OK) { log_info("listening on port %u", server_port(v)); server_run(v); }
  signals_quiet();
  log_info("stopping");
  code = e == ERR_OK ? server_exit_code(v) : 1;
  server_close(v);
  log_close();
  return code;
}
