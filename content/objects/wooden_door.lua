-- SPDX-License-Identifier: GPL-2.0-only
-- Opens for anyone who walks into it, and falls shut by itself.
object { id = "wooden_door", name = "wooden door", tags = { "door" }, glyph = "+", color = "#c08040",
         blocks_move = true, blocks_actions = true, stays_open = 15 }

listen { activity = "move", handler = "on_move" }
listen { activity = "open", handler = "on_move" }
listen { activity = "close", handler = "on_close" }
listen { activity = "timer", scope = "self", handler = "on_timer" }

local function shut(self)
  if #self.container:characters() > 0 then return false end
  self:set{ blocks_move = true, blocks_actions = true, glyph = "+" }
  self:cancel_timer()
  return true
end

function on_move(self, event)
  if self.blocks_move then
    self:set{ blocks_move = false, blocks_actions = false, glyph = "'" }
    event.actor:tell("You push the door open.")
  end
  self:after(self.stays_open)
end

function on_close(self, event)
  if not self.blocks_move and shut(self) then
    event.actor:tell("You close the door.")
  else
    event.actor:tell("The door does not close.")
  end
end

function on_timer(self, event)
  if not shut(self) then self:after(self.stays_open) end
end
