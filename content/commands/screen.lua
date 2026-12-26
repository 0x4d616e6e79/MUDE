-- SPDX-License-Identifier: GPL-2.0-only
command { help = "Colors, size and screen reader, if your client reports them wrongly" }

function cmd_screen(pc, args)
  local now = pc.screen
  pc:table({ { "Colors", now.colors }, { "Width", now.width }, { "Height", now.height },
             { "UTF-8", now.utf8 and "yes" or "no" }, { "Screen reader", now.reader and "yes" or "no" } })
  local what = pc:menu("Change what?", { "Colors", "Width", "Height", "UTF-8", "Screen reader", "As my client reports" }, { cancel = "Nothing" })
  if what == "Colors" then
    local _, n = pc:menu("How many colors?", { "None", "16", "256", "All of them" })
    pc:set_screen{ colors = ({ 0, 16, 256, 16777216 })[n] }
  elseif what == "Width" then
    pc:set_screen{ width = pc:ask_number("How many columns? ", { min = 40, max = 250, default = now.width }) }
  elseif what == "Height" then
    pc:set_screen{ height = pc:ask_number("How many lines? ", { min = 10, max = 250, default = now.height }) }
  elseif what == "UTF-8" then
    pc:set_screen{ utf8 = pc:confirm("Can you read this: \u{250c}\u{2500}\u{2510}?") }
  elseif what == "Screen reader" then
    pc:set_screen{ reader = pc:confirm("Do you use a screen reader?") }
  elseif what then
    pc:set_screen{ colors = "auto", width = "auto", height = "auto", utf8 = "auto", reader = "auto", map = "auto" }
  end
end
