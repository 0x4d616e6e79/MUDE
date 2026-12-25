-- SPDX-License-Identifier: GPL-2.0-only
object { id = "hit_points", name = "hit points", tags = { "stat" }, value = 10, max = 10 }

listen { activity = "update", scope = "self", handler = "on_update" }

function on_update(self, event)
  if event.key == "value" and event.old > 0 and self.value <= 0 then
    self.container:emit("death")
  end
end
