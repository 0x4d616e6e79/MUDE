-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Changes everything that is loaded" }

function cmd_mess(pc, args)
  local all = world.find { limit = 1000 }
  for i = 1, #all do
    local one, two = pick(all), pick(all)
    pcall(pick {
      function() one:move_to(two.contents) end,
      function() one:move_to(two.container) end,
      function() one:move_to(one.contents) end,
      function() one:split(random(1, one.count)):move_to(pc) end,
      function() one:replace(two.object, { a = 1 }) end,
      function() one:delete() two:move_to(one.container) end,
      function() one:after(random() * 3) end,
      function() one:cancel_timer() end,
      function() one:set { a = i, b = ("b"):rep(random(1, 5000)), c = { { { i } } } } end,
      function() one.value = pick { math.huge, -math.huge, 0 / 0, math.maxinteger, math.mininteger, -0.0, "", {} } end,
      function() one:spawn(two.object) end,
      function() one:emit("noise", 10, { one = one, two = two }) end,
      function() world.data["k" .. random(1, 100)] = one:values() end,
      function() for r in one.contents:each() do r:delete() one.contents:create("dagger") end end,
    })
    if chance(3) then wait(0) end
    if chance(1) then error("half way") end
  end
end
