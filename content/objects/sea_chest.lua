-- SPDX-License-Identifier: GPL-2.0-only
-- A thing with its own room inside. It is locked, and fills up again some time
-- after it was opened. Another lock is a matter of the map:
-- { "sea_chest", { key = "bone_key" } }, or key = false for none.
object { id = "sea_chest", name = "sea chest", tags = { "container" }, glyph = "&", color = "#a06030",
         closed = true, key = "iron_key", interval = 600, stock = { { "coin", 15 }, { "healing_potion", 1 } }, holds = {},
         description = "Oak and iron, and big enough to sit on." }

listen { activity = "create", scope = "self", handler = "refill" }
listen { activity = "open", actor = "pc", handler = "on_open" }
listen { activity = "timer", scope = "self", handler = "refill" }

function refill(self, event)
  self.closed = true
  if #self.contents:find{ limit = 1 } > 0 then return end
  for _, one in ipairs(self.stock) do self.contents:create(one[1], nil, one[2]) end
end

function on_open(self, event)
  if self.key and not event.actor:find_one{ object = self.key } then
    event.actor:tell("It is locked.")
    event:cancel()
  else
    self:after(self.interval)
  end
end
