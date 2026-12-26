-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "sc", "stats" }, help = "How you are doing" }

function cmd_score(pc, args)
  local hp = pc:find_one{ object = "hit_points" }
  if hp then pc:bar(hp.value, hp.max, { label = "Health", colors = { "red", "yellow", "green" } }) end
  local rows = {}
  for _, stat in ipairs(pc:find{ tag = "stat" }) do
    if stat.object ~= "hit_points" then rows[#rows + 1] = { stat.name, stat.value } end
  end
  pc:table(rows, { title = pc.name })
  for _, trouble in ipairs(pc:find{ tag = "affliction" }) do pc:tell("{green}You suffer from " .. trouble.name .. ".{/}") end
end
