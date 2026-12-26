# Vendored libraries

| Directory | Version | Source | SHA-256 of the archive |
| --- | --- | --- | --- |
| `lua` | 5.4.9 | https://www.lua.org/ftp/lua-5.4.9.tar.gz | `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6` |
| `sqlite` | 3.54.1 | https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip | `0a9c8e34352dad46006aa82836d5383bff9dc6bc9ce5a60553c05aa30e6ad1f9` |
| `argon2` | 20190702 | https://github.com/P-H-C/phc-winner-argon2/archive/refs/tags/20190702.tar.gz | `daf972a89577f8772602bf2eb38b6a3dd3d922bf5724d45e7f9589b5e830442c` |

## Licenses

The server as a whole is under the GNU General Public License, version 2 (`LICENSE` in the
top directory). These parts keep their own terms, which allow that:

| Directory | License | Text |
| --- | --- | --- |
| `lua` | MIT, copyright (C) 1994-2026 Lua.org, PUC-Rio | `lua/LICENSE`; it must go with every copy, also with a built program |
| `sqlite` | None needed: the authors gave it to the public domain | The first lines of `sqlite/sqlite3.c` |
| `argon2` | CC0 1.0 or Apache 2.0, at one's choice. This project chooses CC0, because Apache 2.0 does not go together with version 2 of the GPL | `argon2/LICENSE` |

`lua/lmudstep.h` and the changes in `lua/mud-steps.patch` are part of this project. They are
offered under the MIT license of Lua as well.

## What was changed

`lua` holds the files of `src/` without the standalone programs, and one change:
`lmudstep.h` is new and `mud-steps.patch` has been applied to `lbaselib.c`,
`ldebug.c`, `ldo.c`, `lobject.c`, `lstring.c`, `lstrlib.c`, `ltable.c`,
`ltablib.c`, `ltm.c`, `luaconf.h`, `lutf8lib.c` and `lvm.c`. It limits the stack
and work done inside C, and compares strings by their bytes instead of the locale
(DESIGN.md, section 7.3).
Apply it again after an upgrade.

`argon2` holds `include/` and the files of `src/` that the library needs.
