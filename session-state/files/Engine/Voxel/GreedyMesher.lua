local GreedyMesher = {}

function GreedyMesher.build(world, chunk, lod)
	assert(type(world) == "userdata", "Voxel world must be owned by the native renderer")
	assert(type(chunk) == "table", "Voxel chunk coordinates are required")
	return world:getMeshStats(chunk.x, chunk.y, chunk.z, lod or 0)
end

return GreedyMesher

