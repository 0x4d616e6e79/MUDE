-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Give something to somebody: give 3 coins to anna" }

local things = use("lib/things")

-- A player takes everything. Everybody else decides: who listens for "offer" and
-- wants the thing takes it, and it is no longer there afterwards.
function cmd_give(pc, args)
  local words, name = things.halves(args.text, "to")
  if not words then pc:tell("Give what to whom? For example: give coin to anna") return end
  local who = world.find_pc(name)
  if who and (who == pc or who.location ~= pc.location) then who = nil end
  local npc = not who and things.close(pc, { tag = "person", match = name })
  if not who and not npc then pc:tell("There is nobody like that here.") return end
  local wanted, n = things.amount(words)
  local item = pc:find_one{ tag = "item", match = wanted }
  if not item then pc:tell("You have nothing like that.") return end
  item = item:split(math.min(n, item.count))
  if not pc:act{ action = "give", target = item } then return end
  if npc then
    local id = item.id
    pc:act{ action = "offer", target = npc, data = item }
    local left = world.ref(id)
    if left and left.container == pc then pc:tell("The " .. npc.name .. " does not want that.") end
    return
  end
  local what = things.some(item)
  item.wielded = nil
  item:move_to(who)
  pc:tell("You give " .. what .. " to " .. who.name .. ".")
  who:tell("{bright_cyan}" .. pc.name .. "{/} gives you " .. what .. ".")
end
