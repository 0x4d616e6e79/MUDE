-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Put something into a chest or bag: put 3 coins in chest" }

local things = use("lib/things")

function cmd_put(pc, args)
  local words, into = things.halves(args.text, "into")
  if not words then words, into = things.halves(args.text, "in") end
  if not words then pc:tell("Put what into what? For example: put coin in chest") return end
  local box = things.box(pc, into)
  if not box then return end
  local name, n = things.amount(words)
  local item = pc:find_one{ tag = "item", match = name, where = function(r) return r ~= box end }
  if not item then pc:tell("You have nothing like that.") return end
  item = item:split(math.min(n, item.count))
  if not pc:act{ action = "put_in", target = box, data = item } then return end
  local what = things.some(item)
  item.wielded = nil
  item:move_to(box.contents)
  pc:tell("You put " .. what .. " into the " .. box.name .. ".")
end
