-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "shop" }, help = "Buy something from whoever sells here: buy, or buy bread" }

local things = use("lib/things")

function cmd_buy(pc, args)
  local seller = things.close(pc, { tag = "merchant" })
  if not seller then pc:tell("Nobody sells anything here.") return end
  local choices = {}
  for i, name in ipairs(seller.sells) do
    local it = world.object(name)
    choices[i] = { text.pad(it.name, 20) .. " {yellow}" .. text.plural(it.price, "coin") .. "{/}", name }
  end
  local name
  if args.text ~= "" then
    for _, one in ipairs(seller.sells) do
      if (" " .. world.object(one).name):find(" " .. args.text:lower(), 1, true) then name = name or one end
    end
    if not name then pc:tell("Nobody sells that here.") return end
  else
    local here = pc.location
    name = pc:menu("What would you like?", choices, { cancel = "Nothing", timeout = 120 })
    if not name or pc.location ~= here then return end
  end
  local it, purse = world.object(name), pc:find_one{ object = "coin" }
  if (purse and purse.count or 0) < it.price then pc:tell("You do not have enough coins for that.") return end
  purse:split(it.price):delete()
  pc:create(name)
  pc:tell("You buy " .. text.article(it.name) .. " for " .. text.plural(it.price, "coin") .. ".")
end
