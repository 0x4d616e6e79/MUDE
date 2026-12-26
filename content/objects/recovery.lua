-- SPDX-License-Identifier: GPL-2.0-only
-- Carried by whoever heals by themselves: one point every ten seconds, but not
-- while something ails them.
object { id = "recovery", name = "recovery", tags = { "trait" }, interval = 10, heals = 1 }

listen { activity = "create", scope = "self", handler = "begin" }
listen { activity = "update", scope = "here", handler = "begin" }
listen { activity = "timer", scope = "self", handler = "heal" }

local function hurt(self)
  local hp = self.container and self.container:find_one{ object = "hit_points" }
  return hp and hp.value < hp.max
end

function begin(self, event)
  if not self.timer and hurt(self) then self:after(self.interval) end
end

function heal(self, event)
  if hurt(self) and not self.container:find_one{ tag = "affliction" } then self.container:add("hit_points", self.heals) end
  if hurt(self) then self:after(self.interval) end
end
