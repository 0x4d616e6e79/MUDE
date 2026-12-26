-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Leaves work behind" }

function cmd_later(pc, args)
  for i = 1, 100 do
    start(function(n)
      wait(random() * 5)
      local where = pc.location
      where:create("ticker", { n = n })
      wait(random(0, 3))
      if chance(30) then pc:run("later") end
      if chance(5) then pc:leave_game() end
      while chance(90) do wait(0.05) where:tell("Still here.") end
      error("late")
    end, i)
  end
end
