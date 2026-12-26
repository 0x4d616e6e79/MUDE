# MUD server

A telnet MUD: a C90 core that knows nothing about the game, and a game made of Lua.
`DESIGN.md` is the complete specification. Read the section you are changing first,
and update it in the same commit when the behavior changes.

## Commands

| Command | Does |
| --- | --- |
| `make -j` | Build the server, `build/debug/mud` |
| `make -j MODE=release` | Build `build/release/mud` |
| `make -j test` | Build and run every test |
| `make test ARGS="--filter telnet --seed 42"` | Some tests, or replay a failure |
| `make test ARGS=--sweep` | Fault sweep |
| `make test SAN=thread` | ThreadSanitizer, in its own build directory |
| `make fuzz T=telnet FUZZARGS=-max_total_time=60` | Fuzz one target |
| `make soak SOAKARGS="--players 100 --minutes 5"` | Load a release server and measure it |
| `make siege MODE=release SIEGEARGS="--rounds 8"` | Attack a release server and kill it in every way |

Needs clang with its sanitizer runtime (`libclang-rt-dev` on Debian and Ubuntu).

## Rules that are easy to break

- C90 only: no `//`, no declarations after statements, no `long long`, no VLAs.
- POSIX calls belong in `src/platform_*.c` and nowhere else.
- It must build on macOS too, which GitHub Actions checks: `U64_MAX`, not `UINT64_MAX`
  (DESIGN.md section 3).
- Text is always a pointer and a length. Never assume a terminating zero.
- Every change to the world records its undo first, then happens. Rollback cannot fail,
  so it must not allocate.
- A C function called from Lua finishes and releases everything before it raises an error,
  because Lua errors `longjmp` past cleanup.
- Files in `src/` may use groups above them in DESIGN.md section 4, never below.
- Tests attack: at least three hostile tests for each one that confirms normal behavior.
