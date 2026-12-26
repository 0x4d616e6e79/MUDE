-- SPDX-License-Identifier: GPL-2.0-only
object { id = "the_cellar", name = "The Cellar", tags = { "region" },
         description = "It is cold down here, and something scratches behind the barrels." }

listen { activity = "enter", scope = "self", actor = "pc", handler = "on_enter" }

function on_enter(self, event)
  event.actor:tell("{gray}" .. self.description .. "{/}")
end
