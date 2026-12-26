-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "take" }, help = "Pick something up: get dagger, get 3 coins, get all, get coin from chest" }

local things = use("lib/things")

-- A chest is asked too, because taking something out of it does not reach it.
local function take(pc, item, box)
  if box and not pc:act{ action = "take_out", target = box, data = item } then return end
  if not pc:act{ action = "take", target = item } then return end
  local what = things.some(item)
  item:move_to(pc)
  pc:tell("You take " .. what .. ".")
  things.shown(pc, "takes " .. what .. ".")
end

function cmd_get(pc, args)
  if args.text == "" then pc:tell("Get what?") return end
  local words, from = things.halves(args.text, "from")
  local box = from and things.box(pc, from)
  if from and not box then return end
  local place = box and box.contents or pc.location
  if (words or args.text) == "all" then
    local all = place:find{ tag = "item" }
    if #all == 0 then pc:tell("There is nothing to take.") end
    for _, item in ipairs(all) do take(pc, item, box) end
    return
  end
  local name, n = things.amount(words or args.text)
  local item = place:find_one{ tag = "item", match = name }
  if item then take(pc, item:split(math.min(n, item.count)), box) else pc:tell("You see nothing like that to take.") end
end
