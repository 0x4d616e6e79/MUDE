-- SPDX-License-Identifier: GPL-2.0-only
-- What stands in the harbor inn, laid over maps/harbor.lua: a space leaves alone
-- what is there. A map can change what it places: here a den of goblins becomes a
-- place where a new key lies some minutes after somebody took the old one.
map {
  origin = { x = 99, y = 39, z = 0 },
  region = "the_rusty_anchor",
  legend = {
    [">"] = { "plank_floor", "stairs" },
    ["I"] = { "plank_floor", "innkeeper" },
    ["k"] = { "plank_floor", { "goblin_spawner", { name = "rusty hook", spawns = "iron_key", cap = 1, interval = 300 } } },
  },
  rows = {
    "> I",
    "   ",
    "      k",
  },
}
