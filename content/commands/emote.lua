-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "me", ":" }, help = "Show what you do: emote smiles. or :smiles." }

local things = use("lib/things")

function cmd_emote(pc, args)
  if pc.is_muted then pc:tell("You cannot do that now.") return end
  if args.text == "" then pc:tell("Do what? For example: emote smiles.") return end
  local gap = args.text:find("^[',]") and "" or " "        -- :'s cat purrs
  things.aloud(pc.location, "{bright_cyan}" .. pc.name .. "{/}" .. gap .. args.text)
end
