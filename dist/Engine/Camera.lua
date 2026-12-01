local SceneManager = require "Engine.SceneManager"

return SceneManager.registerObjectClass("Camera", SceneManager.Object, function(self, values)
	values = values or {}
	self.properties.fieldOfView = self.properties.fieldOfView or 60
	self.properties.screenNormal = self.properties.screenNormal or {0, 0, 1}
	self.properties.orientation = self.properties.orientation or "perspective"
end)
