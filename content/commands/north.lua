-- SPDX-License-Identifier: GPL-2.0-only
-- All directions. Unlike "go", it shows the new place.
command { aliases = { "n", "northeast", "ne", "east", "e", "southeast", "se", "south", "s",
                      "southwest", "sw", "west", "w", "northwest", "nw", "up", "u", "down", "d" },
          help = "Walk: north, ne, e, up and so on" }

local things = use("lib/things")

function cmd_north(pc, args)
  local allowed = pc:act{ action = "move", distance = 1, direction = args.dir, filter = { "door" } }
  if not allowed then return end
  if things.step(pc, args.dir) then things.look(pc) else pc:tell("You cannot go that way.") end
end
