local SceneManager = require "Engine.SceneManager"

return SceneManager.registerObjectClass("StaticVoxelModel", nil, function(self, values)
	values = values or {}
	self.properties.assetPath = assert(self.properties.assetPath or values.assetPath,
		"Static voxel model assetPath is required")
	self.properties.globalVoxelGridScale = self.properties.globalVoxelGridScale
		or values.globalVoxelGridScale or 0.4
	assert(type(self.properties.globalVoxelGridScale) == "number"
		and self.properties.globalVoxelGridScale > 0,
		"globalVoxelGridScale must be positive")
	self:sleep()
end)
