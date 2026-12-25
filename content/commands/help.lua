-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "commands", "?" }, help = "This list, or one command: help get" }

function cmd_help(pc, args)
  local rows, list = {}, world.commands(pc)
  for _, c in ipairs(list) do
    if args.text == "" or c.name == args.text then rows[#rows + 1] = { "{bold}" .. c.name .. "{/}", c.help or "" } end
  end
  if #rows == 0 then pc:tell("There is no such command.") return end
  pc:table(rows, { headers = { "Command", "Does" } })
end
