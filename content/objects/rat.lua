-- SPDX-License-Identifier: GPL-2.0-only
-- It goes where it likes, and bites whom it meets.
object { id = "rat", name = "rat", tags = { "creature" }, glyph = "r", color = "#907060", damage = 2, bites = 40,
         carries = { { "hit_points", { value = 4, max = 4 } }, { "mortal" } } }

listen { activity = "create", scope = "self", handler = "rest" }
listen { activity = "timer", scope = "self", handler = "on_timer" }
listen { activity = "attack", actor = "pc", handler = "bite" }

function rest(self, event)
  self:after(random(4, 12))
end

function bite(self, event)
  local damage = random(1, self.damage)
  event.actor:tell("The rat bites you for {red}" .. damage .. "{/}.")
  event.actor:add("hit_points", -damage)
end

function on_timer(self, event)
  local prey = {}
  for _, who in ipairs(self.location:characters()) do
    if who.is_pc then prey[#prey + 1] = who end
  end
  if #prey > 0 and chance(self.bites) then
    bite(self, { actor = pick(prey) })
  elseif #prey == 0 then
    local ways = {}
    for _, dir in ipairs(self.location:exits()) do
      if dir ~= "up" and dir ~= "down" then ways[#ways + 1] = dir end      -- or the inn would be full of them
    end
    if #ways > 0 then self.contents:step(pick(ways)) end
  end
  rest(self)
end
