-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Nobody stays where they are" }

local function somewhere()
  if chance(50) then return world.location(random(90, 110), random(30, 50), 0) end
  if chance(50) then return world.location(random(-3000, 3000), random(-3000, 3000), random(-20, 20)) end
  return world.location(pick { -2147483648, 2147483647, 0 }, pick { -2147483648, 2147483647, 0 }, pick { -2147483648, 2147483647, 0 })
end

function cmd_shove(pc, args)
  for _ = 1, 20 do
    local who = pick(world.pcs())
    pcall(function() who:move_to(somewhere()) end)
    pcall(function() somewhere():set_terrain(pick(world.objects("terrain")) or "water", { mark = random(9) }) end)
    pcall(function() somewhere():set_region(pick { "the_docks", "the_rusty_anchor", "nowhere" }) end)
    pcall(function() somewhere():create("goblin", nil, random(1, 5)) end)
    pcall(function() world.path(who.location, somewhere(), random(1, 1000)) end)
    pcall(function() who:step(pick { "north", "up", "southwest", "nowhere" }) end)
    if chance(20) then wait(random() / 10) end
  end
  pc:move_to(world.location(100, 40, 0))
end
