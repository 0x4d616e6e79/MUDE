-- SPDX-License-Identifier: GPL-2.0-only
object { id = "healing_potion", name = "healing potion", tags = { "item" }, glyph = "!", color = "bright_red", price = 10,
         heals = 12, description = "It glows a little, and smells of cherries." }

listen { activity = "drink", actor = "pc", handler = "on_drink" }

function on_drink(self, event)
  local pc = event.actor
  pc:tell("{bright_red}Warmth runs through you.{/}")
  pc:add("hit_points", self.heals)
  for _, poison in ipairs(pc:find{ object = "poison" }) do poison:delete() end
  self:split(1):delete()
end
