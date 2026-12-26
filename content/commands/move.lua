-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "go", "walk" }, help = "Take one step without looking around: go north" }

local things = use("lib/things")

function cmd_move(pc, args)
  if not args.dir then pc:tell("Which way?") return end
  if pc:act{ action = "move", distance = 1,
             direction = args.dir, filter = { "door" } } then
    things.step(pc, args.dir)            -- pc:step(), and whoever stands there sees it
  end
end
