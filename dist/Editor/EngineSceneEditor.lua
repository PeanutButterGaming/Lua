local ui = require "ui"
local SceneManager = require "Engine.SceneManager"
local Logger = require "Diagnostics.Logger"

local EngineSceneEditor = {}
EngineSceneEditor.__index = EngineSceneEditor

function EngineSceneEditor.new(config)
	return setmetatable({config = config, views = {}}, EngineSceneEditor)
end

local function appendObject(lines, object, depth)

	lines[#lines + 1] = string.rep("  ", depth)
		.. object.id .. "  " .. object.name
		.. "  [" .. object.className .. "]"

	for _, child in ipairs(object.children) do
		appendObject(lines, child, depth + 1)
	end

end

function EngineSceneEditor:refresh(view)

	local scene = SceneManager.getActive()

	if not scene then
		view.tree.text = "No active scene."
		view.status.text = "Create or load a scene to begin."
		return
	end

	view.sceneName.text = scene.name

	local lines = {}
	appendObject(lines, scene.root, 0)
	view.tree.text = table.concat(lines, "\r\n")
	view.status.text = scene.name .. " - " .. tostring(#lines - 1) .. " objects"

end

function EngineSceneEditor:build(parent)

	local owner = self
	local view = {}

	view.title = ui.Label(parent, "Engine Scene Editor", 8, 6, 300, 22)
	view.sceneName = ui.Entry(parent, "Main Scene", 8, 34, 150, 26)
	view.newScene = ui.Button(parent, "New scene", 166, 34, 100, 26)

	view.className = ui.Entry(parent, "Object", 8, 66, 112, 26)
	view.objectName = ui.Entry(parent, "New Object", 128, 66, 150, 26)
	view.addObject = ui.Button(parent, "Add", 286, 66, 58, 26)

	view.objectId = ui.Entry(parent, "root", 8, 98, 150, 26)
	view.selectObject = ui.Button(parent, "Select IDs", 166, 98, 78, 26)
	view.removeObject = ui.Button(parent, "Remove", 252, 98, 82, 26)

	view.path = ui.Entry(parent, "scene.json", 8, 130, 180, 26)
	view.save = ui.Button(parent, "Save", 196, 130, 64, 26)
	view.load = ui.Button(parent, "Load", 268, 130, 64, 26)

	view.tree = ui.Edit(parent, "", 8, 164, 320, 220)
	view.tree.readonly = true
	view.tree.font = "Cascadia Mono"
	view.tree.fontsize = 10

	view.status = ui.Label(parent, "", 8, 0, 320, 22)

	local function runAction(action)

		local ok, result = xpcall(action, debug.traceback)

		if not ok then
			view.status.text = tostring(result)
			Logger.error("Scene editor action failed:\n" .. tostring(result))
		else
			owner:refresh(view)
		end

	end

	function view.newScene:onClick()
		runAction(function()
			SceneManager.create(view.sceneName.text)
			view.objectId.text = "root"
		end)
	end

	function view.addObject:onClick()
		runAction(function()
			local object = SceneManager.addObject(
				view.className.text,
				{name = view.objectName.text},
				view.objectId.text
			)
			view.objectId.text = object.id
			SceneManager.setSelectedObjects({object.id})
		end)
	end

	function view.selectObject:onClick()
		runAction(function()
			local ids = {}
			for id in view.objectId.text:gmatch("[^,%s]+") do
				ids[#ids + 1] = id
			end
			SceneManager.setSelectedObjects(ids)
		end)
	end

	function view.removeObject:onClick()
		runAction(function()
			assert(SceneManager.removeObject(view.objectId.text),
				"Select a non-root object ID to remove")
			view.objectId.text = "root"
		end)
	end

	function view.save:onClick()
		runAction(function()
			assert(view.path.text ~= "", "Enter a scene file path")
			SceneManager.save(nil, view.path.text)
		end)
	end

	function view.load:onClick()
		runAction(function()
			assert(view.path.text ~= "", "Enter a scene file path")
			local scene = SceneManager.load(view.path.text)
			view.sceneName.text = scene.name
			view.objectId.text = "root"
		end)
	end

	function view.resize()

		local width = math.max(1, parent.width)
		local height = math.max(1, parent.height)
		local right = math.max(1, width - 16)

		view.tree.width = right
		view.tree.height = math.max(1, height - 206)
		view.tree.y = 164
		view.status.x = 8
		view.status.y = math.max(164, height - 30)
		view.status.width = right

	end

	self.views[#self.views + 1] = view
	view.resize()
	self:refresh(view)

	return view

end

return EngineSceneEditor
