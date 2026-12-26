-- SPDX-License-Identifier: GPL-2.0-only
-- What people can see, and finding it by the words they type.

local function seen(r) return r.glyph ~= nil end

-- "a goblin, 3 daggers and Bob", or nil when there is nothing.
function names(place, except)
  local list = {}
  for _, who in ipairs(place.characters and place:characters() or {}) do
    if who.is_pc and who ~= except then list[#list + 1] = "{bright_cyan}" .. who.name .. "{/}" end
  end
  for _, thing in ipairs(place:find{ where = seen }) do
    list[#list + 1] = some(thing)
  end
  if #list > 0 then return text.list(list) end
end

-- "a dagger", or "3 daggers" for a stack.
function some(thing, n)
  n = n or thing.count
  return n > 1 and text.plural(n, thing.name) or text.article(thing.name)
end

-- The first thing here or carried whose name starts with these words.
function near(pc, words)
  local look = { match = words, where = seen }
  return pc.location:find_one(look) or pc:find_one(look)
end

-- The nearest one of these at most one step away.
function close(pc, what)
  local found = pc.location:find_one(what)
  for _, place in ipairs(world.locations_in_range(pc, 1)) do
    found = found or place:find_one(what)
  end
  return found
end

-- "3 coins", "all coins" and "dagger" as words and a number, if there is one.
function amount(words)
  local n, rest = words:match("^(%S+)%s+(.+)$")
  if n == "all" then return rest, math.maxinteger end
  n = n and math.tointeger(tonumber(n))
  if n and n > 0 then return rest, n end
  return words
end

-- As many of a stack as somebody means: "3 coins", all of them with "coins", one with "coin".
function part(item, words, n)
  local function last(name) return text.strip(name):lower():match("%S+$") end
  if not n then
    local many = last(text.plural(item.name))
    n = many ~= last(item.name) and last(words) == many and item.count or 1
  end
  return item:split(math.min(n, item.count))
end

-- "dagger from the chest" with the word "from": "dagger", "chest".
function halves(words, between)
  local first, second = words:match("^(.-)%s+" .. between .. "%s+(.+)$")
  if first then return first, (second:gsub("^the%s+", "")) end
end

-- An open box, bag or chest here or carried, or nil after saying why not.
function box(pc, words)
  local it = near(pc, words)
  if not it then pc:tell("You see nothing like that.") return end
  if not it:has_tag("container") then pc:tell("Nothing fits into " .. text.article(it.name) .. ".") return end
  if it.closed then pc:tell("The " .. it.name .. " is closed.") return end
  return it
end

-- Tells it to everybody who can hear it at this place, except one.
function aloud(place, words, except)
  for _, who in ipairs(world.pcs_in_range(place, 10)) do
    if who ~= except then who:tell(words) end
  end
end

-- Tells those who stand at the same place what somebody does.
function shown(pc, words)
  pc.location:tell("{bright_cyan}" .. pc.name .. "{/} " .. words, pc)
end

-- A step, and everybody at both ends of it sees it. False if something is in the way.
function step(pc, dir)
  local here = pc.location
  if not pc:step(dir) then return false end
  here:tell("{bright_cyan}" .. pc.name .. "{/} goes " .. dir .. ".", pc)
  shown(pc, "arrives.")
  return true
end

-- Whether there is a door next to somebody. If not, that is said.
function door(pc, dir)
  local place = pc.location:neighbor(dir)
  if place and place:find_one{ tag = "door" } then return true end
  pc:tell("There is no door that way.")
end

function look(pc)
  local here = pc.location
  pc:rule(here.region and here.region.name or "Somewhere")
  pc:draw_map()
  local list = names(here, pc)
  if list then pc:tell("You see " .. list .. " here.") end
end
