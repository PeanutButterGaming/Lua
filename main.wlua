--! luart-extensions

import ui

local window = ui.Window("LuaRT Project", 400, 240)
local label = ui.Label(window, "LuaRT is ready.", 20, 30, 360, 30)

label.align = "center"
await window:showasync()
