-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Leave the game" }

function cmd_quit(pc, args)
  pc:leave_game()
end
