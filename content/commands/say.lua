-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Speak to everyone who can hear you" }

function cmd_say(pc, args)
  if pc.is_muted then pc:tell("You cannot speak.") return end
  if args.text == "" then pc:tell("Say what?") return end
  pc:tell('You say, "' .. args.text .. '"')
  for _, other in ipairs(world.pcs_in_range(pc, 10)) do
    if other ~= pc then other:tell("{bright_cyan}" .. pc.name .. '{/} says, "' .. args.text .. '"') end
  end
end
