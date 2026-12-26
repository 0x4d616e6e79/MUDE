-- SPDX-License-Identifier: GPL-2.0-only
-- Answers every fact with more of them.
object { id = "echo", name = "echo", tags = { "item" }, glyph = "?" }

listen { activity = "noise", handler = "again" }
listen { activity = "create", handler = "again" }
listen { activity = "move", handler = "again" }

function again(self, event)
  self:emit("noise", random(0, 40), { text = ("e"):rep(random(0, 3000)) })
  if chance(20) then self.container:create("echo") end
  if chance(20) then self:move_to(pick(world.pcs()) or self.container) end
  if chance(20) then self:delete() self:emit("noise") end
end
