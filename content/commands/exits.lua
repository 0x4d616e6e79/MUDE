-- SPDX-License-Identifier: GPL-2.0-only
command { aliases = { "ways", "compass" }, help = "The ways out of here" }

function cmd_exits(pc, args)
  pc:compass()
end
