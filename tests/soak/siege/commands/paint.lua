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
    pcall(to.set_screen, to, { width = random(0, 400), height = random(0, 200), colors = pick { 0, 16, 256, 16777216, 7 }, utf8 = chance(50), reader = chance(10) })
  end
  pc:page(all:rep(5))
end
