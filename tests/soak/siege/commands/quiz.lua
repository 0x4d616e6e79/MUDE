-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Questions without end" }

function cmd_quiz(pc, args)
  for i = 1, 30 do
    local who = pick(world.pcs()) or pc
    start(function() local _ = pick(world.pcs()):ask("And you? ", { timeout = random(1, 5) }) end)
    pick({
      function() return pc:ask("What? ", { secret = chance(50), max = random(1, 300), timeout = random(1, 9) }) end,
      function() return pc:ask_number("How many? ", { min = random(0, 5), max = random(5, 9), timeout = 2 }) end,
      function() return pc:menu("Which?", { "one", "two", { "{red}three{/}", {} } }, { cancel = "none", timeout = 3 }) end,
      function() return pc:confirm("Really? ") end,
      function() return pc:ask_lines("Tell me more.", { max = 50 }) end,
      function() return pc:ask_name("Who? ") end,
      function() return pc:pause("Enter: ") end,
      function() return who:ask("Hm? ", { timeout = 1 }) end,
    })()
    if chance(10) then who:leave_game() end
    if chance(10) then who:run(pick { "quit", "bomb", "quiz", "look", "@shutdown 0", "shove" }) end
  end
end
