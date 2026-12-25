#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "sqlite3.h"

#include "log.h"
#include "platform_file.h"
#include "platform_net.h"
#include "server.h"

static const char usage[] =
  "mud [--config file]      run the server\n"
  "    --check-config       read the configuration and stop\n"
  "    --check-content      load every script and stop\n"
  "    --version\n";

static int say(const char *what, buffer *b)
{
  fprintf(stderr, "%s\n%.*s", what, (int)b->len, b->data ? b->data : "");
  buf_free(b);
  return 1;
}

static int check_content(const config *cfg)
{
  static world w;                                         /* large */
  script *s = NULL;
  buffer why;
  err e;
  buf_init(&why, MEM_GENERAL, 0);
  e = world_init(&w, cfg);
  if (e == ERR_OK) {
    e = script_open(&s, &w, cfg, NULL);
    if (e == ERR_OK) { e = script_load(s, NULL, 1, &why); script_close(s); }
    world_free(&w);
  }
  if (e != ERR_OK) return say("the content has problems:", &why);
  buf_free(&why);
  puts("the content is good");
  return 0;
}

int main(int argc, char **argv)
{
  config cfg;
  const char *file = NULL;
  int i, check_cfg = 0, check_scripts = 0;
  char dir[CONFIG_TEXT_MAX * 2 + 8];

  server *v;
  buffer why;
  err e;
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) file = argv[++i];
    else if (strcmp(argv[i], "--check-config") == 0) check_cfg = 1;
    else if (strcmp(argv[i], "--check-content") == 0) check_scripts = 1;
    else if (strcmp(argv[i], "--version") == 0) {
      printf("mud, with %s and SQLite %s\n", LUA_RELEASE, sqlite3_libversion());
      return 0;
    } else { fputs(usage, stderr); return 2; }
  }
  buf_init(&why, MEM_GENERAL, 0);
  config_defaults(&cfg);
  if (!file && file_exists("mud.conf.lua")) file = "mud.conf.lua";
  if (file && config_read_file(&cfg, file, &why) != ERR_OK) return say("the configuration has problems:", &why);
  if (check_cfg) { puts("the configuration is good"); return 0; }
  if (check_scripts) return check_content(&cfg);
  log_echo(1);
  (void)snprintf(dir, sizeof dir, "%s/%s/log", cfg.base_dir, cfg.var_dir);
  e = log_open(dir, (uint64_t)cfg.v[CFG_LOG_BYTES_MAX], (unsigned)cfg.v[CFG_LOG_KEEP]);
  if (e != ERR_OK) { fprintf(stderr, "cannot write logs in %s: %s\n", dir, err_text(e)); return 1; }
  (void)net_raise_fd_limit((size_t)cfg.v[CFG_NET_MAX_SESSIONS] + 64u);
  e = server_open(&v, &cfg, &why);
  if (e != ERR_OK) { log_close(); return say("the server cannot start:", &why); }
  buf_free(&why);
  e = signals_install(server_wake(v));
  if (e == ERR_OK) { log_info("listening on port %u", server_port(v)); server_run(v); }

  log_info("stopping");
  server_close(v);
  log_close();
  return e == ERR_OK ? 0 : 1;
}
