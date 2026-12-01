local SceneManager = require "Engine.SceneManager"

local function vectorLength(vector)
	return math.sqrt(vector[1] * vector[1] + vector[2] * vector[2] + vector[3] * vector[3])
end

local Light = SceneManager.registerObjectClass("Light", nil, function(self, values)
	values = values or {}
	self.properties.color = self.properties.color or values.color or {1, 1, 1}
	self.properties.radiantIntensity = self.properties.radiantIntensity
		or values.radiantIntensity or 35
	self.properties.rayDirection = self.properties.rayDirection
		or values.rayDirection or {0, -1, 0}
	self.properties.rayDistance = self.properties.rayDistance
		or values.rayDistance or 100
	assert(type(self.properties.radiantIntensity) == "number"
		and self.properties.radiantIntensity >= 0
		and self.properties.radiantIntensity < math.huge,
		"Light radiantIntensity must be finite and non-negative")
	assert(type(self.properties.rayDistance) == "number"
		and self.properties.rayDistance > 0 and self.properties.rayDistance < math.huge,
		"Light rayDistance must be positive and finite")
	self:sleep()
end)

function Light:getRayEndpoint()
	local position = self.transform.position
	local direction = self.properties.rayDirection
	local length = vectorLength(direction)
	assert(length > 0, "Light rayDirection must be non-zero")
	local distance = self.properties.rayDistance
	return {
		position[1] + direction[1] / length * distance,
		position[2] + direction[2] / length * distance,
		position[3] + direction[3] / length * distance
	}
end

function Light:getRaySegment()
	return {
		origin = self.transform.position,
		endpoint = self:getRayEndpoint(),
		color = self.properties.color,
		radiantIntensity = self.properties.radiantIntensity
	}
end

return Light
