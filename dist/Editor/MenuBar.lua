local ui = require "ui"

local MenuBar = {}
MenuBar.__index = MenuBar

function MenuBar.new(config)
	return setmetatable({config = config}, MenuBar)
end

function MenuBar:build(parent)
	local view = {buttons = {}}
	local menus = {{"File", 58}, {"Edit", 58}, {"View", 58}, {"Engine", 70}}
	local x = 4
	for _, entry in ipairs(menus) do
		local label, width = entry[1], entry[2]
		local button = ui.Button(parent, label, x, 3, width, 28)
		button.onClick = function()
			local openMenu = rawget(_G, "openMainMenu")
			assert(type(openMenu) == "function", "Main menu has not finished initializing")
			openMenu(label)
		end
		view.buttons[#view.buttons + 1] = button
		x = x + width + 4
	end
	function view.resize()
		local currentX = 4
		for index, entry in ipairs(menus) do
			local button = view.buttons[index]
			button.x = currentX
			button.width = entry[2]
			currentX = currentX + entry[2] + 4
		end
	end
	return view
end

return MenuBar
