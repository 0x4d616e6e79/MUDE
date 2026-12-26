-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Sell something for half of what it is worth: sell dagger" }

local things = use("lib/things")

function cmd_sell(pc, args)
  if not things.close(pc, { tag = "merchant" }) then pc:tell("Nobody buys anything here.") return end
  local item = args.text ~= "" and pc:find_one{ tag = "item", match = args.text }
  if not item then pc:tell("Sell what? You have nothing like that.") return end
  local price = (item.price or 0) // 2
  if price < 1 then pc:tell("Nobody wants to buy " .. text.article(item.name) .. ".") return end
  if item.contents and #item.contents:find{ limit = 1 } > 0 then pc:tell("There is still something in it.") return end
  local name = item.name
  item:split(1):delete()
  pc:create("coin", nil, price)
  pc:tell("You sell " .. text.article(name) .. " for " .. text.plural(price, "coin") .. ".")
end
