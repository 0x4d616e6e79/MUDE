# MUDE

A telnet MUD server: a small core in C90 that knows nothing about the game, and a game made
of Lua scripts and data. New objects, commands, maps and rules never need a change in C, and
scripts are loaded again while people play.

- **Everything in the game is a Lua file**: terrain, items, creatures, afflictions, commands,
  character generation, the prompt.
- **A rich API for scripts**: any script can reach any part of the world, talk to any player,
  ask questions, show menus, tables, maps, minimaps, progress bars and charts, and draw in
  full color, without knowing anything about ANSI codes, telnet or the network.
- **Commands are all or nothing.** A script that fails is taken back completely. Limits on
  time, memory and output keep a bad script or a hostile player from holding up the others.
- **Nothing gets lost.** The world is in SQLite and survives a crash or a power failure with
  at most a few seconds missing. Backups are made every day.
- **Accounts, sign-in and administration are in the core**, with an audit log, and work even
  when the scripts are broken.

## Try it

It runs on 64-bit Linux and macOS, and needs clang (`apt install clang libclang-rt-dev` on
Debian and Ubuntu, `xcode-select --install` on macOS). Everything else is included.

```sh
make -j MODE=release
```

```sh
build/release/mud
```

Then play, from another terminal:

```sh
telnet localhost 4000
```

The first start makes a small harbor town from `content/maps/`: an inn, a cellar with rats, a
locked chest, and goblins behind a wall that is not quite one. `help` lists the commands.

To become an admin, stop the server and run `build/release/mud --make-admin <name>`; `@help`
lists what admins can do. How to run it for others, with TLS, a supervisor and backups, is in
[setup/README.md](setup/README.md).

## A command and an object

```lua
-- content/commands/hug.lua
command { help = "Hug somebody near you: hug innkeeper" }

function cmd_hug(pc, args)
  for _, place in ipairs(world.locations_in_range(pc, 1)) do
    for _, who in ipairs(place:characters()) do
      if who ~= pc and who.name:lower() == args.text:lower() then
        local name = who.is_pc and who.name or "the " .. who.name
        pc:tell("You hug {bold}" .. name .. "{/}.")
        place:tell(pc.name .. " hugs " .. name .. ".", pc)
        return
      end
    end
  end
  pc:tell("{dim}There is nobody like that here.{/}")
end
```

```lua
-- content/objects/lantern.lua
object { id = "lantern", name = "lantern", tags = { "item" }, glyph = "i", color = "yellow" }

listen { activity = "create", scope = "self", handler = "on_create" }
listen { activity = "timer", scope = "self", handler = "on_timer" }

function on_create(self) self:after(60) end

function on_timer(self)
  self.location:tell("{yellow}The lantern flickers.{/}")
  self:after(60)
end
```

An admin loads them with `@script reload all`, and makes a lantern with `@spawn lantern`.
Folders keep a large game in order: `content/objects/tools/lantern.lua` is a lantern, too.
[BUILDING.md](BUILDING.md) shows step by step how to build a world. Section 7 of
[DESIGN.md](DESIGN.md) has the whole API, section 8 more examples.

## What is where

| Path | Holds |
| --- | --- |
| [BUILDING.md](BUILDING.md) | How to build a world: places, things, people, tasks, commands |
| [DESIGN.md](DESIGN.md) | The complete specification: world, scripts, network, accounts, storage, tests |
| `src/` | The core |
| `content/` | The game: objects, commands, libraries, maps |
| `mud.conf.lua` | Every setting with its default |
| `setup/` | Files for systemd, launchd and stunnel, and how to run a server |
| `tests/` | Tests, fuzzers and a load test |
| `third_party/` | Lua, SQLite and argon2 |

## Tests

| Command | Does |
| --- | --- |
| `make -j test` | Builds and runs every test, with the address and undefined behavior sanitizers |
| `make test ARGS=--sweep` | Fails every allocation, database call and thread start in turn |
| `make test SAN=thread` | Looks for data races |
| `make fuzz T=telnet FUZZARGS=-max_total_time=60` | Fuzzes one part |
| `make soak` | Plays with many people on a release server and measures it |
| `make siege MODE=release` | Attacks a release server and kills it in every way |

## License

Copyright (C) 2026 the authors of MUDE.

This program is free software; you can redistribute it and/or modify it under the terms of
the GNU General Public License, version 2, as published by the Free Software Foundation. It is
distributed in the hope that it will be useful, but without any warranty; without even the
implied warranty of merchantability or fitness for a particular purpose. See
[LICENSE](LICENSE) for the details.

Lua, SQLite and argon2 in `third_party/` have their own licenses, listed in
[third_party/README.md](third_party/README.md).
