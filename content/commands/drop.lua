-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Put something down: drop dagger" }

function cmd_drop(pc, args)
  local item = pc:find_one{ tag = "item", match = args.text }
  if not item then pc:tell("You have nothing like that.") return end
  item = item:split(1)
  if not pc:act{ action = "drop", target = item } then return end
  item.wielded = nil
  item:move_to(pc.location)
  pc:tell("You drop " .. text.article(item.name) .. ".")
end
