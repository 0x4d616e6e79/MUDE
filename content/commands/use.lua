-- SPDX-License-Identifier: GPL-2.0-only
-- What a thing does is in the thing: it listens for the word that was typed.
command { aliases = { "eat", "drink", "quaff" }, help = "Eat or drink something: eat bread, drink potion" }

function cmd_use(pc, args)
  local item = pc:find_one{ tag = "item", match = args.text }
  if args.text == "" or not item then pc:tell("You have nothing like that.") return end
  local before = pc:count{}
  for _, how in ipairs(args.verb == "use" and { "eat", "drink" } or args.verb == "quaff" and { "drink" } or { args.verb }) do
    pc:act{ action = how, target = item }
    if pc:count{} ~= before then return end
  end
  pc:tell("You cannot " .. args.verb .. " " .. text.article(item.name) .. ".")
end
