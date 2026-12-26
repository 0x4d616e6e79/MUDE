-- SPDX-License-Identifier: GPL-2.0-only
-- Somebody to talk to and to trade with. No creature, so nobody can attack her.
object { id = "innkeeper", name = "innkeeper", tags = { "person", "merchant" }, glyph = "I", color = "bright_yellow",
         carries = {}, sells = { "bread", "healing_potion", "leather_bag" },
         description = "Broad, cheerful, and quicker with the broom than she looks.",
         answers = {
           { "hello", "Good day! Something to {bold}buy{/}? Or just {bold}say{/} what is on your mind." },
           { "goblin", "They come through the wall, I swear. {bold}Search{/} the east side, and mind their knives." },
           { "cellar", "Down the stairs in the corner. The rats are bad again." },
           { "rat", "Big as dogs, and they have my late husband's chest down there." },
           { "chest", "Locked. The goblins took the key." },
           { "key", "The goblins took it. Iron, and about so long." },
         } }

local things = use("lib/things")

listen { activity = "speech", scope = 5, actor = "pc", handler = "on_speech" }

function on_speech(self, event)
  local said = event.data:lower()
  for _, one in ipairs(self.answers) do
    if said:find(one[1], 1, true) then
      things.aloud(self.location, 'The innkeeper says, "' .. one[2] .. '"')
      return
    end
  end
end
