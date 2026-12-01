local NativeD3D11 = require "RendererLibrary.NativeD3D11"

local World = {}
World.CHUNK_SIZE = 16
World.GLOBAL_GRID_SCALE = 0.4

function World.new()
	return NativeD3D11.createWorld()
end

return World

