local Raycast = {}

function Raycast.cast(world, origin, direction, maxDistance)
	assert(type(world) == "userdata", "Voxel world must be owned by the native renderer")
	return world:castRay(origin, direction, maxDistance)
end

return Raycast

