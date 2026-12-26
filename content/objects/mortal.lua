-- SPDX-License-Identifier: GPL-2.0-only
-- Carried by everything that can die.
object { id = "mortal", name = "mortality", tags = { "trait" } }

listen { activity = "death", scope = "here", handler = "on_death" }

function on_death(self, event)
  local who = self.container
  if who.is_pc then
    who:tell("{red}You have died.{reset}")
    who:set("hit_points", 1)
    for _, trouble in ipairs(who:find{ tag = "affliction" }) do trouble:delete() end
    who:move_to(world.location(100, 40, 0))
  else
    for _, item in ipairs(who:find{ tag = "item" }) do
      item:move_to(who.owner.container)
    end
    who.owner:delete()
  end
end
