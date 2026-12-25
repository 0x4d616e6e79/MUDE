-- SPDX-License-Identifier: GPL-2.0-only
map {
  origin = { x = 98, y = 38, z = 0 },
  region = "the_rusty_anchor",
  legend = {
    ["#"] = "brick_wall",
    ["S"] = "secret_door",
    ["."] = "plank_floor",
    ["+"] = { "plank_floor", "wooden_door" },
    ["g"] = { "plank_floor", "goblin_spawner" },
  },
  rows = {
    "#########",
    "#...#...#",
    "#...S.g.#",
    "#...#...#",
    "##+######",
  },
}
