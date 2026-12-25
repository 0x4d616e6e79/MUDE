-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "shut" }, help = "Close a door: close south" }

function cmd_close(pc, args)
  if not args.dir then pc:tell("Close which way?") return end
  pc:act{ action = "close", distance = 1, direction = args.dir, filter = { "door" } }
end
