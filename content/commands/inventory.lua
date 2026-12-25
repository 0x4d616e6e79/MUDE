-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "i", "inv" }, help = "What you carry" }

function cmd_inventory(pc, args)
  local rows = {}
  for _, item in ipairs(pc:find{ tag = "item" }) do
    rows[#rows + 1] = { item.count, item.name, item.wielded and "in your hand" or "" }
  end
  if #rows == 0 then pc:tell("You carry nothing.") return end
  pc:table(rows, { title = "You carry" })
end
