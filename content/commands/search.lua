-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Look for what is hidden nearby: search, search east" }

function cmd_search(pc, args)
  pc:tell("You search carefully.")
  pc:act{ action = "search", distance = 2,
          direction = args.dir or "all", filter = { "wall" } }
end
