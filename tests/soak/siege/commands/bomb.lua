-- SPDX-License-Identifier: GPL-2.0-only
command { help = "As many things as will fit" }

function cmd_bomb(pc, args)
  local where = pick { pc, pc.location, pc.location:create("sack").contents }
  for n = 1, 1e7 do
    where:create(pick { "dagger", "sack", "echo", "ticker", "goblin", "goblin_spawner", "wooden_door" }, chance(50) and { n = n, text = ("t"):rep(random(0, 4000)) } or nil, random(1, 1000))
    if n % 100 == 0 then wait(0) end
  end
end
