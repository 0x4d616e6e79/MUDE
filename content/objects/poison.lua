-- SPDX-License-Identifier: GPL-2.0-only
object { id = "poison", name = "poison", tags = { "affliction" },
         damage = 1, interval = 5, ticks = 6 }

listen { activity = "create", scope = "self", handler = "on_create" }
listen { activity = "timer", scope = "self", handler = "on_timer" }

function on_create(self, event)
  self:after(self.interval)
end

function on_timer(self, event)
  local hp = self.container:find_one{ object = "hit_points" }
  if hp then hp.value = hp.value - self.damage end
  self.ticks = self.ticks - 1
  if self.ticks > 0 then self:after(self.interval) else self:delete() end
end
