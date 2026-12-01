return {
	id = "preferences",
	title = "Preferences",

	contentClass = require "Editor.Preferences",

	placement = {
		dock = "all",
		minWidth = 360,
		minHeight = 300
	},

	floating = {
		width = 560,
		height = 420
	},

	appearance = {
		background = 0x181A1E,
		titlebar = 0x30343A,
		text = 0xFFFFFF
	},

	buttons = {
		close = true,
		detach = true
	},

	behavior = {
		dockable = true,
		detachable = true,
		resizable = true,
		visible = false,
		closeToDock = true
	}
}
