-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Who is here" }

function cmd_who(pc, args)
  local names = {}
  for _, other in ipairs(world.pcs()) do names[#names + 1] = other.name end
  table.sort(names)
  pc:tell(#names == 1 and "You are alone." or "Playing now:")
  pc:columns(names)
end
