-- SPDX-License-Identifier: GPL-2.0-only
object { id = "goblin_spawner", name = "goblin den", tags = { "spawner" },
         spawns = "goblin", cap = 2, interval = 60 }

listen { activity = "create", scope = "self", handler = "refill" }
listen { activity = "timer", scope = "self", handler = "refill" }

function refill(self, event)
  local missing = self.cap - self.spawned
  for _ = 1, missing do
    self:spawn(self.spawns)
  end
  self:after(self.interval)
end
