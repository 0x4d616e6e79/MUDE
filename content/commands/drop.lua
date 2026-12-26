-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Put something down: drop dagger, drop 3 coins" }

local things = use("lib/things")

function cmd_drop(pc, args)
  if args.text == "" then pc:tell("Drop what?") return end
  local name, n = things.amount(args.text)
  local item = pc:find_one{ tag = "item", match = name }
  if not item then pc:tell("You have nothing like that.") return end
  item = item:split(math.min(n, item.count))
  if not pc:act{ action = "drop", target = item } then return end
  local what = things.some(item)
  item.wielded = nil
  item:move_to(pc.location)
  pc:tell("You drop " .. what .. ".")
end
