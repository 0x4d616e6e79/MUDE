-- SPDX-License-Identifier: GPL-2.0-only
object { id = "the_docks", name = "The Docks", tags = { "region" },
         description = "Gulls quarrel over the black water." }

listen { activity = "enter", scope = "self", actor = "pc", handler = "on_enter" }

function on_enter(self, event)
  event.actor:tell("{gray}" .. self.description .. "{/}")
end
