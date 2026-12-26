/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The game's scripts: loading them, running commands, tasks and handlers, and
 * the limits none of them can escape. DESIGN.md section 7.
 */
#ifndef MUD_SCRIPT_H
#define MUD_SCRIPT_H

#include "session.h"
#include "world.h"

typedef struct script script;

/* What scripts need from the layer above. Any of them may be NULL. */
typedef struct script_hooks {
  void *ctx;
  session *(*session)(void *ctx, uint64_t id);          /* for character generation */
  void (*leave_game)(void *ctx, uint64_t char_id);      /* after the command commits */
  int (*may_run)(void *ctx, uint64_t char_id);          /* 0 while the player is on hold */
  void (*charge)(void *ctx, uint64_t char_id, uint64_t us);
  int (*name_free)(void *ctx, const char *p, size_t n); /* for ask_name; a hint only */
} script_hooks;

err script_open(script **out, world *w, const config *cfg, const script_hooks *hooks);
void script_close(script *s);

/* Loads content/. which is NULL for everything, or one path such as
 * "objects/goblin.lua". Nothing changes unless all of it is good; the problems
 * are lines of text. With commit 0 it is only a check. */
err script_load(script *s, const char *which, int commit, buffer *problems);

/* Runs the command in a line for a character (its container's ID). *known is
 * 0 if there is no such command, 1 if it ran, 2 if it could be several. */
#define WHICH_COMMAND "Which command do you mean? Please type more of it."
err script_command(script *s, uint64_t who, const char *line, size_t n, int *known);
/* The prompt line, with markup. */
err script_prompt(script *s, uint64_t who, buffer *out);
/* Tasks that can go on; stops when the slice is used. Returns how many ran. */
unsigned script_run_ready(script *s, uint64_t slice_us);
int script_is_ready(const script *s);
/* A command of this character can go on right away, so a prompt would come too early. */
int script_is_busy(const script *s, uint64_t char_id);
/* Every tick: timers that are due, and waits that are over. */
unsigned script_run_timers(script *s, uint64_t slice_us);
void script_tick(script *s);
/* Everything a leaving player's commands were waiting for ends quietly. */
void script_player_left(script *s, uint64_t char_id);

/* Character generation. done is called once, unless the session ends first or
 * script_chargen_end is called. made holds what the script returned, NULL if
 * it failed; it belongs to the caller of done, who must not keep it. */
typedef struct chargen_result {
  str *name;
  location start;
  uint32_t version;
  supply *supplies;
  uint32_t supply_count;
} chargen_result;
typedef void (*chargen_done)(void *ctx, uint64_t session_id, const chargen_result *made);
err script_chargen(script *s, uint64_t session_id, chargen_done done, void *ctx);
void script_chargen_end(script *s, uint64_t session_id);
uint32_t script_char_version(const script *s);
/* Runs migrate(char, from_version). */
err script_migrate(script *s, uint64_t who, uint32_t from);

/* The maps in maps/ and in the folders there, by name, without ".lua". A map is
 * called like its file; folders are only for order. */
typedef struct map_list { str **v; size_t count, cap; } map_list;
/* ERR_ARG and the reasons when a name is not possible or there twice. The good ones are listed. */
err script_maps(script *s, map_list *out, buffer *problems);
void script_maps_free(map_list *l);
const char *script_map_name(const char *path);
/* From a name, or a path below maps/, to the path. ERR_ARG when two are called so. */
#define MAP_PATH_MAX 128u
err script_map_find(script *s, const char *name, char path[MAP_PATH_MAX], buffer *problems);

/* Checks or performs an import. report receives lines of text. */
typedef struct map_hooks {
  void *ctx;
  /* 1 if this map put this object here before. NULL: nothing was. */
  int (*placed)(void *ctx, const char *map, const location *at, const str *object);
  /* Remembers it; part of the running command. */
  err (*place)(void *ctx, const char *map, const location *at, const str *object);
} map_hooks;
err script_map(script *s, const char *path, int import, const map_hooks *hooks, buffer *report);
/* Imports every map into a world that nobody will play in, which shows whether that works. */
err script_maps_try(script *s, buffer *problems);

/* For administration ------------------------------------------------------- */

typedef struct script_info {
  const char *path;
  int64_t loaded_at;
  uint64_t runs, errors, used_us;
  int disabled;
} script_info;
size_t script_count(const script *s);
void script_info_at(const script *s, size_t i, script_info *out);
err script_disable(script *s, const char *path, int off);
/* Recent errors, newest last, as text; path may be NULL. */
void script_errors(const script *s, const char *path, buffer *out);
uint64_t script_error_count(const script *s);
/* Every reference has something of this name, so no value can have it. */
int script_name_reserved(const char *p, size_t n);
void script_task_counts(const script *s, size_t *waiting, size_t *ready);
/* Calls fn with a line for everything a character or reference does or hears,
 * until the time is over. Only one trace runs at a time. */
void script_trace(script *s, uint64_t id, uint64_t until_ms, void (*fn)(void *ctx, const char *p, size_t n), void *ctx);

#endif
