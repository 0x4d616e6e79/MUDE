-- SPDX-License-Identifier: GPL-2.0-only
object { id = "bread", name = "loaf of bread", tags = { "item" }, glyph = "%", color = "#c08040", price = 2,
         heals = 4, description = "Dark, dense and still warm." }

listen { activity = "eat", actor = "pc", handler = "on_eat" }

function on_eat(self, event)
  event.actor:tell("You eat the bread. It keeps body and soul together.")
  event.actor:add("hit_points", self.heals)
  self:split(1):delete()
end
