-- SPDX-License-Identifier: GPL-2.0-only
version = 1       -- of the characters it makes: see migrate() in BUILDING.md

function chargen(session)
  local race = session:menu("Choose your people:", { "Human", "Dwarf", "Elf" })
  local name = session:ask_name("What is your name? ")
  session:tell("Type {bold}help{/} to see what you can do.")
  return {
    name = name,
    start = { x = 100, y = 40, z = 0 },
    version = version,
    carries = {
      { "strength", { value = race == "Dwarf" and 16 or 12 } },
      { "perception", { value = race == "Elf" and 16 or 12 } },
      { "hit_points", { value = 20, max = 20 } },
      { "mortal" },
      { "recovery" },
      { "manny_sword" },
      { "coin", count = 12 },
    },
  }
end
