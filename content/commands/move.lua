-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "go", "walk" }, help = "Take one step without looking around: go north" }

function cmd_move(pc, args)
  if not args.dir then pc:tell("Which way?") return end
  if pc:act{ action = "move", distance = 1,
             direction = args.dir, filter = { "door" } } then
    pc:step(args.dir)
  end
end
