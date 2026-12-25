-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "take" }, help = "Pick something up: get dagger, or get all" }

local function take(pc, item)
  if not pc:act{ action = "take", target = item } then return end
  item:move_to(pc)
  pc:tell("You take " .. text.article(item.name) .. ".")
end

function cmd_get(pc, args)
  if args.text == "" then pc:tell("Get what?") return end
  if args.text == "all" then
    for _, item in ipairs(pc.location:find{ tag = "item" }) do take(pc, item) end
    return
  end
  local item = pc.location:find_one{ tag = "item", match = args.text }
  if item then take(pc, item:split(1)) else pc:tell("You see nothing like that to take.") end
end
