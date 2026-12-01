local GLBImporter = require "Engine.Voxel.GLBImporter"

local ModelLoader = {}
local formats = {
	glb = GLBImporter.voxelize
}

function ModelLoader.supportedExtensions()
	return {".glb"}
end

function ModelLoader.voxelize(world, path, voxelScale, onProgress)
	assert(type(path) == "string" and path ~= "", "Model path is required")
	local extension = path:match("%.([^%.\\/]+)$")
	assert(extension, "Model file must have an extension")
	local loader = formats[extension:lower()]
	assert(loader, "Unsupported model format: ." .. extension .. "; supported format: .glb")
	return loader(world, path, voxelScale, onProgress)
end

return ModelLoader
