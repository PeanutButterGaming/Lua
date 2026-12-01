local Class = require "Engine.Class"

local Component = Class.define("Component", nil, function(self, properties)
	self.properties = properties or {}
	self.owner = nil
	self.enabled = true
end)

function Component:onAttach()
end

function Component:onDetach()
end

function Component:update(dt)
end

local Object = Class.define("Object", nil, function(self, properties)

	properties = properties or {}

	local reserved = {
		id = true,
		class = true,
		name = true,
		enabled = true,
		transform = true,
		properties = true,
		components = true,
		children = true,
		sleeping = true
	}
	local serializableProperties = {}

	for key, value in pairs(properties.properties or {}) do
		serializableProperties[key] = value
	end

	for key, value in pairs(properties) do
		if not reserved[key] then
			serializableProperties[key] = value
		end
	end

	self.id = properties.id
	self.name = properties.name or "Object"
	self.className = getmetatable(self).__name
	self.enabled = properties.enabled ~= false
	self.isSleeping = properties.sleeping == true
	self.transform = properties.transform or {
		position = {0, 0, 0},
		rotation = {0, 0, 0},
		scale = {1, 1, 1}
	}
	self.properties = serializableProperties
	self.components = {}
	self.children = {}
	self.parent = nil

	for _, componentData in ipairs(properties.components or {}) do
		self:addComponent(componentData.class, componentData.properties)
	end

end)

function Object:addChild(child)

	assert(Class.isInstance(child, Object), "Child must be an Object instance")
	assert(child ~= self, "An object cannot be its own child")
	assert(child.parent == nil, "Object already has a parent")

	local ancestor = self

	while ancestor do
		assert(ancestor ~= child, "Adding this child would create a cycle")
		ancestor = ancestor.parent
	end

	child.parent = self
	self.children[#self.children + 1] = child
	self:wake()

	return child

end

function Object:removeChild(child)

	for index, current in ipairs(self.children) do
		if current == child then
			table.remove(self.children, index)
			child.parent = nil
			return true
		end
	end

	return false

end

function Object:addComponent(classOrName, properties)

	local componentClass = classOrName

	if type(classOrName) == "string" then
		componentClass = Class.get(classOrName)
	end

	assert(componentClass and Class.isSubclass(componentClass, Component),
		"Component class must derive from Engine.Object.Component")

	local component = componentClass.new(properties)
	component.owner = self
	self.components[#self.components + 1] = component
	self:wake()
	component:onAttach()

	return component

end

function Object:removeComponent(component)

	for index, current in ipairs(self.components) do
		if current == component then
			table.remove(self.components, index)
			component:onDetach()
			component.owner = nil
			return true
		end
	end

	return false

end

function Object:getComponent(classOrName)

	local componentClass = classOrName

	if type(classOrName) == "string" then
		componentClass = Class.get(classOrName)
	end

	for _, component in ipairs(self.components) do
		if componentClass and Class.isInstance(component, componentClass) then
			return component
		end
	end

	return nil

end

function Object:sleep()
	self.isSleeping = true
	return true
end

function Object:wake()
	local current = self
	while current do
		current.isSleeping = false
		current = current.parent
	end
	return true
end

function Object:onDestroy()
end

function Object:destroy()

	while #self.children > 0 do
		self.children[#self.children]:destroy()
	end

	while #self.components > 0 do
		self:removeComponent(self.components[#self.components])
	end

	self:onDestroy()

	if self.parent then
		self.parent:removeChild(self)
	end

end

function Object:update(dt)

	if not self.enabled or self.isSleeping then
		return
	end

	for _, component in ipairs(self.components) do
		if component.enabled then
			component:update(dt)
		end
	end

	local index = 1

	while index <= #self.children do
		self.children[index]:update(dt)
		index = index + 1
	end

end

function Object:toTable()

	local components = {}

	for index, component in ipairs(self.components) do
		components[index] = {
			class = getmetatable(component).__name,
			properties = component.properties
		}
	end

	local children = {}

	for index, child in ipairs(self.children) do
		children[index] = child:toTable()
	end

	return {
		id = self.id,
		class = self.className,
		name = self.name,
		enabled = self.enabled,
		sleeping = self.isSleeping,
		transform = self.transform,
		properties = self.properties,
		components = components,
		children = children
	}

end

function Object.fromTable(data)

	assert(type(data) == "table", "Invalid object data")

	local objectClass = Class.get(data.class or "Object")

	assert(objectClass and Class.isSubclass(objectClass, Object),
		"Unknown or invalid scene object class: " .. tostring(data.class))

	local initializationData = {}

	for key, value in pairs(data.properties or {}) do
		initializationData[key] = value
	end

	for key, value in pairs(data) do
		initializationData[key] = value
	end

	local object = objectClass.new(initializationData)

	for _, childData in ipairs(data.children or {}) do
		object:addChild(Object.fromTable(childData))
	end

	return object

end

return {
	Base = Object,
	Component = Component,
	Class = Class
}
