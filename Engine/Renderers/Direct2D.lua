local ui = require "ui"

local Direct2D = {
	name = "LuaRT Direct2D Canvas",
	api = "direct2d",
	capabilities = {
		canvas2D = true,
		mesh3D = false
	}
}

function Direct2D.initialize()
	require "canvas"
end

function Direct2D.createCanvas(parent)
	return ui.Canvas(parent)
end

function Direct2D.drawGraph(canvas, settings)
	return require("Diagnostics.GraphRenderer").draw(canvas, settings)
end

return Direct2D
