-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "l", "examine", "x" }, help = "Look around, at one thing, or into it: look dagger, look in chest" }

local things = use("lib/things")

function cmd_look(pc, args)
  if args.text == "" then things.look(pc) return end
  local into = args.text:match("^in%s+(.+)$")
  if into then
    local box = things.box(pc, (into:gsub("^the%s+", "")))
    if box then pc:tell("Inside: " .. (things.names(box.contents) or "nothing") .. ".") end
    return
  end
  local what = things.near(pc, args.text)
  if not what then pc:tell("You see nothing like that.") return end
  pc:tell(what.description or "It is " .. text.article(what.name) .. ".")
end
