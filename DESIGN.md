# MUD server design

A telnet MUD server: a small C core that knows nothing about the game, and a game built entirely from Lua scripts and data.

This file is the complete specification. It replaces any earlier design or coding-standard document for this project.

## Contents

1. [How to use this document](#1-how-to-use-this-document)
2. [Goals and scope](#2-goals-and-scope)
3. [Platform](#3-platform)
4. [Source layout](#4-source-layout)
5. [World model](#5-world-model)
6. [Activity and listeners](#6-activity-and-listeners)
7. [Lua scripting](#7-lua-scripting)
8. [Script examples](#8-script-examples)
9. [Map, chunks and movement](#9-map-chunks-and-movement)
10. [Network, input and output](#10-network-input-and-output)
11. [Sessions, accounts and characters](#11-sessions-accounts-and-characters)
12. [Administration](#12-administration)
13. [Runtime](#13-runtime)
14. [Persistence](#14-persistence)
15. [Errors and recovery](#15-errors-and-recovery)
16. [Configuration](#16-configuration)
17. [Build](#17-build)
18. [Tests](#18-tests)
19. [Build order](#19-build-order)

## 1. How to use this document

For Claude Code, or anyone else building this:

- Build in the order given in section 19. Finish a step, including its tests, before starting the next.
- "Must" marks a requirement. Struct fields, function names and file splits are suggestions; change them when the code reads better another way.
- C style is open: use any clear, consistent style. The fixed rules are the language rules in section 3 and the behavior described here.
- If something here turns out to be wrong or contradictory, stop and say so, then update this file along with the code.
- In step 1, create a short `CLAUDE.md` that points here and lists the build and test commands.

## 2. Goals and scope

| The C core does | Lua and data do |
| --- | --- |
| Connections, telnet, terminal output | Commands, wording, descriptions |
| Accounts, passwords, sessions, administration | Character generation, stats, classes, levels |
| Containers, references, saving | Every object: terrain, items, NPCs, afflictions, spawners |
| Spreading actions, matching filters | What any action means |
| Limits, rollback, logging, recovery | Combat, quests, economy, speech |

Goals, to be measured in step 10:

- 100 players in normal play, 500 connected sessions at most, on one game thread.
- 99% of commands finish within 50 ms of the line arriving, with 100 active players.
- No client input, script or disk failure can crash the server or corrupt the saved world.
- After a crash or power loss, the world restarts consistent and at most a few seconds old.
- New content, commands and tuning never need a C change.
- Scripts have a rich API. Any script can reach any part of the world, talk to any player, ask questions and draw on the terminal in full color, without knowing anything about ANSI, telnet or the network.

Out of scope for version 1: clustering, a web client, sound, an in-game map editor.

## 3. Platform

| Piece | Choice |
| --- | --- |
| Language | C90 plus the `<stdint.h>` types |
| System interface | POSIX sockets, `poll`, pthreads, `clock_gettime` (Linux and macOS) |
| Scripting | Lua 5.4.9, vendored, with one patch (section 7.3) |
| Database | SQLite, vendored single-file source |
| Password hashing | argon2 reference library, vendored |
| Encryption | A TLS proxy (stunnel) in front of a second port |

C90 means, in practice:

- No `//` comments, no declarations after statements, no `for (int i...)`, no designated initializers, no compound literals, no `inline`, no variadic macros, no variable-length arrays.
- No `long long` in our code. Use `uint64_t` and `int64_t`.
- Print 64-bit values by casting to `unsigned long` with `%lu`. This is 64 bits wide on 64-bit Linux and macOS, the only supported targets. A compile-time check must enforce it: `typedef char long_is_64_bits[sizeof(long) == 8 ? 1 : -1];`
- Compile with `-std=c90 -pedantic-errors` and `_POSIX_C_SOURCE=200809L`.
- Include third-party headers with `-isystem`. Compile third-party sources with their own flags.

Keep every direct POSIX call in `platform_*.c`, so the rest of the core can be tested with fakes.

Already checked on 64-bit Linux with both gcc and clang: the headers of Lua 5.4.9, SQLite 3.54.1, argon2, sockets, `poll` and pthreads all compile together under these flags with no warnings. The Makefile in section 17 builds and links them in both modes.

macOS differs in ways that Linux does not show:

- The limits of `<stdint.h>`, such as `UINT64_MAX`, are `long long`, which C90 refuses. Use `U64_MAX`, `I64_MAX` and `I64_MIN` from `error.h`.
- Strict POSIX hides a few names, such as `INADDR_LOOPBACK`. A file that needs one defines `_DARWIN_C_SOURCE` before its first include.
- What is sent to a socket of the same machine arrives a moment later. A test waits for what it expects, never for a number of rounds.
- A plain `fsync` can leave data in the disk's own memory (section 14).
- Threads get a stack of 512 KB.

## 4. Source layout

```
mud/
  README.md  BUILDING.md  DESIGN.md  CLAUDE.md  Makefile
  LICENSE                the GNU General Public License, version 2
  .github/workflows/     the tests and an installation on Linux and macOS (section 17)
  mud.conf.lua           configuration: every setting with its default
  src/                   the core
  tests/                 unit/  fuzz/  corpus/  soak/  service.sh
  third_party/           lua/  sqlite/  argon2/, each with its license
  content/               objects/  commands/  lib/  maps/  chargen.lua  prompt.lua
  setup/                 stunnel, systemd and launchd files, and how to run a server
  var/                   database, logs, backups (not in version control)
```

Suggested files in `src/`. Each group may use the groups above it, never the ones below.

| Group | Files | Purpose |
| --- | --- | --- |
| Base | `error`, `platform_net`, `platform_thread`, `platform_time`, `platform_file`, `memory`, `buffer`, `utf8`, `value`, `codec`, `queue`, `random`, `log`, `config`, `undo`, `fault` | No knowledge of the game |
| Storage | `db`, `db_sql.h` | SQLite: opening and checking the file, migrations, the writer and loader threads, backups. It knows rows and bytes, not the game. `db_sql.h` lists every statement |
| Network | `net`, `telnet`, `markup`, `output`, `textfmt`, `widgets`, `session`, `console`, `ratelimit` | Bytes in, safe text out. `textfmt` measures, wraps and frames text; `widgets` draws bars, charts, grids, panels and trees. `console` holds the questions a player still has to answer |
| World | `idmap`, `object`, `container`, `chunk`, `world`, `action`, `timer`, `sight`, `mapview`, `blob`, `store` | Locations, references, activity, and the map as a character sees it. `blob` turns containers and chunks into bytes and back; `store` loads, saves and unloads them |
| People | `auth`, `common_passwords.h`, `audit`, `account`, `character`, `signin` | Who players are. `auth` checks and hashes passwords on its own thread; `character` brings characters into the world and out of it; `signin` is the dialogue from the first question to the account menu. Character generation itself is a script task |
| Top | `script_vm`, `script_api`, `script_term`, `script_text`, `script_ui`, `script_task`, `script_load`, `script_map`, `admin`, `admin_server`, `admin_people`, `admin_net`, `admin_world`, `admin_script`, `server`, `main` | Lua: the sandbox, the world API, the terminal API, building text, the elements of the screen, waiting and tasks, loading and map files. Administration: `admin` is the dispatcher with all its checks, the others hold the commands. Main loop |

**License.** Everything outside of `third_party/` is under the GNU General Public License, version 2 only, and every file that can hold a comment begins with `SPDX-License-Identifier: GPL-2.0-only`. A library must be under terms that fit: Lua (MIT) and SQLite (public domain) do, and argon2 is used under CC0, because its other license, Apache 2.0, does not go together with version 2.

A file must not be called `limits.h`: it would hide the system header that Lua needs.

Lower groups reach Lua only through callbacks that `script_vm` registers at startup.

Strings are always a pointer and a length, never assumed to be null-terminated: telnet data and Lua strings can both contain zero bytes. `memory` wraps `malloc` so that it can count usage per area, enforce the limits in section 13.3, and fail on demand in tests.

## 5. World model

Five concepts run the game. Containers hold objects, characters perform actions, listeners on objects react, and filters decide which listener hears which action.

### 5.1 Objects and references

- **An object is one shared record.** The Manny Sword is object 99: its script, plus the data every copy has in common, such as name and base damage. It exists once.
- **A reference is one copy.** A thousand Manny Swords are a thousand references to object 99.
- **Modifiers make a copy different.** Each reference can carry values of its own, such as `durability`.

Rules:

1. Reads fall through: `sword.damage` is the copy's modifier if it has one, otherwise the object's value.
2. Plain writes go to the copy. `sword.durability = 9` changes one sword. `sword.base.damage = 12` changes every sword until the object's script is next loaded.
3. Copies stack. A reference has a `count`. Writing a modifier to a stack first splits off one copy with a new ID. References with the same object and identical modifiers merge when they meet in a container, unless they own a container, have a timer, came from a spawner or have spawned something. Merging happens when the outermost command commits, never while a script is running, so a script never sees a copy it holds disappear into a stack.
4. Reference and container IDs are 64-bit and never reused. A stale ID is simply not found. IDs with either of the top two bits set are not allocated: they name a location on the map directly (the location itself, its terrain or its region), so a bare location needs no record.
5. Deleting a reference deletes the container it owns and everything in it.
6. An object can be deleted only when no reference to it exists anywhere, loaded or not (`ref_total` is zero). A location whose terrain or region is the object counts as a copy.
7. An object can set `max_copies`. Creating one more fails.

### 5.2 Containers

There are exactly two kinds of container, characters and locations. Both hold objects, and every reference is in exactly one container.

| Kind | Holds | Belongs to |
| --- | --- | --- |
| Character | Stats, skills, afflictions, inventory | A player character, or an NPC reference |
| Location | Items, NPCs, spawners, doors | A place on the map, or a chest, bag or corpse reference (off the map) |

1. Stats are objects too. A character's strength is a reference to the shared `strength` object with the modifier `value = 14`.
2. An NPC is a reference in a location that owns a character container. A chest is a reference that owns a location container.
3. Players use the same character container as NPCs. Only a player's is linked to an account.
4. Player characters are not references and are never listed among the things in a location. A separate index says which characters stand where.
5. Moving a reference is one operation, so a copy can never be in two containers or in none. It emits `leave` in the old container and `enter` in the new one.
6. The core must refuse to put a container inside itself, or to nest deeper than `obj.nest_max`.
7. Containers support a fixed set of queries: by tag, by object, by reference ID, by value, and iterate.

### 5.3 Values

One value model is used for object data, modifiers and saves: nil, boolean, 64-bit integer, double, string, reference ID, and tables of these. Tables may not contain cycles. Size and depth are capped by configuration. Functions and other Lua types are rejected with a script error.

### 5.4 Data structures

```c
typedef struct value {
  uint8_t kind;                /* nil, bool, int, num, str, ref, table */
  union {
    int64_t i;                 /* also bool */
    double n;
    struct buffer *str;
    uint64_t ref_id;
    struct value_table *table;
  } as;
} value;

typedef struct object {        /* the shared record */
  uint32_t obj_id;
  uint32_t name_id;            /* interned "manny_sword" */
  uint64_t tags;               /* bitmask, at most 64 tag names in all */
  uint64_t ref_total;          /* copies in the whole world */
  uint64_t max_copies;         /* 0 = no limit */
  struct value_table *base;
  struct listener *listeners;
  uint32_t listener_count;
} object;

typedef struct reference {     /* one copy, or a stack */
  uint64_t ref_id;
  uint32_t obj_id;
  uint32_t count;
  uint64_t container_id;       /* where it is */
  uint64_t owns_id;            /* container it owns, 0 if none */
  uint64_t spawner_id;         /* spawner that made it, 0 if none */
  uint64_t timer_due_ms;       /* world time, 0 if none */
  struct value_table *mods;    /* NULL while unmodified */
  struct reference *next;
  struct reference *prev;
} reference;

typedef struct container {
  uint64_t container_id;
  uint8_t kind;                /* character or location */
  uint8_t is_dirty;
  uint32_t version;            /* for migrate() */
  uint64_t owner_ref;          /* NPC or chest that owns it, 0 if none */
  int32_t x, y, z;             /* only on the map */
  uint64_t tag_mask;           /* union of tags inside, to skip fast */
  uint64_t activity_mask;      /* activity names heard inside, hashed to 64 bits */
  reference *first;
} container;
```

## 6. Activity and listeners

Everything a listener can hear is an activity. There are two sorts.

- **A request** is something a character attempts: `search`, `move`, `take`, `attack`. Scripts invent the names. Listeners run before anything happens, and any of them can cancel it.
- **A fact** has already happened and cannot be cancelled. The core emits `create`, `delete`, `enter`, `leave`, `update` and `timer`. Scripts can emit their own, such as `death`.

The core has no built-in effects. `act` returns whether the request was allowed, and Lua carries out the result.

### 6.1 Actions

| Property | Meaning |
| --- | --- |
| `action` | The name |
| `distance` | How far it spreads, in locations. 0 is the character's own location, and the default |
| `direction` | One of eight compass directions, `up`, `down`, or `all` |
| `filter` | Tags; an object must have at least one to be reached |
| `target` | Optional: one reference or character. Replaces distance, direction and filter |
| `data` | Optional: any value (section 5.3). Listeners read it as `event.data` |

Area actions spread by symmetric shadowcasting out to `distance`. The distance between two locations is Euclidean, rounded to a whole number, so all eight neighbors are at distance 1. A direction limits this to a cone of `act.cone_degrees`; without a `distance` it means the next location. A location that blocks actions is itself reached, but nothing behind it is. A directional action does not reach the character's own location. `up` and `down` reach only the location directly above or below.

Area actions reach references in locations. They do not reach carried items. A targeted action reaches the target and, if the target is or owns a character container, the references inside it, so armor can react to an attack.

### 6.2 Listeners

A listener belongs to the shared object, so every copy listens the same way. Its filter is plain data that the core compares without entering Lua.

| Field | Values | Default |
| --- | --- | --- |
| `activity` | A request or fact name | Required |
| `scope` | `self`, `here`, `reach`, or a number of locations | `reach` |
| `actor` | `pc`, `npc`, `any` | `any` |
| `actor_tag` | The actor must hold an object with this tag | None |
| `handler` | Function name in the same file | Required |

| Scope | Hears |
| --- | --- |
| `self` | Activity about this reference: its timer, its creation, a change to its values |
| `here` | Activity that takes place in the container this reference is in |
| `reach` | Any activity that reaches this reference |
| A number | Activity that reaches it and began within that many locations |

Activity inside an owned container also reaches the owner, as `self`. A chest hears a coin dropped into it, and a goblin hears the timer of the poison it carries. A handler that cares which one it was compares `event.subject` with `self`. This is about facts: a request with a target reaches what section 6.1 says and nothing else, so a command that takes something out of a chest asks the chest too.

### 6.3 Processing order

1. Build the event. Facts have distance 0 unless the script gives one.
2. Find the containers it reaches, and skip any whose `activity_mask` lacks this activity.
3. Collect every match before running any handler. Order by distance, then reference ID, then as the listeners stand in their file. Whoever is reached in two ways, such as the owner of a container that an activity starts in and also passes, hears it once.
4. Run each handler in protected mode inside its own undo mark. Skip references that no longer exist.
5. If a handler fails, roll back its changes, log the error, and continue. If the activity is a request, a failed handler also cancels it, so a broken lock stays locked.
6. **Requests run at once**, nested inside the handler that made them, because the caller needs the answer.
7. **Facts are queued** and run in order once the current command or timer handler has finished. A fact that nobody it could reach listens to is not queued, and so does not count.
8. Every activity is one level deeper than its cause. Past `act.depth_max`, or `act.queue_max` facts, the whole command is rolled back and logged. When that command was a timer, the timer is switched off, or it would fail again for ever.
9. When the queue is empty, commit: send output and mark changed containers for saving.

`update` is emitted only when a value really changes. It carries `key`, `old` and `new`, so a script can react to a value crossing a line rather than being past it. `delete` carries the object's name as `key`, because the copy itself is already gone.

`event.actor` is the character whose request or command caused the activity, and is nil when a timer did. `event.subject` is the reference or character it happened to.

## 7. Lua scripting

### 7.1 Files

| Path under `content/` | Holds |
| --- | --- |
| `objects/*.lua` | One object each: `object { }`, its `listen { }` entries, its handlers |
| `commands/*.lua` | One command each: `cmd_<name>(pc, args)` and an optional `command { aliases, level, help }` with up to 32 aliases, which have 1 to 32 visible ASCII characters but no capitals, `@` or `{` |
| `lib/*.lua` | Shared functions, loaded with `use("lib/combat")` |
| `maps/*.lua` | Maps for import |
| `chargen.lua` | Character generation, `migrate(char, from_version)`, and `version`, a number (1 if left out) |
| `prompt.lua` | Returns the prompt line |

**Folders are only for order.** `objects/`, `commands/`, `lib/` and `maps/` may hold folders, up to eight inside each other: `objects/forest/oak.lua` is the object `oak`, and `maps/north/docks.lua` the map `docks`. A name may therefore stand in one folder only; the same name twice is a problem that tells both paths. Moving a file changes nothing in the world, but the scripts must then be loaded with `all`, because a single file cannot take the name of one that is still loaded. Only a library is called by its whole path, `use("lib/forest/paths")`. The names of folders follow the rule for files: small letters, digits and `_`, no digit at the start. Everything that ends in `.lua` is loaded or reported, never left out in silence, except what starts with a dot. That goes for all of `content/`: a script beside `chargen.lua`, or in a folder called `object`, is a problem which says that nothing loads it.

The first word typed is matched to a command by name, alias or unambiguous prefix. An alias of a single mark needs no space after it: `:smiles` is `: smiles`, unless something is called `:smiles`. The rest arrive as `args.text`, `args.words` and `args.dir` (the first word that names a direction, or else the command word itself when that does; `sou` is `south`). `args.verb` is the word that was typed. Words starting with `@` are never passed to Lua; they belong to section 12.

A file is UTF-8 text; the mark that some editors put at its start is skipped. Loading reads new files beside the old ones and switches only when all of them are good; that last step cannot fail. Before it, the loader checks that supplies exist, fit into a container and do not contain themselves, that no two commands claim one word, that every handler named in `listen` exists, and that there are at most 64 different tags. Files that are not being loaded are checked against the new ones too: what is accepted while the server runs must also load when it starts again. Problems are listed one per line, each with its file and at most 400 characters. A reloaded library is replaced in every file that uses it.

Loading the path of a file that is gone takes it out of the game, unless another file still needs it: an object that something else carries or holds, or a library that another file uses while it loads. An object whose file is gone stays in the world as a placeholder without values. While files load, the API that touches the world is refused, and the deadline is ten times `script.command_ms`. What a file gives must be exactly what is described here: an unknown option, or a name in a place for a list (`tags = { item = true }`), refuses the file with a reason, because a silent mistake is hard to find.

### 7.2 API

The whole API is available in every script: commands, handlers, timers, tasks, libraries, the prompt and character generation. The only exceptions are stated where they apply.

Anything done with a character, location or reference returns it, so calls can be chained, unless there is something else to return (`add`, `create`, `split`, `spawn`) or nothing left (`delete`). A call that fails has changed nothing, also when a `pcall` catches the error. Two proxies for the same thing are equal with `==`, but as a table key use `ref.id`. A table read from a reference is a copy: to change it, store it again.

**Containers.** Characters and locations are both containers.

| Member | Does |
| --- | --- |
| `find{ }`, `find_one{ }`, `count{ }`, `each()` | Search the contents. A list, the first match, the number of copies, an iterator |
| `create(object, mods, n)` | Make `n` copies (default 1) and return the reference |
| `get(object)`, `set(object, value)`, `add(object, n)` | The short way to a stat: the `value` of the first such object here. `get` gives nil without one, `set` creates it, `add` stays at or below its `max` and returns the new value. A whole number that grows too large stays at the largest one; it never turns negative |
| `owner` | The reference that owns this container, or nil |
| `emit(name, distance, data)` | Emit a fact here |
| `tell(text, except)` | Write to every player here |

`find` takes `tag`, `object` or `ref`. `match` compares words with the start of each word in the name, as a player would type them (`match = "br sw"` finds a broad sword, and so does `"broad swords"`). `where` is a function that decides, and `limit` stops after so many that were let through. Any other key is compared with the reference's value: `find{ tag = "weapon", wielded = true }`. It returns a snapshot, so a loop may move or delete what it finds.

**Locations** add:

| Member | Does |
| --- | --- |
| `x`, `y`, `z` | Position; nil for a chest or bag |
| `terrain`, `region` | References, or nil |
| `set_terrain(object, mods)`, `set_region(object)` | Change the location |
| `characters()` | Every character here, players and NPCs |
| `neighbor(dir)`, `exits()` | The next location; a list of the directions a character could step |
| `blocks_move`, `blocks_actions` | Whether anything here blocks |

**Characters** add:

| Member | Does |
| --- | --- |
| `name`, `is_pc`, `is_muted`, `level`, `idle`, `online` | Read-only facts |
| `owner`, `location` | The NPC's reference; where it stands |
| `act{ }`, `step(dir)`, `move_to(location)` | Section 6.1; section 9; teleport. `act("name", { })` is the same as `act{ action = "name" }` |
| `run(line)` | Queue a command as if the player had typed it: a single line, and never an `@` command |
| `leave_game()` | Return to the account menu, as soon as the command is over. What the player has typed ahead is for the menu |
| Terminal members | Section 7.4. On an NPC they do nothing, so a script need not check |

**References** have any value by name, and:

| Member | Does |
| --- | --- |
| `id`, `object`, `count`, `copies`, `base`, `spawned` | The ID as text, the object's name, the size of the stack, how many copies of the object are in memory, the shared values, live copies it spawned |
| `container`, `contents`, `location`, `holder` | What it is in; the container it owns; the location it is ultimately in; the character carrying it, or nil |
| `has_tag(tag)`, `tags()`, `values()` | Look at it. `values` is a table of everything, own and shared |
| `split(n)`, `move_to(container)`, `replace(object, mods)`, `delete()`, `set{ }` | Change it. `set` stores several values at once, either all of them or none. `replace` keeps what is inside when both objects own the same kind of container |
| `after(seconds)`, `cancel_timer()`, `timer` | Its one timer; `after` replaces it. `timer` is the seconds left, or nil |
| `emit(name, distance, data)` | Emit a fact about this reference |
| `spawn(object, mods)` | Create beside it and count it in `spawned` |

These names cannot be used for values, on objects or as modifiers; the loader and the assignment say so. The name of a value has at most 64 bytes, and an object at most 1,000 values. Nothing can be stored in a character, location or event, only in references.

**World**

| Member | Does |
| --- | --- |
| `location(x, y, z)`, `object(name)`, `objects(tag)` | A location; an object's shared values; a list of object names |
| `find{ }` | Search every loaded container. Takes `limit`, 100 by default |
| `ref(id)` | The reference with that ID, or nil |
| `pcs()`, `find_pc(name)`, `pcs_in_range(location, distance)` | Players in the world |
| `locations_in_range(location, distance)`, `can_see(a, b)` | The same spreading rules as actions, so walls stop speech |
| `distance(a, b)`, `direction(a, b)`, `path(a, b, max)` | Geometry; `path` returns a list of directions or nil. Between two levels all three are nil |
| `tell_all(text, except)` | Write to every player |
| `time()`, `date()` | World seconds; the real date and time as a table |
| `commands(pc)` | The commands this player may use, each with `name`, `aliases`, `help` and `level` |
| `data` | A reference that always exists, for world-wide values: `world.data.season = "winter"` |

**Events** have `activity`, `actor`, `subject`, `origin`, `distance`, `depth`, `key`, `old`, `new`, `late`, `data`, `is_request`, `cancelled` and `cancel()`. An event is usable only until its handler returns. A script cannot emit the facts that belong to the core, such as `create`.

**Global functions**

| Function | Does |
| --- | --- |
| `random(low, high)`, `chance(percent)`, `pick(list)`, `pick_weighted{ gold = 1, silver = 5 }`, `shuffle(list)`, `dice("2d6+1")` | Chance. `pick` returns the item and its number, `shuffle` a new list |
| `clamp(n, low, high)`, `round(n, digits)` | Numbers. `digits` is 0 by default, and at most 15 either way: `round(1234, -2)` is 1200. Halves go up: `round(-2.5)` is -2 |
| `use(path)`, `log(text)`, `print(...)`, `warn(...)` | A shared library; a line in the script log, or a warning there. After 4,096 bytes it is cut |
| `start(fn, ...)`, `wait(seconds)` | Section 7.5 |
| `text` | Building text, section 7.4 |

### 7.3 Sandbox

1. One Lua state, used only on the main thread. Each file has its own environment.
2. Script globals, and the tables they lead to, are read-only after loading. A `local` of a file cannot be protected this way; a script that keeps its state there loses it at the next reload and is not rolled back. Anything to be remembered must be a modifier, because rollback covers containers and not Lua variables.
3. Available: `string` without `dump`, `table`, `math` without its random functions, `utf8`, and the basic functions without `load`, `loadfile`, `dofile`, `require` and `collectgarbage`. No `io`, `os`, `debug`, `package` or `coroutine`. Refuse `__gc` in metatables. The shared libraries and the string metatable are read-only, so one script cannot change them for another.
4. Load source text only, never precompiled bytecode.
5. Proxies are userdata holding an ID, never a pointer. Every access looks the ID up. Using a deleted copy is a script error.
6. World data is read/write. Core data (account level, names, sessions, configuration) is read-only. Password hashes and addresses are not exposed at all.

A handler or command must not be able to run for long. That takes all of these limits together:

| Limit | How |
| --- | --- |
| Instructions, per handler and per command | A count hook every 1,000 instructions |
| Wall-clock deadline per command | Checked in the same hook |
| Output to players, 1 MiB between two waits | Counted by every function that writes, `progress` included; past it they raise "limit reached" |
| Total Lua memory | The allocator passed to `lua_newstate` |
| Largest single block, 4 MiB | The same allocator; keeps any one string operation short |
| Lua stack, 50,000 values | Patched into `luaconf.h`. A function that calls itself for ever gets "stack overflow" and its line after some 16,000 calls; Lua's own limit is a million, which takes longer than a command may |
| Work inside C library loops | A step counter patched into Lua's string and table libraries |
| Work inside C between two hooks | A second counter, `work`, in units of about a nanosecond. Past 8 million the clock is looked at, wherever that is |

These are easy to miss, and testing against Lua 5.4 confirmed them all:

- **Standard `pcall` swallows the limit.** A script looping on `pcall(function() while true do end end)` survives every trip. Replace `pcall` and `xpcall` with versions that re-raise when a "limit tripped" flag is set. A trip of a command limit stays set until the next command. A trip of a handler limit is cleared by the core, and only the core, once that handler has been rolled back.
- **Library loops run inside C, where the hook never fires.** `string.find(("a"):rep(200), ("a-"):rep(4) .. "b")` ran for about 18 seconds. Patterns are not the only case. Each of these also hung: `(""):rep(1e15)`; a plain `find` of a long string in a longer one; `table.move({}, 1, 1e15, 2)`; `table.insert`, `remove`, `sort` and `concat` on a table whose `__len` lies. Count steps in all of these loops, charge them to the current command, and raise an error past `script.pattern_steps`.
- **Single operations on long operands add up.** A thousand instructions may compare, convert or measure a thousand strings of 2 MB each, or walk an emptied table of 200,000 places with `next`. So everything in C that a script can make long adds its size to `work`: allocation; comparing strings and looking up long ones; `tonumber`; every function of `utf8`; passing on many arguments; and in the core every value copied, location looked at, reference searched, listener asked and text laid out. To charge too much costs nothing but a look at the clock, a millionth of the time it guards; to charge nothing is a way to hold up everybody. The rule for a new function: if a script can make it take more than about 50 microseconds, it charges for it.
- **Some sizes need an end of their own**, because one call must not take long either. A numeral longer than 1,000 characters is not a number. Strings are compared by their bytes, not by `strcoll`. The text functions take 64 KiB at once, all cells together, and make at most 1 MiB. A value is measured while it is copied and refused as soon as it passes `value.bytes_max`: a table that contains itself twice, twenty levels deep, would otherwise become a million tables first.
- **`xpcall` runs its message handler inside the hook.** When the count hook raises the error, Lua calls the script's handler at once, while hooks are switched off. `xpcall(function() while true do end end, function() while true do end end)` then never ends. Once a limit has tripped, no handler of a script is called.
- **Big strings are slow between hooks.** A thousand instructions is enough for hundreds of 4 MiB `rep` calls, over two seconds of work. That is why the allocator counts as `work` too.
- **Leaving many nested `pcall`s takes long.** At each one Lua walks over all the calls that are left: `local function f() return pcall(f) and pcall(f) end` held up the server for almost three seconds after its limit. Once a limit has tripped, an error therefore leaves the coroutine at once. Before that, walking over calls counts as `work`.
- **A traceback of a deep stack is slow.** Lua's own walks the whole stack again for each line it shows: three quarters of a second after an endless recursion. Ours shows the innermost 20 calls.
- **Lua has bugs of its own, and a script can reach them.** With 5.4.7, `local f = ("a"):rep(200000):gmatch(("a?"):rep(200000))` and then `pcall(f)` twice killed the whole server, and a table as its own `__newindex` made the interpreter use memory it had freed. Keep the vendored Lua current. The test `results.interpreter` runs some 40 such programs directly in it, so an upgrade shows at once whether they are gone.
- **A block that shrinks never fails.** Lua relies on it while it collects garbage, so the allocator keeps the old block when the system has no smaller one.
- **The counter may trip anywhere, so it raises nothing.** It sets the flag and asks for the hook at the next instruction, which raises the error where Lua allows it. If a script is catching errors at that moment, the log gets the reason of the limit, not the error caught last.

The changes to Lua are `third_party/lua/mud-steps.patch`. The test `freeze.slow` holds a row for each way that was found: it is done for ever, and must end when its time is over.

Commands, tasks and character generation run as coroutines created by the core. Hooks belong to a single coroutine, so set the hook on each of them.

Lua reports errors by jumping out of C with `longjmp`, which skips cleanup. Every C function callable from Lua must first call an ordinary core function, let it finish and release everything, and only then raise the Lua error.

### 7.4 Terminal input and output

Scripts describe what they want. The core knows what each player's terminal can do and produces it. No script ever contains an escape code, and none has to ask what the client supports.

**Color and style** are written in braces inside any text, anywhere text is accepted.

| Markup | Means |
| --- | --- |
| `{red}` `{bright_green}` `{gray}` `{orange}` | A named color: the 16 classic ones and about 30 more |
| `{#ff8800}` `{#f80}` `{208}` | Any RGB color, or one of the 256 indexed colors |
| `{on_blue}` `{on_#202020}` `{on_17}` | The same, as background |
| `{bold}` `{dim}` `{italic}` `{underline}` `{blink}` `{reverse}` `{strike}` | Styles |
| `{bold white on_red}` | Several at once |
| `{/}` | Back to how it was before the last markup |
| `{reset}` | Back to plain text |
| `{{` | One brace |

Colors are converted to the nearest one the client has: 24-bit, 256, 16 or none. Style never leaks from one `tell` into the next. Anything else in braces is printed as it is.

**Writing**, on any character. Text is wrapped to the player's own screen width, also when it is written in pieces.

| Member | Does |
| --- | --- |
| `tell(text)` | A line, or several |
| `write(text)` | The same without the line end |
| `box(text, { title, color, width, border, align })` | Text in a frame. `border` is `none`, `line`, `double`, `round`, `heavy` or `ascii`; `true` is `line` and `false` is `none` |
| `table(rows, { title, headers, align, color, border })` | Aligned columns. `headers` and `align` are lists; numbers stand to the right unless `align` says `left`, `right` or `center` |
| `columns(list, { width })` | A list in as many columns as fit |
| `rule(title, { color, width })` | A line across the screen |
| `page(text)` | Long text, one screen at a time |
| `clear()`, `bell()` | Clear the screen; ring the bell |
| `screen` | `width`, `height`, `colors`, `utf8`, `reader`, `map`, for the few scripts that care |
| `set_screen{ colors, utf8, reader, map, width, height }` | Let a player override what their client reported. `"auto"` goes back to that |

**Elements.** A script says what they show. The core draws them for the screen at hand: with blocks and lines, with `#` and `+` where the client has no UTF-8, never wider than the screen, and in words for a screen reader.

| Member | Does |
| --- | --- |
| `bar(value, max, { width, color, label, colors, show, glyphs })` | `HP [######....] 12/20`. `colors` is a list from empty to full which is divided evenly: `{ "red", "yellow", "green" }`. `show` is `value`, `percent` or `none`. `glyphs = { "*", "." }` draws with these two instead |
| `bars(list, { width, color, colors, show, glyphs, title, border })` | One bar below the other, lined up. Each is `{ label, value, max, color = "red" }`; without `max` they are compared with the largest |
| `progress(label, seconds, { width, color, stop })` | A bar that fills while the script waits (section 7.5). Returns true at the end. `stop` is a function that is asked twice a second; when it returns true, the bar ends there and the answer is false. It is also false when the character is gone. At most 3,600 seconds |
| `spark(values, { color, min, max, width })` | A list of numbers as one small line: `▁▃▂▅█` |
| `graph(values, { height, width, min, max, color, title, border })` | The same as columns with a scale beside them, which begins at 0 unless a value is below |
| `grid(rows, { legend, marks, key, labels, wide, x, y, width, height, alt, title, border, color })` | A picture made of characters: a board, a floor plan, a screen of a game. See below |
| `draw_map{ distance, at, marks, sight, locations, title, border, color }` | The map around the character, or around `at`; section 10.5 |
| `minimap{ distance, at, marks, sight, locations, title, border, color, pixels }` | The same in half the width, for a corner |
| `compass(exits, { color })` | The ways out as a rose. Without a list, those from where the character stands |
| `panels(list, { gap, border, color, align, width })` | Up to 32 boxes side by side, in as many rows as they need. Each is text or `{ text, title, width, border, color, align }` with names for all but the first |
| `tree(list, { width })` | Branches: a text, or `{ text, branch, branch }`, at most 16 deep |
| `checklist(list, { width })` | `[x]` and `[ ]`. Each is a text or `{ text, done }` |

The rows of a `grid` are texts, or lists of characters in which `false` is an empty cell. `legend` says how a character looks: `["#"] = "gray"`, or `{ glyph = "+", color = "gray", name = "a door" }`. `marks` are put on top: `{ { x = 3, y = 1, glyph = "@", color, name } }`, where 1, 1 is the top left. `wide = true` gives each cell two columns, so that squares are square. `key = true` lists the names below. `labels = true` writes letters above and numbers beside it, or `{ columns, rows }` gives other ones. `width`, `height`, `x` and `y` show a part, with x, y in its middle. A screen reader gets `alt`; without it, what has a name and where that is.

`text` has all of these too, and so has `pc.text` (below), except `progress`, which needs somebody to wait for.

```lua
pc:panels{
  { pc.text.bars({ { "Health", 12, 20, color = "red" }, { "Mana", 5, 10, color = "blue" } }), title = "Anna" },
  { pc.text.minimap{ marks = { { at = quest.location, glyph = "!", name = "the old mine", edge = true } } }, title = "Map" },
}
local place = pc.location
if pc:progress("Digging", 5, { color = "orange", stop = function() return pc.location ~= place end }) then
  pc:tell("You find a chest.")
end
```

A `color` is what may stand in braces: `"gold"`, `"#ff8800"`, `"bold white on_red"`. An option that does not exist is an error which names those that do, here and in every function with fixed options, so a typo is found the first time the script runs.

**Reading.** Each of these shows a question, waits, and returns the answer.

| Member | Returns |
| --- | --- |
| `ask(prompt, { default, max, timeout, secret })` | The line typed, or nil after `timeout` seconds. A line of more than `max` characters is asked for again. `secret` hides typing |
| `ask_number(prompt, { min, max, default, timeout, secret })` | A number; asks again until it is one |
| `confirm(prompt, default)` | true or false. The player types `yes`, `no` or the start of it |
| `menu(title, choices, { cancel, timeout })` | The choice and its number. A choice is text, or `{ label, value }`. The player types the number or the start of the text. With `cancel = "Nothing"` that is an extra line at the end, which returns nil, and so does an empty line. At most 500 choices |
| `ask_name(prompt)` | A name that is valid and free (character generation only checks it for real when the character is made) |
| `ask_lines(prompt, { max })` | Several lines as one text, ended by a line with a single dot. Without `max` at most 100, and never more than 1,000 |
| `pause(prompt)` | Nothing; waits for Enter |

The options are looked at before the question is asked: `min` above `max`, or a `timeout` of 0, is an error at once and not a question without an answer. The choices of a menu are read once, so a script may change its list meanwhile.

```lua
function cmd_sell(pc, args)
  local item = pc:menu("What will you sell?", names_of(pc:find{ tag = "item" }))
  local price = pc:ask_number("For how much? ", { min = 1, max = 10000 })
  if pc:confirm("Sell the " .. item .. " for {gold}" .. price .. "{/} coins?") then
    pc:box("Sold!", { color = "gold" })
  end
end
```

**Building text.** `text` has the same tools as functions that return strings, for text that is stored, combined or sent to several people: `box`, `table`, `columns`, `rule`, the elements above, `wrap(s, width, indent)`, `pad(s, width, align)`, `cut(s, width)`, `width(s)`, `strip(s)`, `escape(s)`, `style(s, "bold red")`, `gradient(s, from, to)`, `list(items)` ("a, b and c"), `plural(n, word)` (also "6 sacks of flour"), `article(word)` ("an axe", but "Excalibur", because names have capital letters), `capital(s)`. All of them measure what is seen, not the markup or the bytes.

`text` knows no player, so it lays out for 80 columns. `pc.text` has the same functions for one player: they know how wide that screen is, what it can show and whether it is read aloud, and `pc.text.minimap()` and `pc.text.compass()` know where the character stands. What is put into a panel, a box or a table for somebody should come from their own `text`.

Text typed by a player reaches scripts already escaped, so it can be shown as it is and never acts as markup.

### 7.5 Waiting and tasks

A command may stop to wait: for an answer (section 7.4) or with `wait(seconds)`, for a day at most. Each wait is a commit point. What the command did so far is final, and the rest runs later as a new command with its own limits. So a script that waited must check again anything that could have changed.

1. While a question is open, the player's next line is the answer. A client may send many lines at once: each is the answer to the next question as long as the script goes on asking, and what is left over is commands. Other commands run normally during a `wait`. Lines starting with `@` go to section 12, except while typing is hidden and while a character is being made, when nobody plays yet.
2. Handlers, the prompt and code called from them cannot wait, because their caller needs a result now. They use `start(fn, ...)`, which runs `fn` as a task as soon as the current command has committed. If the command is rolled back, the task never starts.
3. A task may do everything a command may. Its time is charged to the player whose command started it.
4. Two scripts asking one player at once take turns.
5. Nothing can wait inside a function that C code calls back: a `sort` comparison, a `gsub` replacement, a `where` filter, or a metamethod that such a function runs, like the `__len` of a list given to `text.table`.
6. When a player leaves the world, every script that waits for them or was started by their commands ends quietly. Tasks do not survive a restart or a crash; what must be remembered belongs in a modifier, and what must happen later belongs in a timer.
7. `progress` waits like `wait`, in steps of a quarter of a second or more, and each step is a commit point too.
8. At most `script.tasks_max` commands and tasks may be waiting, and `script.tasks_per_pc` for one player.

## 8. Script examples

These double as acceptance tests. They must work as written.

**Secret door.** Searches reach every wall; only this one answers.

```lua
-- commands/search.lua
command { help = "Look for what is hidden nearby: search, search east" }

function cmd_search(pc, args)
  pc:tell("You search carefully.")
  pc:act{ action = "search", distance = 2,
          direction = args.dir or "all", filter = { "wall" } }
end
```

```lua
-- objects/secret_door.lua
object { id = "secret_door", name = "brick wall", tags = { "wall" }, glyph = "#", color = "#a05040",
         blocks_move = true, blocks_actions = true, difficulty = 12 }

listen { activity = "search", actor = "pc", handler = "on_search" }

function on_search(self, event)
  local skill = event.actor:find_one{ object = "perception" }
  if skill and skill.value >= self.difficulty then
    event.actor:tell("Part of the wall swings inward.")
    self:replace("open_doorway")
  end
end
```

**Locked door.** It cancels a request, and the movement command respects the answer.

```lua
-- commands/move.lua
command { aliases = { "go", "walk" }, help = "Take one step without looking around: go north" }

local things = use("lib/things")

function cmd_move(pc, args)
  if not args.dir then pc:tell("Which way?") return end
  if pc:act{ action = "move", distance = 1,
             direction = args.dir, filter = { "door" } } then
    things.step(pc, args.dir)            -- pc:step(), and whoever stands there sees it
  end
end
```

```lua
-- objects/locked_door.lua
object { id = "locked_door", name = "oak door", tags = { "door" }, glyph = "+",
         blocks_move = true, blocks_actions = true }

listen { activity = "move", handler = "on_move" }
listen { activity = "open", handler = "on_move" }

function on_move(self, event)
  event.actor:tell("The door is locked.")
  event:cancel()
end
```

**Poison.** An affliction is an object placed in a character, beside the stats it affects.

```lua
-- objects/poison.lua
object { id = "poison", name = "poison", tags = { "affliction" },
         damage = 1, interval = 5, ticks = 6 }

listen { activity = "create", scope = "self", handler = "on_create" }
listen { activity = "timer", scope = "self", handler = "on_timer" }

function on_create(self, event)
  self:after(self.interval)
end

function on_timer(self, event)
  local hp = self.container:find_one{ object = "hit_points" }
  if hp then hp.value = hp.value - self.damage end
  self.ticks = self.ticks - 1
  if self.ticks > 0 then self:after(self.interval) else self:delete() end
end
```

```lua
-- objects/hit_points.lua
object { id = "hit_points", name = "hit points", tags = { "stat" }, value = 10, max = 10 }

listen { activity = "update", scope = "self", handler = "on_update" }

function on_update(self, event)
  if event.key == "value" and event.old > 0 and self.value <= 0 then
    self.container:emit("death")
  end
end
```

**Combat and death.** Swords and poison both end at the same `death`.

```lua
-- commands/attack.lua
command { aliases = { "kill", "hit" }, help = "Fight a creature: attack goblin" }

function cmd_attack(pc, args)
  local foe = pc.location:find_one{ tag = "creature", name = args.text }
  if not foe then pc:tell("You see no such creature here.") return end
  if not pc:act{ action = "attack", target = foe } then return end

  local weapon = pc:find_one{ tag = "weapon", wielded = true }
  local damage = random(1, weapon and weapon.damage or 2)
  local hp = foe.contents:find_one{ object = "hit_points" }
  pc:tell("You hit the " .. foe.name .. " for " .. damage .. ".")
  pc.location:tell(pc.name .. " hits the " .. foe.name .. ".", pc)
  if hp then hp.value = hp.value - damage end
end
```

```lua
-- objects/mortal.lua: carried by everything that can die
object { id = "mortal", name = "mortality", tags = { "trait" } }

listen { activity = "death", scope = "here", handler = "on_death" }

function on_death(self, event)
  local who = self.container
  if who.is_pc then
    who:tell("{red}You have died.{reset}")
    who:set("hit_points", 1)
    for _, trouble in ipairs(who:find{ tag = "affliction" }) do trouble:delete() end
    who:move_to(world.location(100, 40, 0))
  else
    for _, item in ipairs(who:find{ tag = "item" }) do
      item:move_to(who.owner.container)
    end
    who.owner:delete()
  end
end
```

**Spawner.** It refills when its goblin is gone. A copy stops counting once a player takes it, or something that it is inside.

```lua
-- objects/goblin_spawner.lua
object { id = "goblin_spawner", name = "goblin den", tags = { "spawner" },
         spawns = "goblin", cap = 2, interval = 60 }

listen { activity = "create", scope = "self", handler = "refill" }
listen { activity = "timer", scope = "self", handler = "refill" }

function refill(self, event)
  local missing = self.cap - self.spawned
  for _ = 1, missing do
    self:spawn(self.spawns)
  end
  self:after(self.interval)
end
```

`self.spawned` and `self:spawn(object, mods)` exist on every reference. `spawn` creates a copy in the same container and records the spawner; `spawned` is the live count. Creating a creature also creates its character container, filled from the object's `carries` list:

```lua
-- objects/goblin.lua
object { id = "goblin", name = "goblin", tags = { "creature" }, glyph = "g",
         color = "green",
         carries = { { "hit_points", { value = 8, max = 8 } }, { "mortal" }, { "dagger" } } }
```

An object with `carries` owns a character container. An object with `holds` (same form) owns a location container, such as a chest.

## 9. Map, chunks and movement

The world is a grid of locations. Each is one place at (x, y, z), and they are stored in chunks of 32 × 32 on one level. x and y run from −8,388,608 to 8,388,607 and z from −8,192 to 8,191. Nothing exists outside, and a step there is refused.

```c
#define CHUNK_SIDE 32
#define CHUNK_LOCATIONS (CHUNK_SIDE * CHUNK_SIDE)

typedef struct chunk {
  int32_t cx, cy, cz;
  uint8_t is_dirty;
  uint64_t last_used_ms;
  uint32_t terrain[CHUNK_LOCATIONS];       /* object ID; 0 = nothing, blocks */
  uint32_t region[CHUNK_LOCATIONS];        /* object ID; 0 = none */
  struct container *at[CHUNK_LOCATIONS];   /* the locations; NULL while bare terrain */
} chunk;
```

1. **Terrain is one object per location.** Walls are terrain.
2. **Every place on the map is a location, but an empty one takes no memory.** Its record is made when something is placed there and freed when it is empty again. A script that looks at a place far from everybody sees what lies there: its chunk is loaded first.
3. **Terrain can listen.** Its handler gets a temporary reference for that location. It becomes a real stored reference only if the script gives it a modifier or a timer. Replacing it changes the location's terrain.
4. **Regions are objects**, painted on locations. When a character crosses between regions, the old one receives `leave` and the new one `enter`.
5. **Blocking.** A location blocks movement if its terrain or anything in it has `blocks_move`, and blocks actions likewise with `blocks_actions`. Both are ordinary values, so an open door sets its own modifier to `false`. Iron bars block only movement; a curtain blocks only actions.
6. **Movement.** `step(dir)` checks the location, moves the character, and emits `leave` and `enter`. A diagonal step is refused when both adjoining locations block. Any number of characters may share a location. NPCs move the same way.

Loading:

- A chunk loads when a character enters it or a script asks for a location in it. If it is not in memory, the main thread reads it at once, so scripts never see a half-loaded world.
- A loader thread reads the chunks around a player early and throws the result away, so that the disk's data is in the system's cache when the main thread needs it. Because nothing it reads is used, it can never hand over something old.
- A chunk is unloaded after `world.unload_sec` with no character in or next to it, and only after its last change has been saved, that of the containers in it included. Containers owned by its NPCs and chests go with it. When world memory is three quarters full, 10 seconds are enough. When it is seven eighths full, nothing has to wait: ten times a second everything goes that nobody is near. A player or admin who needed a new chunk in that moment is told that memory is short, and can try again right away.
- A stored reference ID finds nothing while its chunk is not in memory. A script that keeps one must keep the place as well, and ask for something at that place first.
- A location timer that came due while its chunk was unloaded fires once on load, with `event.late` in seconds. A character's timers pause while they are offline; if the server was killed, they pause from the last save on.

Maps are text, imported by an admin with `@map import`:

```lua
-- maps/harbor.lua
map {
  origin = { x = 98, y = 38, z = 0 },
  region = "the_rusty_anchor",
  legend = {
    ["#"] = "brick_wall",
    ["S"] = "secret_door",
    ["."] = "plank_floor",
    ["+"] = { "plank_floor", "wooden_door" },
    ["g"] = { "plank_floor", "goblin_spawner" },
  },
  rows = {
    "#########",
    "#...#...#",
    "#...S.g.#",
    "#...#...#",
    "##+######",
  },
}
```

`origin` is the position of the first character of the first row. x grows to the east and y to the south. A space leaves the location alone. The first name for a symbol is terrain; the rest are placed on it. Importing again updates terrain and regions, and places objects only where this map has not placed them before. Terrain that is the same object is laid anew when it lacks a value that the map gives it; other values it got in play stay.

- A file may contain several `map { }` blocks, for example one per floor: at most 256, with 4,096 rows each. An entry in the legend may be written like one in `carries`: `{ "dagger", { damage = 6 }, count = 3 }`.
- Everything is checked first: unknown objects, symbols missing from the legend and locations outside the world are reported with their row and column, and nothing changes. An object that is missing is reported once, where its symbol stands first.
- The import is one command, with more time and room for events than a player's. Its undo log has room for a map of about 300,000 locations; a larger one is refused, and must become several files. It happens completely or not at all. A handler that fails while objects are placed is undone alone, as always; one that sets off an endless chain of events takes the whole import back.
- When the server starts with an empty database, it imports every map in `maps/`, so a new game can be played at once. One bad map stops the start. All of it is one batch, unless world memory gets three quarters full: then what is done is saved and unloaded, and the import goes on. The key `first_import` in the table `meta` says so until all of it is done, and a server that was interrupted ends the import when it starts again.
- `@map import all` imports every map, each as a command of its own, so a bad one does not stop the others. It takes 20 ms of each tick, and players go on playing. When memory gets short, it waits until idle chunks are unloaded.
- A map is remembered by its name, not by its folder, so moving its file places nothing a second time. No map may be called `all`.

## 10. Network, input and output

### 10.1 Connections

- `net.port` accepts plain telnet. `net.proxy_port` accepts connections only from loopback, from the TLS proxy. The server does not start while another program uses one of them.
- The proxy port expects a PROXY protocol version 1 line first, which stunnel sends with `protocol = proxy`. It supplies the player's real address. Close the connection if the line is missing, malformed or late. Never accept one on the plain port.
- `setup/stunnel.conf` is a complete setup for stunnel.
- A connection is **secure** if it came through the proxy port or from loopback.
- When no more files can be opened, the server waits a second before it accepts again. Whoever knocks meanwhile waits on Linux; macOS closes the connection.
- Per-address limits on new and concurrent connections, and address bans, apply before a session is created.

### 10.2 Input

All client input is hostile. No amount of it may grow any buffer.

1. Each session gets one raw buffer, one line buffer and one for lines that wait, allocated when it connects. Only a changed setting or the level of the account gives the last one another size. `net` reads at most the free space; the rest waits in the kernel, and TCP slows the sender.
2. Telnet is parsed one byte at a time by a state machine that survives commands split across reads. A subnegotiation longer than `input.subneg_max` is discarded whole.
3. Characters are filtered through a 256-entry table:

| Byte | Treatment |
| --- | --- |
| `0x20`–`0x7E` | Accepted |
| CR, LF, CR LF, CR NUL | One end of line |
| `0x08`, `0x7F` | Erase the previous character |
| Tab | Becomes a space |
| Everything else | Dropped and counted; too many in a minute earns a warning, then a disconnect |

4. A line longer than `input.line_max` is dropped whole and the player is told. It is never cut short, because a shortened line could be a different, valid command.
5. A line with letters that were dropped, such as `é`, counts as far as it is left, and the player is told so once a minute at most. Outside the game and while typing is hidden it is refused instead: a name or a password that lacks a letter is not the one that was meant.
6. What was typed ahead waits for the question it is meant for: between two questions of the same script, while a character is being made, and while a player is on the way out of the game.

### 10.3 Rate limits and the time budget

- **Commands:** a token bucket with a burst and a steady rate. Early lines wait in a short queue; past `rate.cmd_queue` lines, or 1 MiB of them, they are discarded, and the player is told so, once until the queue is empty again.
- **Bytes:** a second bucket, applied by not reading the socket.
- **Time:** the server measures the time each command takes, including all the Lua it causes, and charges it to that session, once, whether it was typed, waited for something or is a character being made. A timer is charged to the player whose command set it, if they are online; otherwise to the world.
- **Hold:** a session over its time budget runs no commands for a while and is told so: "You are moving too quickly. Please wait 10 seconds." Each further hold within 10 minutes is longer, and too many disconnect the player.
- **Fairness:** the main loop runs at most one command per session per round.

Admin sessions follow the same rules with higher limits.

### 10.4 Telnet options

| Option | Use | Without it |
| --- | --- | --- |
| NAWS | Screen size, clamped to 40–250 × 10–100 | 80 × 24 |
| TTYPE, MTTS | Color depth, UTF-8, screen reader | 16 colors, ASCII |
| ECHO | Server turns it on while a password is typed, so the client stops showing keys | A warning before the question that typing is visible |

Refuse every other option once, then ignore repeats so negotiation cannot loop.

Typing is visible when the client refuses ECHO, or when it has never answered anything about telnet. An answer can arrive after the question: then the warning is given at once and the question is asked again. A client confirms the end of hiding with the same bytes as a refusal, so the server counts what it still expects an answer to.

### 10.5 Output

- Plain scrolling text with color, never cursor positioning. The one exception is `clear()`, which does nothing for a screen reader.
- Scripts write the markup of section 7.4. The core converts it to what the client supports, or removes it.
- **Text that came from a player must never be read as markup.** The API gives scripts player text already escaped, and escaping happens once.
- Byte 255 is sent doubled.
- Output waits in a per-session buffer. Past `net.output_max`, disconnect that session. A script never waits for the network.
- `draw_map()` prints the locations around the character, using the same visibility as actions. The top layer shows: character, creature, item, terrain. Objects give `glyph`, optional `glyph_wide` (UTF-8) and `color`. The character itself is `@` in white, others are `@` in cyan.
- `marks` are drawn on top of everything: a location, a character or a reference, or `{ at, glyph, color, name, edge }`; without glyph and color it is a bright yellow `*`. One that is too far away is left out, or with `edge = true` shown at the rim in its direction. `locations` is a list of locations: only these are drawn, seen or not, which makes a map of what a character remembers. `sight = false` draws everything within the distance. The core decides nothing here about cheating: that is up to the script.
- `minimap()` takes one column for each location. With `pixels = true` each character shows two locations in the colors of what is there, on clients with UTF-8 and 256 colors; others get the characters.
- Each location takes two columns, so rooms keep their shape; walls that touch are drawn without a gap. The distance shrinks to what the screen can show. A `glyph` or `glyph_wide` that is not exactly one printable character is ignored, so no object can break the picture, and an object without a glyph is not meant to be seen.
- **A line that grows.** `progress()` never moves the cursor: it only adds to the end of its line. If anything else was written since, or the player pressed Enter, the whole bar starts again on a line of its own. The prompt waits until the line is finished, however slowly it grows. Of two such lines at once, one grows and the other is shown when it is done; while a question is open none grows. A screen reader is told how long it takes, and that it is done.
- Characters which a client without UTF-8 lacks are replaced by one that looks like them: blocks by `#`, lines by `+-|`, small bars by `_.-=+*%#`, others by `?`.
- The prompt comes after the output of a command, and not before the next question of a command that is still running.
- When the client reports a screen reader, or the player types `map off` (a command that calls `set_screen{ map = false }`), replace the map with a sentence listing what is nearby and in which direction, with the marks that have a name.

## 11. Sessions, accounts and characters

### 11.1 Session states

| State | Input means | Can move to |
| --- | --- | --- |
| `negotiate` | Ignored; 2 seconds at most | `login` |
| `login` | Account name, or `new` | `password`, `signup` |
| `password` | The password | `wait` |
| `signup` | Name, then the password twice | `wait` |
| `wait` | Kept until a helper thread is done, then handled | `account_menu`, `new_password`, `login` |
| `new_password` | The new password twice | `wait` |
| `account_menu` | A menu choice; `@` commands for admins | `playing`, `chargen`, `new_password`, `login` |
| `chargen` | Answers for the chargen script | `playing`, `account_menu` |
| `playing` | Game commands, or the answer to a script's question; `@` commands for admins | `account_menu`, `hold` |
| `hold` | Nothing runs | `playing` |
| `closing` | Ignored; output is flushed | Closed |

Any state can move to `closing`. Not signed in within 60 seconds: closed. That clock stands still while the server works on a password, and starts again for somebody who was asked to try again later, because neither is the visitor's doing. Idle for 30 minutes: signed out and closed.

Account menu: list characters, play one, create one, delete one, change password, sign out. Changing a password asks for the current one first, unless an admin reset it. Admins also see an Administration entry that lists the commands in section 12. A character is played by its number or its name, and deleted by typing its whole name and then `yes`. `quit` in play leads back to the menu, and signing out to the first question.

While typing is hidden, a line that starts with `@` is a password and never a command, so it is neither run nor written to the audit log.

### 11.2 Account rules

- Account and character names are 3–16 ASCII letters, unique regardless of case. `new`, `here`, `all` and `none` are reserved, because they mean something where a name is expected. The database's unique index makes the final decision when two people ask at once.
- Passwords are 12–128 characters, counted as characters and not as bytes. Refused are those on a supplied list of common passwords, also with digits and signs around them (`Password2024!`), one short piece repeated, runs of the alphabet, of digits or of the keyboard, fewer than 5 different characters, and the own name with something around it.
- An address may make `rate.signups_per_ip_hour` accounts an hour, and an account has at most `account.characters_max` characters.
- An account exists when its row is committed together with its audit entry, and only then is the player told so.
- Hash with argon2id (64 MiB, 3 passes, 1 lane) on the auth thread. Store the settings with the hash, and rehash at the next sign-in when they change.
- Passwords wait for the auth thread in the order they came, 512 at most, which is everybody after a restart. Each takes 0.15 to 0.2 seconds, so when 500 people come back at the same moment, the last one waits more than a minute. Play goes on meanwhile. Whoever finds more than ten ahead is told that it takes a while.
- One message for every failed sign-in. Verify unknown accounts against a dummy hash, so timing gives nothing away.
- After 5 failures an account waits 1 minute, doubling to at most 1 hour. Failures also count per address. Names that do not exist are counted in the same way, so that they look no different. At most 5 passwords for one name are checked at the same time, so many connections do not get more guesses than one. While it waits, a sign-in is refused without a check and the connection closes. Signing in forgets the failures of the name but not those of the address; all are forgotten after 2 hours without one.
- A locked account is told so only after the right password.
- One session per account. A new sign-in ends the old session and takes over its character, wherever the old one was.
- A lost connection leaves the character in the world for 60 seconds. Signing in again finds it there.
- A character that has left the world stays in memory until it is stored, and can come back from there. A deleted character is out of the world at once, and its player is told when that is stored.
- A character that cannot be read, or whose place cannot be read, does not enter the world and is not overwritten. The player is told that the staff has to repair it.
- Passwords are erased from memory after use and never logged.

### 11.3 Character generation

`chargen.lua` runs as a coroutine the core resumes with each answer. `session` has every terminal member of section 7.4 and `ask_name`. It returns a description, and only then does the core create anything, all at once.

```lua
-- chargen.lua
version = 1

function chargen(session)
  local race = session:menu("Choose your people:", { "Human", "Dwarf", "Elf" })
  local name = session:ask_name("What is your name? ")
  session:tell("Type {bold}help{/} to see what you can do.")
  return {
    name = name,
    start = { x = 100, y = 40, z = 0 },
    version = version,
    carries = {
      { "strength", { value = race == "Dwarf" and 16 or 12 } },
      { "perception", { value = race == "Elf" and 16 or 12 } },
      { "hit_points", { value = 20, max = 20 } },
      { "mortal" },
      { "recovery" },
      { "manny_sword" },
      { "coin", count = 12 },
    },
  }
end
```

The name may be in capital or small letters: the core writes it as `ask_name` does. It checks the name again and that every object exists. A disconnect before that leaves nothing behind. When a character's version is older than the `version` of the file, `migrate(char, from_version)` runs as they enter play. If it fails, nothing of it stays and the character is not let in: with an old version in play, scripts might spoil it for good.

## 12. Administration

Administration is part of the C core, so it still works when the scripts are broken.

### 12.1 Access rules

1. An account's level is an integer: 0 is a player, 100 is an admin. Every command in 12.3 requires 100.
2. All of them go through one table and one dispatcher, which checks the level, the connection, any password check and the audit entry before the command runs. No command does its own access check, and nothing can call a command around the dispatcher.
3. The level is read from the live account record each time. Demoting an admin takes effect on their next command.
4. A player who types an `@` command gets the same "Unknown command." as for any other mistake, and the attempt is written to the audit log.
5. Admin commands require a secure connection while `admin.require_tls` is on.
6. Lua can read a character's level but can never change it, run an `@` command, or define a command starting with `@`.
7. An admin cannot demote, lock, ban or delete their own account, and the last unlocked admin account cannot be demoted, locked or deleted by anyone. The second half is part of the SQL statements themselves, so two admins who go for each other at the same moment cannot both succeed.
8. The first admin is created on the host, with the server stopped: `mud --make-admin <account>` creates or promotes an account. A new one gets a one-time password, which it prints.

### 12.2 How commands behave

- Form: `@noun verb arguments`. `@help` lists everything; `@help account` explains one group with examples.
- They work from the account menu and during play. Those marked *play* need a character in the world.
- Names are matched exactly, never by prefix. `here` and `me` work where a place or character is expected.
- **C** in the table means the command first shows exactly what it will affect and asks for `yes`.
- **P** means it also asks for the admin's password, unless given in the last 5 minutes on this session. Signing in counts as giving it. Wrong answers count as failed sign-ins.
- Long lists are paged. No command may block the game thread; slow work goes to a helper thread and reports when done. Three exceptions need Lua or the whole world, which only the game thread may touch: `@script check`, `@script reload` and `@map`. They take as long as the files take to load; `@map check all` and `@map import all` give the players a turn between two maps.
- While an answer is awaited, anything but `yes` calls the command off. What the command affects is looked up again after the answer; if it changed in the meantime, the question comes again with the new text, and a change at the very last moment refuses the command.
- While the last save has failed and waits to be tried again, commands that change something stored are refused before they ask anything. What works then: everything that only shows, `@save`, `@backup`, `@config`, `@shutdown`, `@restart`, `@session`, `@say`, `@tell`, and `@script disable`, `enable` and `trace`.
- Durations are `30m`, `12h`, `7d` or `forever`.

### 12.3 Commands

**Server**

| Command | Does | |
| --- | --- | --- |
| `@status` | Version, mode, uptime, players online, last save, last backup, maintenance state | |
| `@stats [memory\|time\|db\|scripts]` | Memory per area, loop timing and slowest commands, save queue and duration, script errors and costs | |
| `@save` | Save now and report when committed | |
| `@backup now` / `@backup list` | Make a verified backup, or list them | |
| `@db check` | Run the whole check (section 14) on a helper thread | |
| `@config list [prefix]` / `@config get <key>` | Show settings, their defaults and what needs a restart | |
| `@config set <key> <value>` | Change a setting until the next reload or restart | C |
| `@config reload` | Read the file again; all of it applies or none. Keys marked R keep their value, and the command names them | C |
| `@maintenance on [message]` / `off` | Refuse sign-in to everyone but admins | C |
| `@motd show` / `set <text>` / `clear` | The message shown at sign-in. It may use markup, and `\n` for a new line | |
| `@shutdown <minutes> [reason]` / `cancel` | Warn players, count down, save, stop. `cancel` asks for nothing | C P |
| `@restart <minutes> [reason]` / `cancel` | The same, but exit with code 75, which tells the supervisor to start again | C P |

**Accounts**

| Command | Does | |
| --- | --- | --- |
| `@account list [part of a name] [admin] [locked] [unseen <duration>]` | Search by name, level, locked, or last seen | |
| `@account show <account>` | Level, state, characters, created, last seen, the last wrong passwords under its present name | |
| `@account create <account>` | Create with a one-time password | P |
| `@account lock <account> <duration> [reason]` / `unlock` | Block sign-in and disconnect | C |
| `@account mute <account> <duration> [reason]` / `unmute` | Set `is_muted`, which speech scripts must respect | |
| `@account password <account>` | Set a one-time password, shown once; it must be changed at sign-in | C P |
| `@account level <account> <player\|admin>` | Change the level | C P |
| `@account rename <account> <new>` | Rename | C |
| `@account delete <account>` | Delete it and all its characters. It is locked first, in a transaction of its own, so nobody can sign in meanwhile | C P |
| `@account note <account> [text]` | Read or add dated staff notes | |

**Characters**

| Command | Does | |
| --- | --- | --- |
| `@char list [part of a name]` | Search all characters, online or not | |
| `@char show <char>` | Account, position, last played, and full contents | |
| `@char rename <char> <new>` | Rename | C |
| `@char transfer <char> <account>` | Move to another account | C P |
| `@char move <char> <x> <y> <z>` | Set position, online or not; frees a stuck character | |
| `@char give <char> <object> [count]` | Create an object in an online character | |
| `@char take <char> <ref>` | Delete a reference from an online character | C |
| `@char delete <char>` | Delete a character | C P |

**Sessions and network**

| Command | Does | |
| --- | --- | --- |
| `@who` | Everyone connected: account, character, state, address, secure, idle, time used, holds | |
| `@session show <id>` | One session in detail, including terminal options and buffers | |
| `@session kick <id\|char> [reason]` | Disconnect | |
| `@session hold <id\|char> <duration>` / `release` | Start or end a hold | |
| `@session watch <id\|char>` / `stop` | See what that player sees and types. Never shows what is typed at a password prompt. Ends when the admin signs out or is no longer one | P |
| `@ban add <address or range> <duration> [reason]` | Refuse connections | C |
| `@ban list` / `@ban remove <address or range>` | Show or lift bans | |
| `@say <text>` | Send a server message to everyone | |
| `@tell <char> <text>` | Send a private staff message | |

**World**

| Command | Does | |
| --- | --- | --- |
| `@look [here\|x y z]` | A location in full: terrain, region, blocking, every reference with its ID | *play* for `here` |
| `@goto <char\|x y z>` | Move yourself there | *play* |
| `@summon <char>` | Bring a character to you | *play* |
| `@ref show <ref>` | One reference: values, container, contents, timer, spawner | |
| `@ref set <ref> <key> <value>` / `unset <ref> <key>` | Change a modifier | |
| `@ref move <ref> <char\|x y z>` | Move it | |
| `@ref delete <ref>` | Delete it and what it owns | C |
| `@spawn <object> [count] [here\|x y z]` | Create references | |
| `@object list [filter]` / `@object show <object>` | Objects, copy counts, limits, listeners | |
| `@object find <object>` | Where its loaded copies are | |
| `@object clear <object> [here\|x y z]` | Delete the copies that lie in the locations of that chunk, with everything in them. It stops after a while, says how many are left, and can be given again. If memory is too short to load the spawner they came from, they go without it being told | C |
| `@object delete <object>` | Remove an unused object whose script is gone | C P |
| `@terrain set <object> [x y z]` / `@region set <object> [x y z]` | Change a location | |
| `@map list` / `@map check <map\|all>` | Maps, and a trial run that reports what an import would change | |
| `@map import <map\|all>` | Import. With `all`, one map after the other; first those that failed are shown, then what the others changed | C |
| `@chunk list` / `@chunk show [x y z]` | Loaded chunks, their size and activity | |

**Scripts**

| Command | Does | |
| --- | --- | --- |
| `@script list [filter]` | Loaded files, when loaded, errors, time used | |
| `@script check <file\|all>` | Load without switching, and report problems | |
| `@script reload <file\|all>` | Switch to the new version, only if all of it loads | |
| `@script errors [file]` | Recent errors with file, line and the activity that caused them | |
| `@script disable <file>` / `enable` | Stop a file's listeners or command from running | C |
| `@script trace <char\|ref> <seconds>` | Show each activity, which listeners matched and what they did, or that nobody listens. Ends like `@session watch` | |

**Logs**

| Command | Does | |
| --- | --- | --- |
| `@log server [n] [filter]` / `@log script [n] [filter]` | Recent log lines, out of the last 1,000 since the start | |
| `@audit [account] [action] [since]` | Search the audit log: `*` is any account or any action, the action may be a part of it, and `7d` means the last seven days | |

World changes made by these commands use the same operations as scripts: they emit the same facts, can be rolled back, and are saved the same way.

### 12.4 Audit log

- Every admin command except plain viewing writes an entry: time, admin, address, command with its arguments, what it affected, and whether it succeeded, failed or was refused. `@session watch`, `@char show` and `@audit` are recorded although they only view.
- Passwords are never included.
- The entry is saved before the command runs, with the outcome `started`. If that fails, nothing happens, and the admin is told. The outcome is then saved in one transaction with the change, so an entry never claims more or less than what was stored. One that still says `started` belongs to a command that a crash interrupted.
- Commands that store nothing themselves, such as `@shutdown`, `@session kick` and `@config set`, work even then, because an admin has to be able to look after a server whose disk is full. The server log has who gave them, from where, at once; their entry is kept and saved as soon as that works again.
- What was mistyped, a name that does not exist included, or not confirmed, leaves no entry: nothing was attempted.
- No command edits or deletes audit entries, and the server never removes them by itself.
- New accounts, sign-ins, failed sign-ins, changed passwords, deleted characters, level changes and refused `@` commands are recorded for every account.
- Of a refused `@` command only the first word is recorded, and of a sign-in under an unknown name only that it was unknown: what was typed might be a password.
- Entries that accompany no change are saved in the order they happened. When that fails they are kept and tried again.

## 13. Runtime

### 13.1 Threads

| Thread | Does |
| --- | --- |
| Main | Network, commands, Lua, world, timers. The only thread that touches game state |
| Writer | Save batches, and everything else that changes the database |
| Auth | Password hashing |
| Loader | Everything that only reads: neighboring chunks, the long lists of admin commands, backups, integrity checks |

They talk through fixed-size queues guarded by a mutex and a condition variable. Messages carry bytes and IDs, never pointers into the world. A pipe wakes the main thread's `poll` when a result is ready. If a queue is full, the caller waits its turn or refuses the work; it never blocks the main thread.

### 13.2 Main loop

1. `poll` until a socket is ready, a helper has a result, or a tick is due.
2. Accept connections; read ready sockets.
3. Handle results from helpers.
4. Continue commands that were waiting, for half of the time slice at most, then run new ones round-robin, one per session per round, until there are none or the slice is used.
5. On each tick (100 ms): fire due timers within their own time slice, refill rate limits, check idle sessions, end holds, start a save batch if due.
6. Send waiting output.

Use the monotonic clock everywhere except for recorded dates, also for waits between threads. Subtract with `time_since`: what was noted within a round can be newer than the time that round began with. World time advances by at most one second per round, so that after the machine was suspended not everything comes due at once.

### 13.3 Memory limits

| Area | Limit | When reached |
| --- | --- | --- |
| Lua | `script.memory_mb`, 128 MiB | The script fails and is rolled back |
| World | `world.memory_mb`, 256 MiB | Unload idle chunks; if still short, nothing new is made and the command fails |
| Sessions | `net.memory_mb`, 64 MiB | Refuse new connections |
| Undo log | 32 MiB | The command fails and is rolled back |

Nothing waits for the last byte. World: from three quarters on, a chunk is idle after 10 seconds, and what is changed is saved at once so that it can go; from seven eighths on, everything that nobody stands near goes. The last sixteenth is only for characters who enter and places that load: new things and new texts are refused before, while numbers still change, so nobody can fill the world and keep the others out. Questions, answers, messages and the log never need the world's memory; an admin can always sign in and tidy up, from the menu as well, with `@object clear`. If one place alone needs more than there is, because `world.memory_mb` was lowered, whoever would enter it is told that the world is too full, and it takes the larger value to clear it. A timer that fails for lack of memory is not switched off but tried again after 10 seconds. Sessions: from three quarters on, nobody new is let in; from seven eighths on, the session with the most unread output is disconnected, or a few clients that never read could take the memory of all the others. An output buffer that grew and is empty again is given back.

### 13.4 Undo log

Every change to the world first records how to reverse it, including changes made from Lua. If the record cannot be made, the change must not happen.

- Marks nest: one around each command or timer, one around each handler inside it.
- Rolling back to a mark reverses changes newest first. It must need no memory, no disk and no script, so it cannot fail.
- Deleted references and containers are kept until the outermost commit.
- Text to players, disconnections and audit entries wait in the log and are released on commit. A rolled-back command shows only a short generic apology.

## 14. Persistence

The live world is in memory. SQLite holds a copy that is always consistent and at most one save interval old.

1. A change marks its container, chunk or character dirty. Nothing is written yet.
2. Every `db.save_ms`, between commands, the main thread encodes everything dirty into one batch. No command is half-done then, so the batch is a consistent picture.
3. The writer commits the batch as one transaction. Both sides of a trade are saved together or not at all.
4. One batch at a time. If one is still being written, changes gather for the next. A failed batch is kept and retried with a growing delay, and admins online are told.
5. A new or deleted character does not wait for the interval: its batch starts at once.
6. Nothing is unloaded until the batch with its last change has committed. While a batch is on its way or waits to be tried again, nothing is unloaded at all.
7. Account changes and admin commands do not wait for the interval; the person is told it worked only after the commit.

Settings: `journal_mode=WAL`, `synchronous=NORMAL`, `fullfsync=ON` (for macOS; it does nothing elsewhere), `foreign_keys=ON`. An exclusive lock on a file beside the database stops a second server from starting. While the server runs, no other program can open the database, and the index of the write-ahead log is in the memory of the server (SQLite's `unix-excl`): as a file it would be mapped, and whoever cut that file short would end the server. A power failure can lose the last few seconds, never damage the file. The main, writer and loader threads each have their own connection; only the writer's can write. The database is checked (`quick_check`) every time it is opened, and refused if it is damaged, belongs to another program or cannot be written. The counters in `meta` must be there and above every number in use, or numbers would be given out twice; and a world that has something in it must have its list of objects. Every refusal names the file or the table and what to do.

```sql
CREATE TABLE meta (
  key   TEXT PRIMARY KEY,          -- schema_version, next_id, world_time_ms
  value INTEGER NOT NULL
);
CREATE TABLE settings (
  key   TEXT PRIMARY KEY,          -- motd, maintenance message
  value TEXT NOT NULL
);
CREATE TABLE accounts (
  account_id    INTEGER PRIMARY KEY,
  name          TEXT NOT NULL UNIQUE COLLATE NOCASE,
  pass_hash     TEXT NOT NULL,     -- argon2 encoded form: settings, salt, hash
  must_change   INTEGER NOT NULL DEFAULT 0,
  level         INTEGER NOT NULL DEFAULT 0,
  locked_until  INTEGER NOT NULL DEFAULT 0,   -- 0 no, -1 forever
  lock_reason   TEXT,
  muted_until   INTEGER NOT NULL DEFAULT 0,
  created_at    INTEGER NOT NULL,
  last_seen_at  INTEGER
);
CREATE TABLE account_notes (
  note_id    INTEGER PRIMARY KEY,
  account_id INTEGER NOT NULL REFERENCES accounts(account_id) ON DELETE CASCADE,
  author     TEXT NOT NULL,
  at         INTEGER NOT NULL,
  body       TEXT NOT NULL
);
CREATE TABLE bans (
  range      TEXT PRIMARY KEY,     -- address or CIDR range
  until      INTEGER NOT NULL,     -- -1 forever
  reason     TEXT,
  created_by TEXT NOT NULL,
  created_at INTEGER NOT NULL
);
CREATE TABLE objects (
  obj_id    INTEGER PRIMARY KEY,   -- e.g. 99; permanent
  name      TEXT NOT NULL UNIQUE,
  ref_total INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE containers (          -- characters and off-map locations
  container_id INTEGER PRIMARY KEY,
  kind         INTEGER NOT NULL,
  owner_ref    INTEGER NOT NULL DEFAULT 0,
  version      INTEGER NOT NULL,
  data         BLOB NOT NULL
);
CREATE TABLE characters (
  char_id        INTEGER PRIMARY KEY,
  account_id     INTEGER NOT NULL REFERENCES accounts(account_id),
  name           TEXT NOT NULL UNIQUE COLLATE NOCASE,
  container_id   INTEGER NOT NULL REFERENCES containers(container_id),
  x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL,
  created_at     INTEGER NOT NULL,
  last_played_at INTEGER
);
CREATE TABLE chunks (
  cx INTEGER NOT NULL, cy INTEGER NOT NULL, cz INTEGER NOT NULL,
  data BLOB NOT NULL,              -- terrain, regions, on-map locations
  PRIMARY KEY (cx, cy, cz)
) WITHOUT ROWID;
CREATE TABLE map_placements (      -- so importing again adds no duplicates
  map TEXT NOT NULL, object TEXT NOT NULL,
  x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL,
  PRIMARY KEY (map, x, y, z, object)
) WITHOUT ROWID;
CREATE TABLE audit (
  audit_id INTEGER PRIMARY KEY,
  at       INTEGER NOT NULL,
  account  TEXT,                   -- name, so it outlives the account
  address  TEXT,
  action   TEXT NOT NULL,
  target   TEXT,
  outcome  TEXT NOT NULL
);
CREATE INDEX characters_account ON characters (account_id);
CREATE INDEX characters_container ON characters (container_id);
CREATE INDEX audit_at ON audit (at);
CREATE INDEX audit_account ON audit (account, at);
```

**Encoding.** Every `data` blob has a format number, a checksum, the key names it uses, then its references and modifiers. Integers are little-endian with fixed widths. Objects are stored by `obj_id`. A blob also names the container or chunk it belongs to, so that one put in another's place is noticed. A chunk holds runs of equal terrain and regions, then the locations that have something in them. What a chest or NPC contains is in the row of that container, and its `owner_ref` names the copy that owns it.

**Decoding treats the database as untrusted.** Check every length against the bytes remaining. A bad blob makes that one container or chunk unavailable and logged, never a crash, and must never be overwritten by an empty one. The same goes for one that is sound by itself but does not fit the rest: a copy that exists twice, an ID that was never given out, a container inside itself, a wrong owner. The owner of such a container can be moved, but not deleted or replaced, until it is repaired. A character without its account, or with a container that is not its own, cannot be played: SQLite would refuse to save it, and with it the whole batch, every time.

**The whole check.** `admin_check` reads everything that is stored and reports, one line for each, what the server would refuse now or once it needs it: whoever sees no problem can start and play. `store_check` does the world: copies in two places, containers with no owner or two or inside themselves, IDs never given out, changed terrain that belongs to another location, objects that do not exist, totals and counters that cannot be. The rest are accounts nobody could sign in to, characters that could not be played, settings, bans, and SQLite's own `integrity_check` and `foreign_key_check`. The rules are the same functions that loading uses. `--check-db` and `@db check` run it for admins, and tests after every kill and at the end of every game. An object whose script is missing loads as an inert placeholder, so its copies are not lost.

**Migrations** run at startup in one transaction, after a backup. Refuse to open a database newer than the program.

**Backups** use SQLite's backup API daily and on request, keep the last `db.backup_keep`, and are opened and checked after writing. They are `var/backups/mud-YYYYMMDD-HHMMSS.db` (UTC), written under another name until they are good. The first is due a minute after the start if the last is a day old. Backups that seem to come from the future were made while the clock was wrong. They keep no new one from being made, and they are the first to go.

## 15. Errors and recovery

- Every call that can fail reports it, and every caller checks. Handle an error at the lowest level that can do something useful.
- A failure affects the smallest unit possible: one handler, one command, one session, one save batch, one sign-in, one chunk, one reload.
- When a later step fails, undo the earlier ones in reverse order.
- When a permission or password check cannot finish, the answer is no.
- Check every argument that comes from a client, a script, the database or a file. Use assertions only for the core's own mistakes.
- Players see a short generic message. Details go to the log once, where the error is handled.
- Other users of the machine may read nothing the server writes, whatever the mode mask it is started with: the database has password hashes, and logs have addresses.
- Ignore `SIGPIPE` and `SIGXFSZ`: the call that failed says so. `SIGTERM`, `SIGINT` and `SIGHUP` start a clean shutdown; `SIGHUP` not when it was ignored before, as under `nohup`.
- When stdin, stdout or stderr is closed at the start, `/dev/null` takes its place. A log or a connection in the place of stderr would receive what is meant for the terminal.
- Nobody waits for the reader of stderr. When a pipe is full or somebody pressed Ctrl-S in the terminal, the lines are only in the log file, and the next one that gets through says how many were left out. `stty tostop` does not stop a server in the background either.

Logs: the server log and the script log are separate files with time, level, source file and line, session, account and message. Session and account are those the work was done for, also when a result came back later or a script went on after waiting; what the server does on its own has none. Escape player text so it cannot forge a line. Rotate by size. A file that cannot be opened again is tried once a second, and the first line that can be written says how many are missing before it. No file, a log or any other, is opened or written in a way that could wait: a pipe in its place is an error like any other.

**Startup**, where any failure undoes the earlier steps and reports why:

1. Take a seed for random numbers and for hashing from the system, then read and check configuration.
2. Start logging.
3. Open the database, take the lock, check it, migrate.
4. Load every script; give new objects permanent IDs. Any script error stops startup, and so does a content directory without a single script, or a script where nothing loads it (section 7.1). A new database gets its world from the map files, and only then; when that cannot be saved, the server does not start.
5. Start helper threads, open ports, enter the loop.

**Script reload** loads the new version into a fresh environment, checks all of it, then switches between commands. If anything is wrong, the old version keeps running.

**Shutdown** stops new commands, takes everybody out of the world, saves a final batch, waits for it to commit, then closes everything in reverse order. What the network remembers, such as bans, goes only after the database is closed: the answer to a last `@ban add` may still be on its way. When the save fails it is tried again every second, for 40 seconds at most: the supervisors in `setup/` wait for 60. Then the server stops without it, and the log says so.

**After a crash** or `@restart`, a supervisor (`setup/mud.service` for systemd, `setup/mud.plist` for launchd) restarts the server and the world resumes from the last committed batch.

`--make-admin` and `--check-db` take the same lock as the server, so they refuse while it runs.

Command line: `mud [--config file]`, `--make-admin <account>`, `--check-config`, `--check-content`, `--check-db`, `--version`. Several checks run one after the other, up to the first that fails.

`--check-content` loads every script and then imports every map into a world that it throws away, with the limits of the configuration. What it calls good, a server with an empty database starts with.

## 16. Configuration

`mud.conf.lua` returns one table and is read in an empty Lua environment with an instruction limit. Every key has a type, range and default in the core. A file with an unknown key or bad value is rejected whole, with every problem listed. Keys marked R need a restart.

| Key | Start with | Meaning |
| --- | --- | --- |
| `dir.content` R / `dir.var` R | content / var | Scripts and maps; database, logs and backups. Relative to the file, or absolute |
| `net.port` R | 4000 | Plain telnet |
| `net.proxy_port` R | 4001 | From the TLS proxy, loopback only |
| `net.max_sessions` R | 500 | Connected sessions |
| `net.output_max` | 65536 | Output bytes waiting per session |
| `net.memory_mb` R | 64 | Memory of all sessions together |
| `admin.require_tls` | true | Admin commands need a secure connection |
| `input.raw_bytes` R | 2048 | Raw buffer per session |
| `input.line_max` R | 512 | Longest line |
| `input.subneg_max` R | 64 | Longest telnet subnegotiation |
| `input.dropped_per_min` | 50 | Bad characters before a warning, then a disconnect |
| `rate.cmd_burst` / `rate.cmd_per_sec` | 10 / 4 | Command rate |
| `rate.cmd_queue` | 20 | Lines that may wait |
| `rate.bytes_per_sec` | 1024 | Input rate |
| `rate.conn_per_ip_min` | 10 | New connections per address per minute |
| `rate.sessions_per_ip` | 5 | Concurrent sessions per address |
| `rate.signups_per_ip_hour` | 5 | New accounts per address per hour |
| `rate.admin_factor` | 5 | Admin limits are this many times higher |
| `budget.window_ms` / `budget.cpu_ms` | 10000 / 250 | Server time allowed per window |
| `hold.base_sec` / `hold.max_strikes` | 10 / 3 | First hold, and holds before a disconnect |
| `act.cone_degrees` | 60 | Width of a directional action |
| `act.distance_max` | 20 | Farthest spread |
| `act.depth_max` / `act.queue_max` | 16 / 1000 | Chain limits per command |
| `obj.mods_max` | 32 | Modifiers per reference |
| `obj.refs_max` | 1000 | References per container |
| `obj.chunk_max` | 10000 | References lying in the locations of one chunk, so that a script that makes things without end cannot fill the world from one place |
| `obj.nest_max` | 8 | Containers inside containers |
| `value.bytes_max` / `value.depth_max` | 4096 / 8 | Size and depth of one value. A number or a reference counts as 9 bytes, `true` and `false` as 1, text as its length and 5 more, a table as 5 and everything in it, names too |
| `script.handler_instr` | 200000 | Instructions per handler |
| `script.command_instr` | 2000000 | Instructions per command, everything included |
| `script.command_ms` | 100 | Deadline per command |
| `script.pattern_steps` | 1000000 | Steps inside C library loops per command |
| `script.tasks_max` / `script.tasks_per_pc` | 2000 / 10 | Commands and tasks waiting |
| `script.memory_mb` R | 128 | Lua memory |
| `world.memory_mb` R | 256 | World memory |
| `world.tick_ms` | 100 | Tick length |
| `world.command_ms` / `world.timer_ms` | 50 / 20 | Time slices |
| `world.unload_sec` | 300 | Idle time before a chunk unloads |
| `db.save_ms` | 5000 | Save interval |
| `db.backup_keep` | 14 | Backups kept |
| `log.bytes_max` / `log.keep` | 10485760 / 10 | Rotation |
| `session.login_sec` / `session.idle_sec` | 60 / 1800 | Time to sign in, and idle time in play |
| `session.linkdead_sec` | 60 | Time a character stays after a lost connection |
| `auth.memory_kb` / `auth.passes` | 65536 / 3 | Argon2id settings |
| `account.characters_max` | 10 | Characters per account |

## 17. Build

Two modes, DEBUG and RELEASE, chosen by one macro. DEBUG adds assertions, fault injection and sanitizers. Checks that protect against bad input are in both.

```makefile
# SPDX-License-Identifier: GPL-2.0-only
# See DESIGN.md, section 17.

MODE := debug
SAN  := address,undefined
CC   := clang
# One vendored copy of the libraries per mode; test and fuzz builds share it.
V    := build/vendor-$(MODE)
ifeq ($(MODE)-$(SAN),debug-address,undefined)
  B  := build/debug
else ifeq ($(MODE),debug)
  comma := ,
  B  := build/debug-$(subst $(comma),-,$(SAN))
else
  B  := build/$(MODE)
endif

SRC   := $(wildcard src/*.c)
TSRC  := $(wildcard tests/unit/*.c)
VSRC  := $(wildcard third_party/lua/*.c) \
         third_party/sqlite/sqlite3.c \
         $(addprefix third_party/argon2/src/,argon2.c core.c encoding.c ref.c thread.c blake2/blake2b.c)
OBJ   := $(SRC:%.c=$(B)/%.o)
TOBJ  := $(TSRC:%.c=$(B)/%.o)
VOBJ  := $(VSRC:third_party/%.c=$(V)/%.o)
CORE  := $(filter-out $(B)/src/main.o,$(OBJ)) $(VOBJ)
# A whole server, for the fuzz targets that need one.
FUZZOBJ := $(addprefix $(B)/tests/,fuzz/whole.o fuzz/standin.o unit/game.o unit/client.o unit/stage.o unit/program.o unit/dump.o)
# The tests replay what the fuzzer found.
REPLAY := $(patsubst %.c,$(B)/%.o,$(wildcard tests/fuzz/fuzz_*.c)) $(B)/tests/fuzz/whole.o

INC    := -Isrc -isystem third_party/lua -isystem third_party/sqlite \
          -isystem third_party/argon2/include -isystem third_party/argon2/src
CFLAGS := -std=c90 -pedantic-errors -Wall -Wextra -Wconversion -Werror \
          -Wstrict-prototypes -Wmissing-prototypes \
          -D_POSIX_C_SOURCE=200809L -MD -MP $(INC)
VFLAGS := -O2 -g -w -DSQLITE_THREADSAFE=2 -DSQLITE_OMIT_LOAD_EXTENSION \
          -DSQLITE_DQS=0 -DSQLITE_DEFAULT_MEMSTATUS=0 -DLUA_USE_POSIX -MD -MP $(INC)
LDLIBS := -lm -lpthread

ifeq ($(MODE),debug)
  CFLAGS  += -DBUILD_DEBUG -O1 -g3 -fno-omit-frame-pointer -fsanitize=$(SAN)
  LDFLAGS += -fsanitize=$(SAN)
  VFLAGS  += -DLUA_USE_APICHECK
  # ThreadSanitizer does not follow _longjmp, which Lua would choose.
  VFLAGS  += -D'LUAI_THROW(L,c)=longjmp((c)->b,1)' -D'luai_jmpbuf=jmp_buf' \
             -D'LUAI_TRY(L,c,a)=if (setjmp((c)->b) == 0) { a }'
  ifneq ($(findstring undefined,$(SAN)),)
    CFLAGS += -fno-sanitize-recover=undefined
  endif
else ifeq ($(MODE),release)
  CFLAGS  += -DBUILD_RELEASE -O2 -g -fstack-protector-strong
else
  $(error MODE must be debug or release)
endif

$(B)/mud: $(OBJ) $(VOBJ)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Some tests run the program itself.
$(B)/mudtest: $(CORE) $(TOBJ) $(REPLAY) | $(B)/mud
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(B)/fuzz_%: tests/fuzz/fuzz_%.c $(CORE) $(FUZZOBJ)
	$(CC) $(CFLAGS) -fsanitize=fuzzer $(filter %.c %.o,$^) $(LDLIBS) -o $@

$(B)/soak $(B)/siege: $(B)/%: $(B)/tests/soak/%.o $(CORE)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Not C90 and only for Linux: it takes the place of functions of the C library.
$(B)/liar.so: tests/soak/liar.c Makefile
	@mkdir -p $(@D)
	$(CC) -std=gnu99 -O2 -g -Wall -Wextra -Werror -fPIC -shared $< -ldl -o $@

$(V)/%.o: third_party/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(VFLAGS) -c $< -o $@

$(B)/tests/fuzz/fuzz_%.o: tests/fuzz/fuzz_%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -DLLVMFuzzerTestOneInput=fuzz_$* -c $< -o $@

$(B)/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

# The fuzzer needs coverage from the core too, so it gets its own build of it.
FUZZSAN := address,undefined,fuzzer-no-link

.PHONY: test fuzz soak siege clean
.PRECIOUS: $(V)/%.o $(B)/%.o
test: $(B)/mudtest
	$< $(ARGS)
fuzz:
	@mkdir -p tests/corpus/$(T) build/corpus/$(T)
	$(MAKE) MODE=debug SAN=$(FUZZSAN) build/debug-address-undefined-fuzzer-no-link/fuzz_$(T)
	build/debug-address-undefined-fuzzer-no-link/fuzz_$(T) -artifact_prefix=build/corpus/$(T)- $(if $(filter play admin map signin,$(T)),-detect_leaks=0) $(FUZZARGS) build/corpus/$(T) tests/corpus/$(T)
soak:
	$(MAKE) MODE=release build/release/mud build/release/soak
	build/release/soak $(SOAKARGS)
siege: $(B)/mud $(B)/siege
	$(B)/siege --server $(B)/mud $(SIEGEARGS)
clean:
	rm -rf build

-include $(OBJ:.o=.d) $(TOBJ:.o=.d) $(VOBJ:.o=.d) $(FUZZOBJ:.o=.d) $(REPLAY:.o=.d) $(wildcard $(B)/fuzz_*.d $(B)/tests/soak/*.d)
```

| Command | Does |
| --- | --- |
| `make` / `make MODE=release` | Build the server |
| `make test` | Build and run all tests |
| `make test ARGS="--filter telnet --seed 42"` | Run some tests, or replay a failure |
| `make test ARGS=--sweep` | Fault sweep (section 18) |
| `make test ARGS="--filter t --seed n --fault k"` | One run of a sweep again, with the fault at call *k*. Threads can move it by a few calls |
| `make test SAN=thread` | ThreadSanitizer, in its own build directory |
| `make fuzz T=telnet FUZZARGS=-max_total_time=60` | Fuzz one target |
| `make soak SOAKARGS="--players 100 --idle 400 --minutes 60"` | Play on a release server and measure it (section 18) |
| `make siege MODE=release SIEGEARGS="--rounds 8 --clients 200"` | Attack a running server and kill it in every way (section 18) |
| `make MODE=release build/release/liar.so` | The lying system for `--liar` of the siege; Linux only |

The fuzzer builds the core a second time with coverage. Without that it would see only the target's own few lines and search blindly. New inputs go to `build/corpus/`; keep the useful ones in `tests/corpus/`. An input that crashes is written beside them.

On Linux, clang needs its sanitizer runtime (`libclang-rt-dev` on Debian and Ubuntu). On macOS, Apple's clang has no libFuzzer; install LLVM and pass its `clang` as `CC` for `make fuzz`.

**Every push.** GitHub Actions builds both modes, runs every test and loads the content, on Linux and on macOS (`.github/workflows/tests.yml`). It does not run the fault sweep, ThreadSanitizer, the fuzzers or the soak.

A second workflow (`service.yml`) installs the server on both systems with the very commands of `setup/README.md` (`tests/service.sh`). An admin signs in with the first password and plays. Then the process is killed, ended with `@restart` and with `@shutdown`, and started and stopped by systemd or launchd: it must come back when it should and only then, with everything still there. On Linux the admin plays through stunnel, too.

## 18. Tests

Tests exist to break the code. For every test that confirms normal behavior, write at least three that attack it.

**Runner.** A small C program in `tests/`. Each test runs in its own forked process with a timeout, so a segfault or hang is a reported failure. After every test it checks for leaks, open undo marks and broken containers. Random tests print a seed that replays them; `--repeat n` runs each test n times, every time with the next seed. A test may have a table: then every row is a test of its own, `api.hostile.1551`. By default half as many tests again as there are cores run at once, because many of them wait for something.

**The script API** has three suites that no new function may be missing from. `results` holds what each function answers, exactly. `api.hostile` gives each function every kind of wrong value in every argument and option: it must come back soon, leave the world whole, change nothing if it fails, and explain itself in a sentence that a script author understands. `api.inside` calls each function from everywhere a script can run: filters, comparisons, metamethods, loops, handlers, timers, the prompt.

**Everything else that takes input** has tables too:

| Suite | Gives |
| --- | --- |
| `door` | Each question the server ever asks, from the account name to a menu of a script: some 80 hostile lines, raw telnet, one byte at a time, and a connection that ends in mid-line. Nobody else may notice, nothing secret may reach a log, and nobody becomes an admin |
| `admin.examples`, `admin.orders` | Every example of `@help` in the real game, where it must work, and every admin command with 16 hostile words in every place |
| `admin.in_the_way` | A pipe that nobody writes to, a directory, a link to itself or a device without an end, in the place of each file that an admin's command reads. There is an answer at once, and the version from before goes on working |
| `talk` | Some 690 short talks with the exact answers: what an admin reads after each command and what a visitor reads after each question, mostly after mistakes, and while something else happens. Somebody loses their connection, another admin is faster, time runs out, a script goes away, the configuration file is wrong |
| `files` | Every option of every kind of content file with wrong values, good files cut off or with one byte wrong, and a list of mistakes with the exact reason for each. A file is good, now and at the next start, or it is refused with its name and a reason, and the version from before goes on working |
| `folders` | Files in folders: deep, looping and unreadable ones, the same name twice, files that move while the server runs, and every way to import all maps: with bad ones among them, larger than memory, with a full disk, killed halfway. And files that nothing loads, wherever they lie |
| `typed` | Lines that arrive together: answers to several questions, commands behind them, everything from the account name to the first steps in one packet. Letters that do not exist here, and more lines than fit |
| `bounds` | Every setting just under, at and over its limits and as some other kind of value, in the file and after `@config set`; and a whole server with each setting as low and as high as it goes, where people can play and nothing stored is lost |
| `wire` | Each of the 256 telnet options: every way to say up to five things about it, broken subnegotiations, clients that answer everything in the same way forever, and random streams compared with a second, simpler parser |
| `damage` | Every column of the database with every kind of wrong value, rows and tables that are gone or changed, and files that are cut off or have wrong bytes. The server says why it does not start, or it runs and whoever is not touched by the damage plays on. Afterwards nothing is worse than before |
| `replay` | Every input in `tests/corpus` through its fuzz target, and then with random damage that is different every time |
| `random` | Programs that a grammar of the whole script API makes up, with handlers that answer every change by making more. One that fails, by itself, at its end or wherever its instructions run out, leaves the world exactly as it was; one that works leaves a world that is the same after a restart. And random texts, which every layout function must keep whole and inside its width |
| `storm` | Six people who trade the same coins and bags while the server is killed again and again: nothing is ever lost or there twice. And a crowd that signs up, plays, floods, hangs up and never reads, while an admin reloads broken scripts, makes backups and throws people out: one person in the middle plays on as if nothing happened. The same crowd again while calls that need memory, files, the database or the network keep failing: the server stays up, and nobody loses anything |
| `program` | The program itself: every option with good and bad files, stop signals once and thirty times, a second server on the same files or port, closed standard streams, a stderr that nobody reads, an answer that gets lost, any number of file descriptors from 4 to 39, and a full disk at 16 sizes; a pipe, a device or a directory in the place of a log, and somebody who deletes, cuts short or overwrites the files of the database while it runs. It says why it does not start, or it goes on; afterwards the database is good, unless somebody spoiled it |
| `events` | What listeners hear: every scope, filter, order and fact, what the event says about itself, and handlers that fail, cancel, delete and trigger each other |
| `elements` | What a screen reader says for each element, lines that grow while others write, ask, clear the screen or leave, any width of screen, and memory that runs out at every place in every element |
| `freeze` | Every way that was found to hold up the server |
| `real` | The real game: a story from the first word to the innkeeper to the open chest, what two people in one place see of each other, everything that `BUILDING.md` shows, every command and each of its short forms with some 60 kinds of arguments, characters that lack what every character has, and three people who run the most hostile scripts there are. It never says "Something went wrong", and somebody new can always sign in and play, also when one person has filled the world's memory in one of eight ways |

With `MUD_MESSAGES=file`, `files`, `damage` and `admin` also write down every answer they got, to be read by a person: is this what somebody can understand?

**Fault sweep.** `fault` lets a test make the Nth allocation, database call, socket call or thread start fail. The sweep runs a test again and again, failing the first such call, then the second, and so on. Every run must end in a clean error with nothing half-changed.

**Fuzz targets.**

| Target | Covers |
| --- | --- |
| `telnet` | Telnet parser and line input |
| `play` | Everything a player can send: from bytes to lines, commands, arguments and the scripts behind them |
| `admin` | Admin commands |
| `map` | Map importer |
| `signin` | Everything a connection sends before play: names, passwords, menus and telnet between them |
| `script` | Programs of the whole script API, chosen from the grammar of the suite `random` by the bytes of the input |
| `content` | Files of objects, commands, libraries, character creation and the prompt |
| `layout` | Any text through every function that lays text out |
| `proxy`, `markup`, `config`, `blob` | PROXY line, markup, configuration, stored containers and chunks |

`play`, `admin`, `map` and `signin` run a whole server, check the world after every input (`map` after every eighth), and check what was stored now and then. Such a server never frees exactly what one input allocated, so libFuzzer's own search for leaks is off there; the unit tests look for them. What a crash needs may lie in earlier inputs, so look at the state too.

**Soak.** `make soak` starts a release server in `build/soak` and plays on it: people arrive, make characters, walk, fight, talk, quit, lose their connection and come back. It reports how long lines take to be answered and how much memory the server uses. It fails when somebody is dropped or gets no answer, when 1% of the answers take more than 50 ms, or when the database is not good afterwards. A pause below 500 ms (`--pause`) measures the command rate each player is allowed, not the server. With `--server build/debug/mud` it also finds memory errors and leaks.

**Siege.** `make siege` starts a real server in `build/siege` and wants to bring it down. Hundreds of clients play, type every admin command, send noise, flood, never read, hang up in the middle, claim false addresses, and run scripts that eat memory, time and stack (`tests/soak/siege/`). Meanwhile files of the game and the configuration are damaged and loaded, and the process is stopped and continued. Each round ends in another way: `kill -9` at once or in the middle of saving, SIGTERM with and without a kill after it, `@shutdown`, `@restart`. When the storm is over an admin who took no part has to be able to sign in, repair, reload, check the database and play, and `--check-db` must find nothing. With `--liar build/release/liar.so` the system lies as well: up to one of five calls for memory, files, sockets and threads fails, does half of its work or comes back early, and the clock on the wall jumps by years.

What each area must survive:

| Area | Attacks |
| --- | --- |
| Input | Every byte value; lines at `line_max` −1, 0 and +1, split at every point; megabytes with no newline; IAC sequences split across reads; endless subnegotiation; negotiation loops; 1,000 commands in one packet; one byte per second; a client that never reads |
| Output | Markup and escape codes inside player names and speech; unclosed braces; wide and combining characters; boxes and tables narrower than their borders; width 0 and 65535 |
| Accounts | Two sign-ups for one name at once; 10,000 wrong guesses; a timing comparison of unknown accounts and wrong passwords; 50 sessions on one account; disconnect at every step; taking over a session at every step; damaged characters, hashes and places; `kill -9` while accounts and characters are made, compared with what players were told |
| Administration | Every command as a player, before sign-in, during chargen and over an insecure connection; demotion while signed in; removing the last admin; skipping the password check; a failed audit write; `@` commands sent from Lua |
| Containers | Random operations checked against a simple model; a bag into itself, directly and three deep; splitting a stack of 1; overflowing a count; deleting a reference inside its own handler; stale IDs |
| Activity | Handlers that delete their neighbors, move the actor, or trigger themselves; a failing handler on a request; chain and queue limits |
| Scripts | Everything in 7.3, including the `pcall` loop, the slow pattern and the other C loops; a script that waits forever, asks a player who leaves, or waits inside a handler; infinite recursion; memory bombs; errors in `__index`, `__close` and `__tostring`; reaching forbidden libraries; writing core data; a reload with a syntax error |
| Map | World edges, negative coordinates, chunk corners, an unload racing a change, a map imported twice |
| Persistence | Disk full; busy database; truncated and altered blobs; `kill -9` at random moments, 1,000 times, with the world checked after each restart |

Two more areas: the world check itself, which every test relies on, has to notice 27 kinds of damage, one at a time; and logs whose file cannot be written for a while must lose no line without saying so.

**Limits.** Every row in section 16 that names a limit needs a test just under it, at it and just over it.

**Measured** in December 2026 on a virtual machine with 4 cores at 2.1 GHz, server and players on the same machine:

| Goal of section 2 | Result |
| --- | --- |
| 100 active players, 500 sessions, one game thread | An hour with 100 active and 400 quiet people: nobody dropped, no line unanswered, 18 MB of memory from the first minutes to the last, although tests and fuzzers were running beside it. Checking a password takes another 64 MB for that moment |
| 99% of commands within 50 ms | 99% within 5.9 ms and all within 25 ms, of 174,196. Steady over the whole time. Speech in front of hundreds of people takes longest |
| Everybody at once, as after a restart | 500 new people in the same instant: all are in after about 100 seconds, while 99% of the commands of those who play take less than 4 ms |
| Nothing crashes or corrupts | 20,295 tests, also with 60 of them at once on 4 cores. They run 99.7% of the lines in `src/`. Each of 28,207 points where memory, disk or network can fail was made to fail. No finding left by the address, undefined-behavior, thread and memory sanitizers |
| Nobody brings it down | Siege with 1,000 clients under the address sanitizer: 14 rounds, 336,000 connections, 54 GB sent, stopped or killed 207 times. On a system that lies: 25 rounds, 132,000 failed or false calls, clocks between 1970 and 2262. Repeated with 28 rounds, 70,000 connections and 170 stops when the game was complete. The database was good every time |
| A slow disk holds up nobody | With three seconds for each `fsync`, 99% of commands within 3.1 ms and all within 7.5 ms. Only who signs up waits |
| Fuzzing | 30 to 39 minutes for each of the 12 targets, some 630 million inputs, without a crash |

Every test also passes on macOS 26 with Apple silicon. The goals above were not measured there. The installation of `setup/` was tried on a real machine of each kind, with systemd and stunnel and with launchd, and is tried again with every change.

Not done yet: 24 hours of soak (`--minutes 1440`), and fuzzing for days.

## 19. Build order

A step is done when its tests pass under AddressSanitizer and UndefinedBehaviorSanitizer and its check works.

| Step | Build | Check |
| --- | --- | --- |
| 1 | Repository, Makefile, vendored libraries, `CLAUDE.md`, `platform_*`, test runner | A deliberate segfault, hang and leak are each reported; it all builds on Linux and macOS |
| 2 | The rest of Base | The fault sweep passes over all of it |
| 3 | Network | An echo server survives 500 hostile fake clients |
| 4 | `object`, `container`, undo of world changes | Ten million random operations match the model |
| 5 | `script_vm`, `script_api`, terminal API, tasks, the step patch | Every hostile script is stopped and leaves no trace |
| 6 | `chunk` in memory, `world`, `action`, `timer`, map import | Over telnet, with a temporary test character: walk the harbor map, find the secret door, fight a goblin, die of poison |
| 7 | `db`, chunk loading and unloading, save batches | 1,000 random kills always leave a consistent world |
| 8 | Accounts, auth, audit, characters, chargen | A new player signs up, creates a character, plays, leaves and returns |
| 9 | All of section 12, reloads, backups, shutdown, the stunnel setup | An admin finds and fixes a broken script without anyone disconnecting; a player can run none of it |
| 10 | Long fuzzing, a 24-hour soak, tuning | The goals in section 2 are measured and met |

Step 6 is the first playable moment. It comes before accounts and saving so that real scripts test the world model while it is still cheap to change.
