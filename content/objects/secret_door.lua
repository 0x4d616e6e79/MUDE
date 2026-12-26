-- SPDX-License-Identifier: GPL-2.0-only
object { id = "secret_door", name = "brick wall", tags = { "wall" }, glyph = "#", color = "#a05040",
         blocks_move = true, blocks_actions = true, difficulty = 12 }

listen { activity = "search", actor = "pc", handler = "on_search" }

function on_search(self, event)
  local skill = event.actor:find_one{ object = "perception" }
  if skill and skill.value >= self.difficulty then
    event.actor:tell("Part of the wall swings inward.")
    self:replace("open_doorway")
  end
end
