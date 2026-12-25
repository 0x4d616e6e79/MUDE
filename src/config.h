/* SPDX-License-Identifier: GPL-2.0-only */
/* mud.conf.lua, read in an empty Lua environment. */
#ifndef MUD_CONFIG_H
#define MUD_CONFIG_H

#include "buffer.h"
#include "error.h"

typedef enum config_id {
#define KEY(id, name, def, low, high, restart, meaning) CFG_##id,
#define BOOL(id, name, def, restart, meaning) CFG_##id,
#define TEXT(id, name, def, restart, meaning) CFG_##id,
#include "config_keys.h"
#undef KEY
#undef BOOL
#undef TEXT
  CFG_COUNT
} config_id;

#define MUD_VERSION "1.0.0"
#define CONFIG_TEXT_MAX 512

typedef struct config {
  int64_t v[CFG_COUNT];
  char content_dir[CONFIG_TEXT_MAX];
  char var_dir[CONFIG_TEXT_MAX];
  char base_dir[CONFIG_TEXT_MAX];    /* where the file is */
  char path[CONFIG_TEXT_MAX];        /* the file, empty for defaults */
} config;

void config_defaults(config *c);
/* On any problem *c is untouched and every problem is a line in problems. */
err config_read_file(config *c, const char *path, buffer *problems);
err config_read_text(config *c, const char *src, size_t n, buffer *problems);
/* One value from text, for @config set. */
err config_set(config *c, config_id id, const char *text, size_t n, buffer *problems);

/* A path below one of the configured directories, which are relative to the
 * file unless they start with a slash. rest may be NULL. */
void config_path(const config *c, const char *dir, const char *rest, char *out, size_t cap);

config_id config_find(const char *name, size_t n);   /* CFG_COUNT if unknown */
const char *config_name(config_id id);
const char *config_meaning(config_id id);
int config_needs_restart(config_id id);
void config_show(const config *c, config_id id, buffer *out);
void config_show_default(config_id id, buffer *out);
void config_show_range(config_id id, buffer *out);

#endif
