return {
	id = "properties",
	title = "Properties",

	contentClass = require "Editor.Properties",

	placement = {
		dock = "right",
		width = 340,
		minWidth = 260,
		minHeight = 180
	},

	floating = {
		width = 420,
		height = 400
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
