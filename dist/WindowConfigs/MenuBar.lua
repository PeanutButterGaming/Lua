return {
	id = "menuBar",
	title = "Menu",
	contentClass = require "Editor.MenuBar",
	chrome = false,
	placement = {
		dock = "top",
		height = 38,
		minHeight = 38
	},
	floating = {width = 320, height = 80},
	appearance = {
		background = 0x22262B,
		titlebar = 0x30343A,
		text = 0xFFFFFF
	},
	buttons = {close = false, detach = false},
	behavior = {
		dockable = true,
		detachable = false,
		resizable = false,
		visible = false,
		closeToDock = true
	}
}
