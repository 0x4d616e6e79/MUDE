-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Put something down: drop dagger, drop 3 coins, drop all" }

local things = use("lib/things")

local function drop(pc, item)
  if not pc:act{ action = "drop", target = item } then return end
  local what = things.some(item)
  item.wielded = nil
  item:move_to(pc.location)
  pc:tell("You drop " .. what .. ".")
  things.shown(pc, "drops " .. what .. ".")
end

function cmd_drop(pc, args)
  if args.text == "" then pc:tell("Drop what?") return end
  if args.text == "all" then
    local all = pc:find{ tag = "item" }
    if #all == 0 then pc:tell("You carry nothing.") end
    for _, item in ipairs(all) do drop(pc, item) end
    return
  end
  local name, n = things.amount(args.text)
  local item = pc:find_one{ tag = "item", match = name }
  if item then drop(pc, item:split(math.min(n, item.count))) else pc:tell("You have nothing like that.") end
end
