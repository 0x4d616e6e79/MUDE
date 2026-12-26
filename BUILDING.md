# Building a world

This guide takes you from an empty field to a small mill with a door, a gate, people to talk
to, a task, a ferry and new commands. It ends with what matters when the world gets large.
Every example in it runs as part of the tests, so all of them work just as they are.

[DESIGN.md](DESIGN.md) is the reference: section 7 has the whole script API, section 9 the
maps, section 12 the admin commands. The game in `content/` shows most of it at work.

## The five ideas

1. **The world is a grid of locations.** Each has a position: `x` grows to the east, `y` to
   the south, `z` upwards. What you stand on is its *terrain*. The quarter or the forest it
   belongs to is its *region*.
2. **Everything is an object**, described by one file: a sword, a wall, a goblin, but also
   strength, poison and a region.
3. **The world is full of copies.** A thousand swords share one object. A copy only stores
   how it differs from it.
4. **There are two kinds of container: characters and locations.** Both hold objects. A
   character holds what it carries, its stats and what ails it. A location holds what lies
   and stands there. The inside of a chest is a location too, just not one on the map.
5. **Objects listen.** A command says what somebody attempts, everything it reaches is
   asked, and may refuse or do something about it. So a new door, trap or person is a new
   file, and no command needs to know about it.

## Where things are

| Path in `content/` | Holds |
| --- | --- |
| `objects/*.lua` | One object each. The file has the name of the object |
| `commands/*.lua` | One command each |
| `maps/*.lua` | Maps: which terrain is where, and what stands on it |
| `lib/*.lua` | Functions that several files use |
| `chargen.lua`, `prompt.lua` | How a new character is made; the line before the cursor |

Folders inside of these are only for order. This guide puts everything into folders called
`mill`, so you can delete it again at once. A script anywhere else in `content/` is a mistake
that the server tells you about, because nothing would load it.

## The way you work

Change files while the server runs. Then, in the game, as an admin:

| Command | Does |
| --- | --- |
| `@script reload all` | Loads the files. If anything is wrong, it says so, and the old version goes on |
| `@map check mill` | Shows what importing a map would change |
| `@map import mill` | Puts it into the world |
| `@script errors` | What went wrong while playing, with file and line |
| `@goto 202 44 0` | Takes you there |

`mud --check-content` does the same from outside, without touching a world: it loads every
script and tries every map. Run it before you give files to a server that people play on.

A first admin is made with `mud --make-admin <name>` while the server is stopped.

## A place

A meadow is terrain, and so is a wall. What blocks the way says so:

```lua
-- content/objects/mill/meadow.lua
object { id = "meadow", name = "meadow", tags = { "floor" }, glyph = ".", color = "green" }
```

```lua
-- content/objects/mill/iron_gate.lua
object { id = "iron_gate", name = "iron gate", tags = { "gate" }, glyph = "=", color = "gray",
         blocks_move = true, description = "Bars as thick as an arm. There is no lock on this side." }
```

`blocks_move` stops people. `blocks_actions` stops what they see and say: a wall has both, and
this gate only the first, so you can look through it. A region has a name, which `look` shows:

```lua
-- content/objects/mill/the_mill.lua
object { id = "the_mill", name = "The Old Mill", tags = { "region" } }

listen { activity = "enter", scope = "self", actor = "pc", handler = "on_enter" }

function on_enter(self, event)
  event.actor:tell("{gray}A wheel turns slowly, and something in it knocks.{/}")
end
```

Now the map. Each symbol of the legend is a terrain, or a list of a terrain and what stands
on it:

```lua
-- content/maps/mill/mill.lua
map {
  origin = { x = 200, y = 40, z = 0 },
  region = "the_mill",
  legend = {
    ["."] = "meadow",
    ["~"] = "water",
    ["#"] = "brick_wall",
    ["_"] = "plank_floor",
    ["+"] = { "plank_floor", "wooden_door" },
    ["="] = { "plank_floor", "iron_gate" },
    ["!"] = { "plank_floor", "lever" },
    ["m"] = { "plank_floor", "miller" },
    ["f"] = { "plank_floor", { "flour", count = 6 } },
    ["&"] = { "plank_floor", { "sea_chest", { name = "flour bin", key = false, stock = { { "flour", 4 } } } } },
  },
  rows = {
    "~~########",
    "~~#_m_#f&#",
    "~~#___=__#",
    "~~#!__#ff#",
    "..##+#####",
    "~~........",
    "~~........",
  },
}
```

The first character of the first row is at `origin`. A space would leave alone what is there.
The flour bin is the chest from the inn with other values: `{ "sea_chest", { ... } }` makes a
copy that differs, and there is no need for a second file.

Water, walls and doors come with the game. The lever, the miller and the flour are next.

## A thing

```lua
-- content/objects/mill/flour.lua
object { id = "flour", name = "sack of flour", tags = { "item" }, glyph = "o", color = "white", price = 4,
         description = "Fine and white, and it gets everywhere." }
```

`id`, `tags`, `name`, `glyph` and `color` are what the core and the commands look at. The tag
`item` makes it something to take. All other names, such as `price`, are yours: scripts read
them as `flour.price`. Equal copies form a stack, so six sacks need no more room than one.

## Something that reacts

A lever that opens the gate for a while. Somebody has to pull it, which is a new command:

```lua
-- content/commands/mill/pull.lua
command { help = "Pull something: pull lever" }

local things = use("lib/things")

function cmd_pull(pc, args)
  local it = args.text ~= "" and things.near(pc, args.text)
  if not it then pc:tell("You see nothing like that.") return end
  if pc:act{ action = "pull", target = it } and not it:has_tag("lever") then
    pc:tell("Nothing happens.")
  end
end
```

`act` asks the lever, and everything else that is concerned, whether that is fine. The lever
does the rest:

```lua
-- content/objects/mill/lever.lua
object { id = "lever", name = "wooden lever", tags = { "lever" }, glyph = "|", color = "#c08040",
         east = 3, south = -1, opens = "iron_gate", interval = 20,
         description = "Worn smooth by many hands." }

listen { activity = "pull", handler = "on_pull" }
listen { activity = "timer", scope = "self", handler = "on_timer" }

local function gate(self)
  local here = self.location
  return world.location(here.x + self.east, here.y + self.south, here.z):find_one{ object = self.opens }
end

function on_pull(self, event)
  local it = gate(self)
  if not it then event:cancel() return end
  it:set{ blocks_move = false, glyph = "'" }
  event.actor:tell("Chains rattle, and the " .. it.name .. " rises.")
  self:after(self.interval)
end

function on_timer(self, event)
  local it = gate(self)
  if not it then return end
  if #it.location:characters() > 0 then self:after(1) return end
  it:set{ blocks_move = true, glyph = "=" }
  it.location:emit("gate_falls", 5)
end
```

- `listen` says what it wants to hear. `scope = "self"` means only about itself.
- `it:set{ }` changes this one gate. All other gates in the world stay as they are.
- `self:after(20)` is an alarm clock. Each copy has one, and it survives a restart.
- `event:cancel()` refuses what was attempted. `emit` tells others that something happened;
  an object with `listen { activity = "gate_falls" }` would hear it.

## Somebody

A person is an object with `carries`: that gives it a character container, with stats and
things of its own. This one has something for you to do:

```lua
-- content/objects/mill/miller.lua
object { id = "miller", name = "miller", tags = { "person" }, glyph = "M", color = "white", carries = {},
         wants = 3, reward = 20, description = "White from head to toe. He holds his back." }

listen { activity = "speech", scope = 5, actor = "pc", handler = "on_speech" }
listen { activity = "offer", scope = "self", actor = "pc", handler = "on_offer" }

local things = use("lib/things")

local function says(self, words)
  things.aloud(self.location, 'The miller says, "' .. words .. '"')
end

function on_speech(self, event)
  local pc = event.actor
  if pc:find_one{ object = "miller_task" } then
    says(self, "Three sacks, remember? Behind the gate.")
  else
    says(self, "My back! Bring me {bold}three sacks of flour{/} from behind the gate. The lever is over there.")
    pc:create("miller_task", { left = self.wants })
  end
end

function on_offer(self, event)
  local pc, thing = event.actor, event.data
  local task = pc:find_one{ object = "miller_task" }
  if thing.object ~= "flour" or not task then return end
  task.left = task.left - thing.count
  thing:delete()
  if task.left > 0 then
    says(self, "Thank you! " .. task.left .. " more.")
  else
    says(self, "You are a treasure. Here, take this.")
    pc:create("coin", nil, self.reward)
    task:delete()
  end
end
```

What a character remembers is an object in it, like everything else. This one has no `glyph`,
so nobody sees it, but it is saved with the character:

```lua
-- content/objects/mill/miller_task.lua
object { id = "miller_task", name = "the miller's task", tags = { "task" }, left = 3 }
```

Load all of it, make the map, and go there. Lines after `>` are typed:

```text
> @script reload all
The new version is running
> @map import mill
> yes
> @goto 203 42 0
A wheel turns slowly
> look
The Old Mill
> say hello
The miller says, "My back!
> south
You see a wooden lever here.
> pull lever
Chains rattle, and the iron gate rises.
> northeast
> east
> east
> southeast
You see 6 sacks of flour here.
> get 3 flour
You take 3 sacks of flour.
> northwest
> west
> give 2 flour to miller
Thank you! 1 more.
> give sword to miller
The miller does not want that.
> give flour to miller
You are a treasure.
> inventory
silver coin
```

## A creature

The rat in `content/objects/rat.lua` walks about by itself and bites. The goblin carries a
dagger, and it is the dagger that strikes back, whoever holds it. Both carry `hit_points` and
`mortal`, which is all it takes to be able to die.

A *spawner* sees to it that there are always some of them. `goblin_spawner` makes anything, as
the map of the cellar shows:

```text
{ "goblin_spawner", { name = "rat hole", spawns = "rat", cap = 3, interval = 90 } }
```

## A command that takes its time

A script can ask, and it can wait. Each time it does, others go on playing:

```lua
-- content/commands/mill/fish.lua
command { help = "Fish, if there is water beside you" }

local function water(pc)
  for _, place in ipairs(world.locations_in_range(pc, 1)) do
    if place.terrain and place.terrain:has_tag("water") then return true end
  end
end

function cmd_fish(pc, args)
  if not water(pc) then pc:tell("There is no water beside you.") return end
  local here = pc.location
  local function moved() return pc.location ~= here end
  if not pc:progress("Fishing", 3, { color = "blue", stop = moved }) then
    pc:tell("You pack up.")
  elseif chance(100) then
    pc:create("fish")
    pc:tell("You catch {bold}a fish{/}!")
  else
    pc:tell("Nothing bites.")
  end
end
```

```lua
-- content/objects/mill/fish.lua
object { id = "fish", name = "silver fish", tags = { "item" }, glyph = "f", color = "bright_blue", price = 3, heals = 3 }

listen { activity = "eat", actor = "pc", handler = "on_eat" }

function on_eat(self, event)
  event.actor:tell("You eat it raw. Well.")
  event.actor:add("hit_points", self.heals)
  self:split(1):delete()
end
```

```text
> @script reload all
The new version is running
> fish
There is no water beside you.
> @goto 201 44 0
> fish
You catch a fish!
> eat fish
You eat it raw. Well.
```

After a wait, look again at what may have changed meanwhile: the player may stand somewhere
else, and a thing may be gone. `pc:ask`, `pc:confirm`, `pc:menu` and `wait(seconds)` are
other ways to wait.

## A conversation

`say` needs the right words. A menu shows what there is to say. The command only tells the
other one that somebody wants to talk:

```lua
-- content/commands/mill/greet.lua
command { help = "Talk to somebody: greet angler" }

local things = use("lib/things")

function cmd_greet(pc, args)
  local who = args.text ~= "" and things.close(pc, { tag = "person", match = args.text })
  if not who then pc:tell("There is nobody like that here.") return end
  pc:tell("You greet the " .. who.name .. ".")
  pc:act{ action = "greet", target = who }
end
```

```lua
-- content/objects/mill/angler.lua
object { id = "angler", name = "angler", tags = { "person" }, glyph = "A", color = "bright_green", carries = {},
         description = "She watches the water and nothing else." }

listen { activity = "greet", scope = "self", actor = "pc", handler = "on_greet" }

local function talk(pc)
  while true do
    local _, n = pc:menu("The angler nods.", { "Do they bite?", "Who else comes here?", "Goodbye." })
    if n == 1 then
      pc:tell('"Beside the water, they do. Just {bold}fish{/}."')
    elseif n == 2 then
      local list = {}
      for name, times in pairs(world.data.angler_met) do list[#list + 1] = { name, times } end
      table.sort(list, function(a, b) return a[2] > b[2] end)
      pc:table(list, { headers = { "Name", "Visits" } })
    else
      pc:tell('"Mind the ferry."')
      return
    end
  end
end

function on_greet(self, event)
  local pc = event.actor
  local met = world.data.angler_met or {}
  met[pc.name] = (met[pc.name] or 0) + 1
  world.data.angler_met = met
  start(talk, pc)
end
```

- `menu` returns the text that was chosen, and its number. Without an answer both are nil.
- A listener cannot wait, because the command that it hears is still going on. `start` lets a
  function go on by itself, and that one can.
- `world.data` belongs to the whole world and is stored with it. What you read from it is a
  copy, so write it back after a change.

## Something that moves

A ferry takes everybody who stands on it to the other side:

```lua
-- content/objects/mill/ferry.lua
object { id = "ferry", name = "ferry", tags = { "ferry" }, glyph = "=", color = "yellow", step = 5, interval = 10,
         description = "A raft on a rope. It goes to and fro." }

listen { activity = "create", scope = "self", handler = "on_create" }
listen { activity = "timer", scope = "self", handler = "on_timer" }

function on_create(self) self:after(self.interval) end

function on_timer(self)
  local here = self.location
  local there = world.location(here.x + self.step, here.y, here.z)
  here:tell("{cyan}The ferry casts off.{/}")
  self:move_to(there)
  self.step = -self.step
  for _, who in ipairs(here:characters()) do
    who:move_to(there)
    if who.is_pc then who:run("look") end
  end
  there:tell("{cyan}The ferry lands.{/}")
  self:after(self.interval)
end
```

It starts on the other bank of the river, which is a map of its own:

```lua
-- content/maps/mill/bank.lua
map {
  origin = { x = 195, y = 44, z = 0 },
  region = "the_mill",
  legend = {
    ["."] = "meadow",
    ["~"] = "water",
    ["A"] = { "meadow", "angler" },
    ["="] = { "meadow", "ferry" },
  },
  rows = {
    "A..~~",
    "..=~~",
    "...~~",
  },
}
```

```text
> @script reload all
The new version is running
> @map import bank
> yes
> @goto 196 45 0
> greet angler
You greet the angler.
The angler nods.
> 2
Visits
> 3
"Mind the ferry."
> east
The ferry casts off.
The ferry lands.
> look
The Old Mill
```

## What players see

Scripts write colors and styles as `{red}`, `{bold white on_blue}` or `{#ff8800}`, and `{/}`
goes back. The server turns that into what each player's terminal can do. There are boxes,
tables, bars, charts, grids, maps, minimaps and panels; section 7.4 of the reference lists all
of them. None needs to know how wide a screen is, and each also has words for those who have
their screen read aloud.

```lua
-- content/commands/mill/almanac.lua
command { help = "What there is to know today" }

function cmd_almanac(pc, args)
  local hp = pc:find_one{ object = "hit_points" }
  pc:panels{
    { pc.text.bars{ { "Health", hp and hp.value or 0, hp and hp.max or 1, color = "red" },
                    { "Coins", pc:count{ object = "coin" }, 50, color = "gold" } }, title = pc.name },
    { pc.text.minimap{ distance = 5 }, title = "Around you" },
    { pc.text.tree{ "The Old Mill", { "The miller", "wants flour" }, "The river" }, title = "Places" },
  }
end
```

## Stats

A stat is an object with a `value`, and perhaps a `max`. To give everybody mana, write the
object, let `chargen.lua` put it into new characters, and let `migrate` give it to those who
are there already. It runs when they enter the game the next time, once for each version:

```lua
-- content/objects/mill/mana.lua
object { id = "mana", name = "mana", tags = { "stat" }, value = 5, max = 5 }
```

```lua
-- content/lib/mill/newer.lua
-- In chargen.lua: version = 2 instead of the 1 at the top, and
--   function migrate(char, from_version) use("lib/mill/newer").give(char) end
function give(char)
  if not char:find_one{ object = "mana" } then char:create("mana") end
end
```

`pc:get("mana")` reads it, `pc:add("mana", -1)` uses some of it, and never goes above `max`.

## Things to know

- **A command happens completely or not at all.** When a script fails halfway, everything it
  did is taken back, the player reads a short excuse, and `@script errors` has the details.
- **Scripts have limits**: a tenth of a second for a command, and less for a listener. What
  takes longer uses `wait` between its parts.
- **Places far from everybody sleep.** They are not in memory, and their timers wait. What
  has to go by the clock should ask `world.time()` instead of counting along.
- **A map lays out a place once.** Importing it again changes terrain and region, and places
  what is new in it, but nothing it has placed before. What somebody took does not come back;
  that is what a spawner is for.
- **Do not keep things in Lua variables.** They are gone after the next reload. Store them in
  an object: in a character, in a place, or in `world.data` for the whole world.
- **Going up and down** needs a floor right above or below, nothing else. In the inn only one
  location lies above the cellar, and that is where the stairs are.

## A large world

There is no limit you will meet: the grid has 16 million locations in each direction, and
only the parts near players are in memory.

- **Use folders** by region: `objects/forest/`, `maps/forest/`. A name can exist only once in
  the whole game, in whatever folder, so `forest_wolf` is better than `wolf2`.
- **Use many maps.** One file can have up to 300,000 locations, about 550 by 550. Pieces of
  100 by 100 are easier to edit and quicker to check. A file may hold several, such as the
  floors of a tower.
- **Let programs write them.** A map file is only text, so a script of your own can turn a
  picture or a noise function into rows.
- **Import all of them at once** with `@map import all`. People can play on meanwhile, and a
  map with a mistake does not stop the others. A server with an empty database does this by
  itself when it starts.
- **Spawners instead of creatures**, because a creature that was placed once and killed is
  gone for good.

A world of 14 million locations in 702 maps, with 2,000 objects, starts for the first time in
8 seconds and stays within the 256 MB that `world.memory_mb` allows by default. Raise it when
many players are far apart: each needs the land around them in memory.
`@stats memory` shows how much is used, `@stats time` and `@stats scripts` what costs time.
