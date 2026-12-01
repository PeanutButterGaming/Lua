local json = require "json"
local ObjectTypes = require "Engine.Object"
local Object = ObjectTypes.Base

local SceneManager = {}
local scenes = {}
local activeScene
local selectedObjects = {}

local Scene = {}
Scene.__index = Scene

local function indexObject(scene, object)

	assert(type(object.id) == "string" and object.id ~= "", "Scene object ID is required")
	assert(scene.objects[object.id] == nil, "Duplicate scene object ID: " .. object.id)

	scene.objects[object.id] = object

	local number = tonumber(object.id:match("^object%-(%d+)$"))

	if number then
		scene.nextObjectId = math.max(scene.nextObjectId, number + 1)
	end

	for _, child in ipairs(object.children) do
		indexObject(scene, child)
	end

end

function Scene.new(name)

	local scene = setmetatable({
		name = name or "Untitled Scene",
		objects = {},
		nextObjectId = 1,
		enabled = true,
		root = Object.new({id = "root", name = "Scene Root"})
	}, Scene)

	indexObject(scene, scene.root)

	return scene

end

function Scene:addObject(className, properties, parentId)

	local class = ObjectTypes.Class.get(className or "Object")

	assert(class and ObjectTypes.Class.isSubclass(class, Object),
		"Unknown scene object class: " .. tostring(className))

	properties = properties or {}

	local parent = self.objects[parentId or "root"]
	assert(parent, "Scene parent not found: " .. tostring(parentId))

	local id = properties.id or ("object-" .. self.nextObjectId)

	while self.objects[id] do
		self.nextObjectId = self.nextObjectId + 1
		id = "object-" .. self.nextObjectId
	end

	self.nextObjectId = math.max(
		self.nextObjectId,
		(tonumber(id:match("^object%-(%d+)$")) or 0) + 1
	)

	properties.id = id
	properties.name = properties.name or className or "Object"

	local object = class.new(properties)
	parent:addChild(object)
	self.objects[id] = object

	return object

end

function Scene:removeObject(id)

	local object = self.objects[id]

	if not object or object == self.root then
		return false
	end

	local removed = {}

	local function collectTree(current)
		removed[#removed + 1] = current

		for _, child in ipairs(current.children) do
			collectTree(child)
		end
	end

	collectTree(object)
	object.parent:removeChild(object)
	object:destroy()

	for _, current in ipairs(removed) do
		self.objects[current.id] = nil
	end

	for index = #selectedObjects, 1, -1 do
		if self.objects[selectedObjects[index].id] == nil then
			table.remove(selectedObjects, index)
		end
	end

	return true

end

function Scene:getObject(id)
	return self.objects[id]
end

function Scene:update(dt)

	if self.enabled then
		self.root:update(dt)
	end

end

function Scene:toTable()
	return {
		format = 1,
		name = self.name,
		enabled = self.enabled,
		root = self.root:toTable()
	}
end

local function rebuildScene(data)

	assert(type(data) == "table" and data.format == 1,
		"Unsupported or invalid scene format")
	assert(type(data.root) == "table", "Scene root object is missing")
	assert(data.root.id == "root", "Scene root ID must be 'root'")

	local scene = setmetatable({
		name = data.name or "Untitled Scene",
		objects = {},
		nextObjectId = 1,
		enabled = data.enabled ~= false,
		root = Object.fromTable(data.root)
	}, Scene)

	indexObject(scene, scene.root)

	return scene

end

function SceneManager.create(name)

	local scene = Scene.new(name)
	scenes[#scenes + 1] = scene
	activeScene = scene
	selectedObjects = {}

	return scene

end

function SceneManager.setActive(scene)

	assert(getmetatable(scene) == Scene, "Expected a Scene instance")
	activeScene = scene
	selectedObjects = {}

	return scene

end

function SceneManager.setSelectedObjects(ids)

	assert(type(ids) == "table", "Selected object IDs must be a table")
	assert(activeScene, "No active scene")

	local selected = {}
	local seen = {}

	for _, id in ipairs(ids) do
		assert(type(id) == "string" and id ~= "", "Selected object ID must be a string")
		local object = activeScene:getObject(id)
		assert(object, "Selected scene object not found: " .. id)

		if not seen[id] then
			selected[#selected + 1] = object
			seen[id] = true
		end
	end

	selectedObjects = selected
	return selectedObjects

end

function SceneManager.getSelectedObjects()
	return selectedObjects
end

function SceneManager.getActive()
	return activeScene
end

function SceneManager.getScenes()
	return scenes
end

function SceneManager.registerObjectClass(name, baseClass, initializer)

	baseClass = baseClass or Object
	assert(ObjectTypes.Class.isSubclass(baseClass, Object),
		"Scene object classes must derive from Engine.Object")

	return ObjectTypes.Class.define(name, baseClass, initializer)

end

function SceneManager.registerComponentClass(name, initializer)
	return ObjectTypes.Class.define(name, ObjectTypes.Component, initializer)
end

function SceneManager.addObject(className, properties, parentId)

	assert(activeScene, "No active scene")

	return activeScene:addObject(className, properties, parentId)

end

function SceneManager.removeObject(id)

	assert(activeScene, "No active scene")

	return activeScene:removeObject(id)

end

function SceneManager.update(dt)

	if activeScene then
		activeScene:update(dt)
	end

end

function SceneManager.save(scene, path)

	scene = scene or activeScene

	assert(scene and getmetatable(scene) == Scene, "No scene to save")
	assert(type(path) == "string" and path ~= "", "Scene path is required")

	local contents = json.encode(scene:toTable())
	local file, openError = io.open(path, "w")
	assert(file, "Could not open scene file for writing: " .. tostring(openError))

	local wrote, writeError = file:write(contents)
	if not wrote then
		file:close()
		error("Could not write scene file: " .. tostring(writeError))
	end

	local closed, closeError = file:close()
	assert(closed, "Could not close scene file: " .. tostring(closeError))

	return true

end

function SceneManager.load(path)

	assert(type(path) == "string" and path ~= "", "Scene path is required")

	local file, openError = io.open(path, "r")
	assert(file, "Could not open scene file: " .. tostring(openError))

	local contents = file:read("*a")
	file:close()

	local decoded, data = pcall(json.decode, contents)
	assert(decoded, "Could not decode scene file: " .. tostring(data))

	local scene = rebuildScene(data)
	scenes[#scenes + 1] = scene
	activeScene = scene
	selectedObjects = {}

	return scene

end

SceneManager.Scene = Scene
SceneManager.Object = Object
SceneManager.Component = ObjectTypes.Component
SceneManager.Class = ObjectTypes.Class

return SceneManager
