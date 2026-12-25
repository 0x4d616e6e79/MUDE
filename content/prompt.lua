-- SPDX-License-Identifier: GPL-2.0-only
function prompt(pc)
  local hp = pc:find_one{ object = "hit_points" }
  if not hp then return "> " end
  local color = hp.value * 3 < hp.max and "red" or hp.value * 3 < hp.max * 2 and "yellow" or "green"
  return "{" .. color .. "}" .. hp.value .. "{/}{gray}/" .. hp.max .. "{/} > "
end
