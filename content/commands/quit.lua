command { help = "Leave the game" }

function cmd_quit(pc, args)
  pc:leave_game()
end
