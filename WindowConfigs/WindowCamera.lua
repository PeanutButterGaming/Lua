return {
	id = "windowCamera",
	title = "Viewport (WindowCamera)",

	contentClass = require "Editor.WindowCamera",

	placement = {
		dock = "all",
		minWidth = 240,
		minHeight = 180
	},

	floating = {
		width = 720,
		height = 480
	},

	appearance = {
		background = 0x101216,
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
