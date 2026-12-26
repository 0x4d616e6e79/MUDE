-- SPDX-License-Identifier: GPL-2.0-only
command {}

local function deep(t) return deep({ t }) + 1 end

function cmd_spin(pc, args)
  pick({
    function() while true do end end,
    function() while true do pcall(deep, {}) end end,
    function() deep({}) end,
    function() while true do pcall(error, setmetatable({}, { __tostring = function() while true do end end })) end end,
    function() local s = ("a"):rep(1e6) while true do s:find(("a?"):rep(99) .. "b") end end,
    function() local t = {} for i = 1, 1e9 do t[i] = ("x"):rep(1000) .. i end end,
    function() table.sort(shuffle({ 1, 2, 3, 4, 5, 6, 7, 8, 9 }), function() while true do end end) end,
    function() error(("long "):rep(1e5)) end,
    function() error(pc) end,
    function() error(nil) end,
  })()
end
