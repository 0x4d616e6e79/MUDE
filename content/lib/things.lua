-- SPDX-License-Identifier: GPL-2.0-only
-- What people can see, and finding it by the words they type.

-- "a goblin, 3 daggers and Bob", or nil when there is nothing.
function names(place, except)
  local list = {}
  for _, who in ipairs(place.characters and place:characters() or {}) do
    if who.is_pc and who ~= except then list[#list + 1] = "{bright_cyan}" .. who.name .. "{/}" end
  end
  for _, thing in ipairs(place:find{ where = function(r) return r.glyph ~= nil end }) do
    if thing.count > 1 then
      list[#list + 1] = thing.count .. " " .. text.plural(2, thing.name):gsub("^2 ", "")
    else
      list[#list + 1] = text.article(thing.name)
    end
  end
  if #list > 0 then return text.list(list) end
end

-- The first thing here or carried whose name starts with these words.
function near(pc, words)
  local look = { match = words, where = function(r) return r.glyph ~= nil end }
  return pc.location:find_one(look) or pc:find_one(look)
end

function look(pc)
  local here = pc.location
  pc:rule(here.region and here.region.name or "Somewhere")
  pc:draw_map()
  local list = names(here, pc)
  if list then pc:tell("You see " .. list .. " here.") end
end
