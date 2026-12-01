return {
	id = "engineSceneEditor",
	title = "Engine Scene Editor",

	contentClass = require "Editor.EngineSceneEditor",

	placement = {
		dock = "right",
		width = 360,
		minWidth = 280,
		minHeight = 180
	},

	floating = {
		width = 520,
		height = 560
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
