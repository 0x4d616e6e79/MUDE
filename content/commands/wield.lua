-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Take a weapon in your hand: wield sword" }

function cmd_wield(pc, args)
  local weapon = pc:find_one{ tag = "weapon", match = args.text }
  if not weapon then pc:tell("You have no such weapon.") return end
  for _, old in ipairs(pc:find{ tag = "weapon", wielded = true }) do old.wielded = nil end
  weapon.wielded = true
  pc:tell("You wield " .. weapon.name .. ".")
end
