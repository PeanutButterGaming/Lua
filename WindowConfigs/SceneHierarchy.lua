return {
	id = "sceneHierarchy",
	title = "Scene Hierarchy",
	contentClass = require "Editor.SceneHierarchy",
	placement = {
		dock = "left",
		width = 300,
		minWidth = 240,
		minHeight = 180
	},
	floating = {width = 380, height = 480},
	appearance = {
		background = 0x181A1E,
		titlebar = 0x30343A,
		text = 0xFFFFFF
	},
	buttons = {close = true, detach = true},
	behavior = {
		dockable = true,
		detachable = true,
		resizable = true,
		visible = false,
		closeToDock = true
	}
}
