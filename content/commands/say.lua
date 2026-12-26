-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "'", '"' }, help = "Speak to everyone who can hear you: say Hello! or 'Hello!" }

local things = use("lib/things")

function cmd_say(pc, args)
  if pc.is_muted then pc:tell("You cannot speak.") return end
  if args.text == "" then pc:tell("Say what?") return end
  pc:tell('You say, "' .. args.text .. '"')
  things.aloud(pc.location, "{bright_cyan}" .. pc.name .. '{/} says, "' .. args.text .. '"', pc)
  pc:emit("speech", 10, args.text)       -- for whoever listens, like the innkeeper
end
