local Class = {}
local registry = {}

local function initializeInstance(class, instance, ...)

	if class.__base then
		initializeInstance(class.__base, instance, ...)
	end

	if class.__initializer then
		class.__initializer(instance, ...)
	end

end

function Class.define(name, base, initializer)

	assert(type(name) == "string" and name ~= "", "Class name is required")
	assert(base == nil or type(base) == "table", "Base class must be a class")
	assert(registry[name] == nil, "Class is already registered: " .. name)

	local class = {
		__name = name,
		__base = base,
		__initializer = initializer
	}

	class.__index = class

	function class.new(...)
		local instance = setmetatable({}, class)
		initializeInstance(class, instance, ...)
		return instance
	end

	setmetatable(class, {
		__index = base,
		__call = function(self, ...)
			return self.new(...)
		end
	})

	registry[name] = class

	return class

end

function Class.get(name)
	return registry[name]
end

function Class.isInstance(instance, class)

	if instance == nil or type(class) ~= "table" then
		return false
	end

	local current = getmetatable(instance)

	while current do
		if current == class then
			return true
		end

		current = current.__base
	end

	return false

end

function Class.isSubclass(class, base)

	if type(class) ~= "table" or type(base) ~= "table" then
		return false
	end

	local current = class

	while current do
		if current == base then
			return true
		end

		current = current.__base
	end

	return false

end

function Class.getRegistry()
	return registry
end

return Class
