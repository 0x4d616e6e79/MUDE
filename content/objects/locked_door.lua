-- SPDX-License-Identifier: GPL-2.0-only
object { id = "locked_door", name = "oak door", tags = { "door" }, glyph = "+",
         blocks_move = true, blocks_actions = true }

listen { activity = "move", handler = "on_move" }
listen { activity = "open", handler = "on_move" }

function on_move(self, event)
  event.actor:tell("The door is locked.")
  event:cancel()
end
