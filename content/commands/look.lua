-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "l", "examine", "x" }, help = "Look around, or at one thing: look dagger" }

local things = use("lib/things")

function cmd_look(pc, args)
  if args.text == "" then things.look(pc) return end
  local what = things.near(pc, args.text)
  if not what then pc:tell("You see nothing like that.") return end
  pc:tell(what.description or "It is " .. text.article(what.name) .. ".")
end
