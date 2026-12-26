-- SPDX-License-Identifier: GPL-2.0-only
-- One floor down. Only the end of the stairs lies below the inn, so that is the
-- only way between them.
map {
  origin = { x = 90, y = 32, z = -1 },
  region = "the_cellar",
  legend = {
    ["#"] = "brick_wall",
    ["."] = "cobblestones",
    ["<"] = { "cobblestones", { "stairs", { glyph = "<" } } },
    ["&"] = { "cobblestones", "sea_chest" },
    ["r"] = { "cobblestones", { "goblin_spawner", { name = "rat hole", spawns = "rat", cap = 3, interval = 90 } } },
  },
  rows = {
    "########## ",
    "#&..#....# ",
    "#...#..r.# ",
    "#........# ",
    "#...#....# ",
    "######.### ",
    "     #..## ",
    "     ##..<#",
    "      #####",
  },
}
