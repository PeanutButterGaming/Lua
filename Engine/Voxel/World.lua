local NativeD3D11 = require "RendererLibrary.NativeD3D11"

local World = {}
World.CHUNK_SIZE = 16

function World.new()
	return NativeD3D11.createWorld()
end

return World

