-- SPDX-License-Identifier: GPL-2.0-only
-- In the hands of a creature it strikes back, and it may be poisoned.
object { id = "dagger", name = "rusty dagger", tags = { "item", "weapon" }, glyph = ")", color = "gray",
         damage = 4, poison_chance = 25, price = 6,
         description = "Something green has dried on the blade." }

listen { activity = "attack", actor = "pc", handler = "strike_back" }

function strike_back(self, event)
  local holder, foe = self.holder, event.actor
  if not holder or holder.is_pc or event.subject ~= holder.owner then return end
  local damage = random(1, self.damage)
  foe:tell("The " .. holder.name .. " stabs you for {red}" .. damage .. "{/}.")
  foe:add("hit_points", -damage)
  if chance(self.poison_chance) then
    foe:tell("{green}The wound burns.{/}")
    foe:create("poison")
  end
end
