-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "whisper" }, help = "Speak to one player, wherever they are: tell anna Hello!" }

function cmd_tell(pc, args)
  if pc.is_muted then pc:tell("You cannot speak.") return end
  local name, said = args.text:match("^(%S+)%s+(.+)$")
  if not name then pc:tell("Tell whom what? For example: tell anna Hello!") return end
  local who = world.find_pc(name)
  if not who or who == pc then pc:tell("Nobody like that is playing now.") return end
  pc:tell("You tell {bright_cyan}" .. who.name .. '{/}, "' .. said .. '"')
  who:tell("{bright_cyan}" .. pc.name .. '{/} tells you, "' .. said .. '"')
end
