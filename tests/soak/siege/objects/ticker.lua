-- SPDX-License-Identifier: GPL-2.0-only
-- Many timers, and each of them does something that may not work.
object { id = "ticker", name = "ticker", tags = { "item" }, glyph = "o", beats = 0 }

listen { activity = "create", scope = "self", handler = "beat" }
listen { activity = "timer", scope = "self", handler = "beat" }

function beat(self, event)
  self.beats = self.beats + 1
  self:after(pick { 0.01, 0.1, 1, 3600, 1e9 })
  if chance(30) then self:split(1) end
  if chance(30) then self.container:create("ticker", { beats = random(9) }, random(1, 50)) end
  if chance(10) then self:move_to(world.location(random(-2000, 2000), random(-2000, 2000), random(-9, 9))) end
  if chance(20) then self:replace("sack", { was = "ticker" }) end
  if chance(5) then local n = 0 while true do n = n + 1 end end
  if chance(20) then self:delete() end
end
