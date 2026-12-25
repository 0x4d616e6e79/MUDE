-- SPDX-License-Identifier: GPL-2.0-only
object { id = "the_rusty_anchor", name = "The Rusty Anchor", tags = { "region" },
         description = "Smoke, spilled beer and the smell of low tide." }

listen { activity = "enter", scope = "self", actor = "pc", handler = "on_enter" }

function on_enter(self, event)
  event.actor:tell("{gray}" .. self.description .. "{/}")
end
