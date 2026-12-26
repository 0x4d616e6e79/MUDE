-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "kill", "hit" }, help = "Fight a creature: attack goblin" }

function cmd_attack(pc, args)
  local foe = pc.location:find_one{ tag = "creature", name = args.text }
  if not foe then pc:tell("You see no such creature here.") return end
  if not pc:act{ action = "attack", target = foe } then return end

  local weapon = pc:find_one{ tag = "weapon", wielded = true }
  local damage = random(1, weapon and weapon.damage or 2)
  local hp = foe.contents:find_one{ object = "hit_points" }
  pc:tell("You hit the " .. foe.name .. " for " .. damage .. ".")
  pc.location:tell(pc.name .. " hits the " .. foe.name .. ".", pc)
  if hp then hp.value = hp.value - damage end
end
