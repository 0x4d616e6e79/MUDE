# Vendored libraries

| Directory | Version | Source | SHA-256 of the archive |
| --- | --- | --- | --- |
| `lua` | 5.4.7 | https://www.lua.org/ftp/lua-5.4.7.tar.gz | `9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30` |
| `sqlite` | 3.54.1 | https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip | `0a9c8e34352dad46006aa82836d5383bff9dc6bc9ce5a60553c05aa30e6ad1f9` |
| `argon2` | 20190702 | https://github.com/P-H-C/phc-winner-argon2/archive/refs/tags/20190702.tar.gz | `daf972a89577f8772602bf2eb38b6a3dd3d922bf5724d45e7f9589b5e830442c` |

`lua` holds the files of `src/` without the standalone programs, and one change:
`lmudstep.h` is new and `mud-steps.patch` has been applied to `lbaselib.c`,
`lobject.c`, `lstring.c`, `lstrlib.c`, `ltable.c`, `ltablib.c`, `ltm.c`,
`lutf8lib.c` and `lvm.c`. It limits work done inside C, and compares strings by
their bytes instead of the locale (DESIGN.md, section 7.3).
Apply it again after an upgrade.

`argon2` holds `include/` and the files of `src/` that the library needs.
