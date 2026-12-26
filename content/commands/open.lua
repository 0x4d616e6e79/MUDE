-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Open a door or a chest: open south, open chest" }

local things = use("lib/things")

function cmd_open(pc, args)
  local it = args.text ~= "" and things.near(pc, args.text)
  if it and it:has_tag("container") then
    if not it.closed then pc:tell("It is open.") return end
    if not pc:act{ action = "open", target = it } then return end
    it.closed = false
    pc:tell("You open the " .. it.name .. ". Inside: " .. (things.names(it.contents) or "nothing") .. ".")
    if it.container == pc.location then things.shown(pc, "opens the " .. it.name .. ".") end
  elseif args.dir then
    if things.door(pc, args.dir) then pc:act{ action = "open", distance = 1, direction = args.dir, filter = { "door" } } end
  else
    pc:tell("Open what?")
  end
end
