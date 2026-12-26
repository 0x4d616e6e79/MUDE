-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "shut" }, help = "Close a door or a chest: close south, close chest" }

local things = use("lib/things")

function cmd_close(pc, args)
  local it = args.text ~= "" and things.near(pc, args.text)
  if it and it:has_tag("container") then
    if it.closed == nil then pc:tell("It has no lid.") return end
    it.closed = true
    pc:tell("You close the " .. it.name .. ".")
    if it.container == pc.location then things.shown(pc, "closes the " .. it.name .. ".") end
  elseif args.dir then
    if things.door(pc, args.dir) then pc:act{ action = "close", distance = 1, direction = args.dir, filter = { "door" } } end
  else
    pc:tell("Close what?")
  end
end
