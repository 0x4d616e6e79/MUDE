/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared by the script_*.c files only. */
#ifndef MUD_SCRIPT_INT_H
#define MUD_SCRIPT_INT_H

#include "lauxlib.h"
#include "lmudstep.h"
#include "lua.h"
#include "lualib.h"

#include "console.h"
#include "log.h"
#include "script.h"
#include "widgets.h"

/* Proxies: what a script holds instead of a pointer. */
enum { P_REF = 1, P_BASE, P_CHARACTER, P_LOCATION, P_EVENT, P_SESSION, P_TEXT, P_KINDS };
#define PROXY_MAGIC 0x4d554450u
typedef struct proxy { uint32_t magic; uint32_t kind; uint64_t id; } proxy;

/* How a player is addressed for output and questions: a character number, or a
 * session number with the top bit set. */
#define TERM_SESSION ((uint64_t)1 << 63)

enum { FILE_OBJECT, FILE_COMMAND, FILE_LIB, FILE_MAP, FILE_CHARGEN, FILE_PROMPT, FILE_KINDS };

#define ALIASES_MAX 32
typedef struct command {
  str *name;
  str *aliases[ALIASES_MAX];
  unsigned alias_count;
  str *help;
  int64_t level;
  int fn;                        /* registry reference */
} command;

typedef struct script_file {
  char path[128];                /* "objects/goblin.lua" */
  int kind;
  int64_t loaded_at;
  uint64_t runs, errors, used_us;
  int disabled;
  int env;                       /* registry reference to its globals */
  int handle;                    /* libraries: what use() returned for it */
  object_def def;                /* only while loading */
  int has_object;
  str *object_name;
  command cmd;
  int fn_chargen, fn_migrate, fn_prompt;
  int64_t version;               /* chargen.lua */
  int busy;                      /* being loaded: a circle if use() finds it so */
  str **uses;                    /* the libraries it cannot do without */
  unsigned use_count, depth;
  unsigned long checked;         /* depth was found in this check */
} script_file;

typedef struct file_set { script_file **v; size_t count, cap; } file_set;

enum { TASK_COMMAND, TASK_STARTED, TASK_CHARGEN, TASK_LINE };
enum { WAIT_NONE, WAIT_READY, WAIT_TIME, WAIT_ANSWER };

typedef struct task {
  link all, ready;
  uint64_t id;
  int kind, state;
  lua_State *co;
  int co_ref;
  uint64_t actor;                /* the character it acts for; a session number for chargen */
  uint64_t owner;                /* the player who pays, 0 for the world */
  uint64_t due_ms;
  uint64_t asked;                /* the player whose answer it waits for */
  str *answer;                   /* NULL if the time ran out */
  str *line;                     /* TASK_LINE */
  int nargs;                     /* for the first resume */
  char path[128];
  int dead;                      /* dropped while it was running */
  chargen_done done;
  void *done_ctx;
} task;

typedef struct live_event { uint64_t serial; event *e; struct live_event *up; } live_event;

/* what: the activity, command or task that ran */
typedef struct script_error { int64_t at; char path[128], what[100]; str *text; } script_error;
#define ERRORS_KEPT 100

struct script {
  lua_State *L;                  /* the main thread of Lua, not of the server */
  lua_State *cur;                /* the one running now */
  world *w;
  const config *cfg;
  script_hooks hooks;

  /* Limits */
  lmud_steps steps;
  int running;                   /* inside a command or a load */
  int guarding;                  /* the limits were set for a command from the core */
  int tripped;                   /* 1: this handler must end, 2: the whole command */
  const char *trip_text;
  uint64_t deadline_us;
  long left_command, left_handler;
  long hook_count;
  unsigned handler_depth;

  /* What is loaded */
  file_set files;
  file_set staged;               /* while loading */
  int staging;
  const char *gone;              /* a file that is being taken out */
  unsigned long checks;
  str *tags[64];                 /* of the staged files: a list of their own, */
  unsigned tag_count;
  str *tags_next[64];            /* what the world's list will be, not owned, */
  unsigned char tag_slot[64];    /* and where each of the staged files' goes */
  script_file *opening;          /* the file whose main chunk is running */
  buffer *problems;
  int globals;                   /* registry reference */
  int metatables[P_KINDS];
  uint32_t char_version;

  /* Tasks */
  link tasks, ready;
  size_t task_count;
  uint64_t next_task;
  task *task;                    /* the one running */
  question *ask;                 /* what it wants to ask when it has committed */
  uint64_t ask_whom;
  uint64_t wait_ms;
  int yielded;                   /* WAIT_ */

  live_event *events;            /* handlers running now */
  uint64_t next_event;

  script_error errors[ERRORS_KEPT];
  size_t error_next;
  uint64_t error_count;

  buffer out, tmp;               /* scratch, kept so that a Lua error cannot leak it */
  chargen_result made;           /* being read from Lua */
  vtable *held;                  /* the values a search compares */
  char why[128];                 /* why a value was refused, if one was */
  seen_list seen;
  size_t said;                   /* bytes of output in this command */
  uint64_t lines;                /* that grew, so far: each has a number */

  struct map_plan *plan;         /* what the map file being read describes */

  uint64_t trace_id, trace_until;
  void (*trace_fn)(void *ctx, const char *p, size_t n);
  void *trace_ctx;
};

/* script_vm.c */
script *script_of(lua_State *L);
int must_stop(const script *s);
/* Work done inside C code, where no hook fires, in steps of about a nanosecond.
 * The clock is looked at after every eight million. Returns must_stop(), so
 * that a long loop can leave early; the script itself ends at its next instruction. */
int script_work(script *s, size_t units);
void trip(script *s, int level, const char *why);
void untrip(script *s);
void hook_on(script *s, lua_State *L);
/* Runs a C function with a pointer under the limits of one command. */
err script_protected(script *s, lua_State *L, lua_CFunction fn, void *arg);
void limits_begin(script *s);
void limits_end(script *s);
void note_error(script *s, const char *path, const char *what, const char *text, size_t n);
int message_handler(lua_State *L);
void traceback(lua_State *L, lua_State *co, const char *msg, int level);     /* pushes msg and the innermost calls */
script_file *find_file(const file_set *f, const char *path);
/* Makes a table and everything reachable from it read-only. */
void freeze(lua_State *L, int idx);
/* Pushes the table itself, or what a read-only one stands for. */
void table_inside(lua_State *L, int idx);
/* Raises when the table at idx has a key that is not in names, which ends with
 * NULL: a mistyped option should not be silently ignored. Anything but a table passes. */
void only_options(lua_State *L, int idx, const char *const *names, const char *what);
void only_list(lua_State *L, int idx, lua_Integer n, const char *what);
int stray_key(lua_State *L, int idx, lua_Integer n, const char *const *names);      /* never raises */
int safe_next(lua_State *L);
void open_sandbox(lua_State *L);
int raise_err(lua_State *L, err e, const char *what);
/* What a script gave, short enough for a message: the start of a text, a number,
 * or "a table". It stays on the stack. */
const char *shown(lua_State *L, int idx);
/* For the option at the top of the stack: raises "key must be what" unless ok. */
void need_option(lua_State *L, int ok, const char *key, const char *what);

/* script_api.c */
void open_api(lua_State *L);
void push_proxy(lua_State *L, int kind, uint64_t id);
void push_named(lua_State *L, uint64_t id);            /* whatever has this ID, or nil */
void push_container(lua_State *L, const container *c);
void push_value(lua_State *L, const value *v);
const char *a_kind(const proxy *p);                    /* "a character", "an object" */
/* Never raises. On ERR_OK the value is the caller's to release. */
err to_value(lua_State *L, int idx, value *out);
err to_mods(lua_State *L, int idx, vtable **out);      /* nil gives NULL */
err to_values(lua_State *L, int idx, size_t entries, vtable **out);  /* the same with a limit of its own */
proxy *to_proxy(lua_State *L, int idx);                /* NULL if it is none */
/* raise_err for what one of these three returned; it knows why. */
int raise_value(lua_State *L, err e, const char *what);
int reserved_name(lua_State *L, const char *p, size_t n);
world *need_world(lua_State *L);                       /* raises outside commands */
container *check_character(lua_State *L, int idx);
void push_escaped(lua_State *L, const char *p, size_t n);
/* A list of { "name", { values }, count = n } or names. Never raises; *why says
 * what is wrong. */
err to_supplies(lua_State *L, int idx, supply **out, uint32_t *count, const char **why);

/* Where a location, a character or a reference is on the map; 0 if it is not.
 * Raises for anything else and for what is gone. */
int place_of(lua_State *L, int idx, location *at);

/* script_term.c */
void add_terminal(lua_State *L, int methods);          /* members of characters and sessions */
int term_screen(lua_State *L);
/* Queued until the command commits. */
err tell_later(script *s, uint64_t whom, int kind, const char *p, size_t n);
enum { SAY_LINE, SAY_TEXT, SAY_PAGE, SAY_CLEAR, SAY_BELL };
uint64_t term_of(const container *c);                  /* 0 if nobody is there */
session *term_session(script *s, uint64_t whom);
uint64_t check_term(lua_State *L, int idx);            /* raises if it is no character or gone */

/* For whom something is drawn, and on what. */
typedef struct viewer { term_caps caps; uint64_t whom, self; } viewer;    /* self: a character, or 0 */
void view_for(lua_State *L, int idx, viewer *v);

/* script_text.c */
void open_text(lua_State *L);
void add_elements(lua_State *L, int methods);          /* box(), bar(), draw_map(), ... */
void add_text(lua_State *L, int members);              /* of pc.text */
int text_index(lua_State *L);
int term_text(lua_State *L);
void push_buffer(lua_State *L, buffer *b);             /* raises if the buffer failed */

/* What a script gave, for those functions. All of these raise when it is wrong. */
#define SAID_MAX 1048576u              /* bytes of output in one command */
#define TEXT_MAX 65536u                /* the longest text that layout takes, all cells together */
#define CELLS_MAX 100000               /* the longest list */
void check_text(lua_State *L, size_t n);
const char *need_text(lua_State *L, int idx, size_t *n);
const char *may_text(lua_State *L, int idx, const char *def, size_t *n);
lua_Integer fitted(lua_Number v, lua_Integer low, lua_Integer high);
buffer *scratch(lua_State *L);                         /* s->tmp, empty; for as long as no Lua runs */
void check_opts(lua_State *L, int idx, const char *const *names, const char *what);
cell opt_text(lua_State *L, int opts, const char *key);        /* stays on the stack, as the next two do */
cell opt_style(lua_State *L, int opts);
int opt_border(lua_State *L, int opts, const term_caps *caps, int def);
size_t opt_size(lua_State *L, int opts, const char *key, size_t def);
int as_align(lua_State *L, cell c);
lua_Integer list_len(lua_State *L, int idx);           /* never negative */
cell *cells_of(lua_State *L, size_t count, int *anchor);       /* anchor: a table that keeps texts alive */
void take_cell(lua_State *L, int anchor, cell *c, size_t *sum);        /* pops a value */

/* script_ui.c. Each takes its arguments from arg on and pushes a text. */
typedef void (*builder)(lua_State *L, int arg, const viewer *v);
void build_bar(lua_State *L, int arg, const viewer *v);
void build_bars(lua_State *L, int arg, const viewer *v);
void build_spark(lua_State *L, int arg, const viewer *v);
void build_graph(lua_State *L, int arg, const viewer *v);
void build_grid(lua_State *L, int arg, const viewer *v);
void build_panels(lua_State *L, int arg, const viewer *v);
void build_compass(lua_State *L, int arg, const viewer *v);
void build_tree(lua_State *L, int arg, const viewer *v);
void build_checklist(lua_State *L, int arg, const viewer *v);
void build_draw_map(lua_State *L, int arg, const viewer *v);
void build_minimap(lua_State *L, int arg, const viewer *v);
int term_progress(lua_State *L);

/* script_task.c */
void open_tasks(lua_State *L);
void add_tasks(lua_State *L, int methods);             /* run() */
void drop_task(script *s, task *t);
void answered(void *ctx, uint64_t tag, session *se, ask_outcome how, const char *p, size_t n);
/* May the running function wait? Raises if not. */
void need_wait(lua_State *L);
void trace_unheard(void *ctx, const event *e);
err run_handler(void *ctx, object *o, const listener *l, uint64_t self, event *e);

/* script_load.c */
void free_file(script *s, script_file *f);
void free_files(script *s, file_set *f);
void open_loader(lua_State *L);
/* Runs one file in a new environment. What is wrong goes to s->problems. */
err load_file(script *s, const char *path, int kind, script_file **out);
/* The same with limits of its own, unless another file loaded it already. */
err load_with_limits(script *s, const char *path, int kind);
/* Is it the path of a file below its directory, without .lua? "forest/oak" */
#define NAME_SEEN_MAX 400u             /* a longer name is found by its exact words only */
#define PLURAL_ROOM 8u                 /* more bytes than a plural adds */
#define CONTENT_PATH_MAX 110u          /* fits into script_file.path */
int content_path_valid(const char *p, size_t n);
const char *content_path_problem(size_t n);            /* why not */
#define FOLDERS_PROBLEM "the folders in it are too deep inside each other, or their names are too long"
const char *path_name(const char *path);               /* what follows the last slash */
void add_problem(script *s, const char *path, const char *text);
/* The file of this kind whose main chunk runs now. Raises when there is none. */
script_file *opening(lua_State *L, int kind, const char *what);

/* script_map.c */
int make_map(lua_State *L);                            /* map { } */

#endif
