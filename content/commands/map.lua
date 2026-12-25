-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Show the map, or turn it into words: map off, map on" }

function cmd_map(pc, args)
  if args.text == "off" or args.text == "on" then
    pc:set_screen{ map = args.text == "on" }
    pc:tell("The map is now " .. args.text .. ".")
  else
    pc:draw_map{ distance = 20 }
  end
end
