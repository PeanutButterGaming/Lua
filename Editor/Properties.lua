local ui = require "ui"
local SceneManager = require "Engine.SceneManager"
local Logger = require "Diagnostics.Logger"

local Properties = {}
Properties.__index = Properties

function Properties.new(config)
	return setmetatable({config = config}, Properties)
end

local function pathValue(object, path)
	if path == "name" then return object.name end
	if path == "enabled" then return object.enabled end

	local transformVector = path:match("^transform%.([%w_]+)$")
	if transformVector then return object.transform[transformVector] end

	local vectorPath, component = path:match("^(transform%.[%w_]+)%.([123])$")
	if vectorPath then
		local vector = object.transform[vectorPath:match("%.([%w_]+)$")]
		return vector and vector[tonumber(component)]
	end

	local propertyPath, propertyComponent = path:match("^(properties%.[%w_]+)%.([123])$")
	if propertyPath then
		local key = propertyPath:sub(#"properties." + 1)
		local vector = object.properties[key]
		return type(vector) == "table" and vector[tonumber(propertyComponent)] or nil
	end

	local propertyName = path:match("^properties%.([%w_]+)$")
	if propertyName then return object.properties[propertyName] end
end

local function setPathValue(object, path, value)
	if path == "name" then
		object.name = value
		return
	elseif path == "enabled" then
		object.enabled = value
		return
	end

	local transformVector = path:match("^transform%.([%w_]+)$")
	if transformVector then
		assert(type(object.transform[transformVector]) == "table",
			"Object has no transform vector " .. transformVector)
		object.transform[transformVector] = value
		return
	end

	local vectorPath, component = path:match("^(transform%.[%w_]+)%.([123])$")
	if vectorPath then
		local vector = object.transform[vectorPath:match("%.([%w_]+)$")]
		assert(type(vector) == "table", "Object has no " .. vectorPath .. " vector")
		vector[tonumber(component)] = value
		return
	end

	local propertyPath, propertyComponent = path:match("^(properties%.[%w_]+)%.([123])$")
	if propertyPath then
		local key = propertyPath:sub(#"properties." + 1)
		local vector = object.properties[key]
		assert(type(vector) == "table", "Object has no vector property " .. key)
		vector[tonumber(propertyComponent)] = value
		return
	end

	local propertyName = path:match("^properties%.([%w_]+)$")
	assert(propertyName, "Property path must name a public object property")
	object.properties[propertyName] = value
end

local function formatValue(value)
	if type(value) == "table" and type(value[1]) == "number" then
		return table.concat({tostring(value[1]), tostring(value[2]), tostring(value[3])}, ", ")
	elseif type(value) == "number" then
		return string.format("%.8g", value)
	end
	return tostring(value)
end

local function parseValue(text, current)
	if type(current) == "string" then return text end
	if type(current) == "boolean" then
		local value = text:lower()
		assert(value == "true" or value == "false", "Boolean values must be true or false")
		return value == "true"
	end
	if type(current) == "number" then
		local number = tonumber(text)
		assert(number and number == number and number ~= math.huge and number ~= -math.huge,
			"Enter a finite number")
		if current == math.floor(current) then
			assert(number == math.floor(number), "This property requires an integer")
		end
		return number
	end
	if type(current) == "table" and type(current[1]) == "number" then
		local x, y, z = text:match("^%s*([^,]+)%s*,%s*([^,]+)%s*,%s*([^,]+)%s*$")
		x, y, z = tonumber(x), tonumber(y), tonumber(z)
		assert(x and y and z, "Enter a vector as x, y, z")
		return {x, y, z}
	end
	error("Only strings, numbers, booleans and numeric vectors are editable")
end

local function describeSelection(selected)
	local lines = {}
	for _, object in ipairs(selected) do
		lines[#lines + 1] = object.name .. " [" .. object.className .. "] " .. object.id
		lines[#lines + 1] = "  name=" .. tostring(object.name)
		lines[#lines + 1] = "  enabled=" .. tostring(object.enabled)
		for _, vectorName in ipairs({"position", "rotation", "scale"}) do
			local vector = object.transform[vectorName]
			if vector then
				lines[#lines + 1] = "  transform." .. vectorName .. "=" .. formatValue(vector)
			end
		end
		local keys = {}
		for key in pairs(object.properties) do keys[#keys + 1] = key end
		table.sort(keys)
		for _, key in ipairs(keys) do
			local value = object.properties[key]
			if type(value) == "string" or type(value) == "number"
				or type(value) == "boolean"
				or (type(value) == "table" and type(value[1]) == "number") then
				lines[#lines + 1] = "  properties." .. key .. "=" .. formatValue(value)
			end
		end
	end
	return #selected > 0 and table.concat(lines, "\r\n") or "No objects selected."
end

function Properties:build(parent)
	local view = {}
	view.title = ui.Label(parent, "Object Properties", 8, 8, 240, 22)
	view.selection = ui.Edit(parent, "No objects selected.", 8, 34, 300, 180)
	view.selection.readonly = true
	view.selection.font = "Cascadia Mono"
	view.selection.fontsize = 9
	view.property = ui.Entry(parent, "properties.fieldOfView", 8, 222, 200, 26)
	view.value = ui.Entry(parent, "60", 8, 254, 200, 26)
	view.apply = ui.Button(parent, "Apply", 216, 254, 72, 26)
	view.decrement = ui.Button(parent, "-", 216, 222, 34, 26)
	view.increment = ui.Button(parent, "+", 254, 222, 34, 26)
	view.status = ui.Label(parent, "Select an object in the scene editor.", 8, 288, 300, 44)
	view.signature = nil

	function view.refresh()
		local selected = SceneManager.getSelectedObjects()
		view.selection.text = describeSelection(selected)
		view.signature = table.concat((function()
			local ids = {}
			for index, object in ipairs(selected) do ids[index] = object.id end
			return ids
		end)(), ",")
	end

	local function runEdit(callback)
		local ok, err = xpcall(callback, debug.traceback)
		if not ok then
			view.status.text = tostring(err)
			Logger.error("Property edit failed:\n" .. tostring(err))
		else
			view.status.text = "Updated selected object properties."
			view.refresh()
		end
	end

	function view.apply:onClick()
		runEdit(function()
			local selected = SceneManager.getSelectedObjects()
			assert(#selected > 0, "Select at least one scene object")
			local path = view.property.text
			local current = pathValue(selected[1], path)
			assert(current ~= nil, "Property not found: " .. path)
			local value = parseValue(view.value.text, current)
			for _, object in ipairs(selected) do
				local existing = pathValue(object, path)
				assert(type(existing) == type(current),
					"Selected objects must have matching property types")
				setPathValue(object, path, value)
			end
		end)
	end

	local function changeNumber(amount)
		runEdit(function()
			local selected = SceneManager.getSelectedObjects()
			assert(#selected > 0, "Select at least one scene object")
			local path = view.property.text
			local current = pathValue(selected[1], path)
			assert(type(current) == "number", "Increment controls require a numeric property")
			local step = current == math.floor(current) and 1 or 0.1
			local value = current + amount * step
			for _, object in ipairs(selected) do
				assert(type(pathValue(object, path)) == "number",
					"Selected objects must have matching numeric properties")
				setPathValue(object, path, value)
			end
			view.value.text = formatValue(value)
		end)
	end

	function view.decrement:onClick() changeNumber(-1) end
	function view.increment:onClick() changeNumber(1) end

	function view.resize()
		local width = math.max(1, parent.width - 16)
		local height = math.max(1, math.min(180, parent.height - 250))
		view.selection.width = width
		view.selection.height = height
		view.status.width = width
		view.status.y = 288
	end

	function view.update()
		local selected = SceneManager.getSelectedObjects()
		local ids = {}
		for index, object in ipairs(selected) do ids[index] = object.id end
		local signature = table.concat(ids, ",")
		if signature ~= view.signature then view.refresh() end
	end

	view.refresh()
	view.resize()
	return view
end

function Properties:update(view)
	view.update()
end

return Properties
