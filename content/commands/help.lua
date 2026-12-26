-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "commands", "?" }, help = "This list, or one command: help get" }

-- The command which somebody means by a word: its name, another name of it, or how it begins.
local function meant(list, word)
  for _, c in ipairs(list) do
    if c.name == word then return c end
    for _, other in ipairs(c.aliases) do if other == word then return c end end
  end
  for _, c in ipairs(list) do if c.name:sub(1, #word) == word then return c end end
end

function cmd_help(pc, args)
  local list = world.commands(pc)
  if args.text ~= "" then
    local c = meant(list, args.text:lower())
    if not c then pc:tell("There is no such command. Type {bold}help{/} to see all of them.") return end
    pc:tell("{bold}" .. c.name .. "{/}: " .. (c.help or "Nobody has written down what it does."))
    if #c.aliases > 0 then pc:tell("Or type: " .. table.concat(c.aliases, ", ")) end
    return
  end
  local rows = {}
  for i, c in ipairs(list) do rows[i] = { "{bold}" .. c.name .. "{/}", c.help or "" } end
  pc:table(rows, { headers = { "Command", "Does" } })
end
