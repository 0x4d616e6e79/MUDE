-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Far too much text" }

function cmd_paint(pc, args)
  local junk = {}
  for i = 1, 60 do junk[i] = ("{" .. pick { "red", "#ff8800", "on_blue", "bold", "/", "reset", "{", "nonsense", "" } .. "}" .. utf8.char(random(32, 0x2fff))):rep(random(1, 40)) end
  local all = table.concat(junk, pick { "", " ", "\n", "\t" })
  for _, to in ipairs(chance(50) and { pc } or world.pcs()) do
    pcall(to.tell, to, all)
    pcall(to.box, to, all, { title = all, border = pick { "line", "double", "none", "ascii" }, width = random(-5, 300) })
    pcall(to.table, to, { junk, junk, { args.text } }, { title = "t", headers = junk })
    pcall(to.columns, to, junk, { width = random(-1, 100) })
    pcall(to.bar, to, random(-5, 50), random(-5, 50), { width = random(-5, 500), label = all })
    pcall(to.draw_map, to, { distance = random(0, 40), at = world.location(random(80, 120), random(20, 60), 0) })
    pcall(to.bars, to, { { all, random(-5, 50) }, { "x", 5, random(-5, 50), color = "red" } }, { border = true, title = all, width = random(-5, 300) })
    pcall(to.graph, to, { random(), 5, random(-1e9 // 1 | 0, 1 << 40) }, { height = random(-1, 200), width = random(-1, 200) })
    pcall(to.grid, to, { ("#."):rep(random(0, 600)), all, junk }, { labels = true, key = true, wide = chance(50), marks = { { x = random(-5, 90), y = 1 } } })
    pcall(to.panels, to, { all, { all, title = all, width = random(-5, 100) }, "x" }, { gap = random(-5, 200) })
    pcall(to.tree, to, { all, { all, all, { all, "x" } } }, { width = random(-5, 200) })
    pcall(to.checklist, to, junk, { width = random(-5, 200) })
    pcall(to.compass, to)
    pcall(to.minimap, to, { distance = random(0, 40), pixels = chance(50), sight = chance(50), marks = { to, { at = pc, name = all, edge = true } } })
    start(function() to:progress(all, random(0, 5), { width = random(-5, 300), stop = function() return chance(5) end }) end)
    pcall(to.set_screen, to, { width = random(0, 400), height = random(0, 200), colors = pick { 0, 16, 256, 16777216, 7 }, utf8 = chance(50), reader = chance(10) })
  end
  pc:page(all:rep(5))
end
