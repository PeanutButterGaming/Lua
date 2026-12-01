local ui = require "ui"
local SceneManager = require "Engine.SceneManager"
local Logger = require "Diagnostics.Logger"

local SceneHierarchy = {}
SceneHierarchy.__index = SceneHierarchy

function SceneHierarchy.new(config)
	return setmetatable({config = config, views = {}}, SceneHierarchy)
end

local function collectObjects(object, depth, rows)
	if object.id ~= "root" then
		rows[#rows + 1] = {
			id = object.id,
			text = string.rep("  ", depth - 1) .. object.name .. "  [" .. object.className .. "]"
		}
	end
	for _, child in ipairs(object.children) do
		collectObjects(child, depth + 1, rows)
	end
end

function SceneHierarchy:refresh(view)
	local scene = SceneManager.getActive()
	local rows = {}
	if scene then collectObjects(scene.root, 1, rows) end
	local selected = {}
	local selectedIds = {}
	for _, object in ipairs(SceneManager.getSelectedObjects()) do
		selected[object.id] = true
		selectedIds[#selectedIds + 1] = object.id
	end
	table.sort(selectedIds)
	local signatureParts = {scene and scene.name or "", table.concat(selectedIds, ","),
		tostring(#(rawget(_G, "selectedVoxels") or {}))}
	for _, row in ipairs(rows) do
		signatureParts[#signatureParts + 1] = row.id .. "=" .. row.text
	end
	local signature = table.concat(signatureParts, "|")
	if signature ~= view.signature then
		view.rows = rows
		view.list:clear()
		for _, row in ipairs(rows) do view.list:add(row.text) end
		view.signature = signature
	end
	for index, row in ipairs(view.rows) do
		if selected[row.id] then view.list.selected = view.list.items[index] end
	end
	view.status.text = string.format("%d scene objects | %d selected voxels",
		#rows, #((rawget(_G, "selectedVoxels") or {})))
end

function SceneHierarchy:build(parent)
	local owner = self
	local view = {rows = {}}
	view.list = ui.List(parent, {}, 8, 8, 340, 300)
	view.delete = ui.Button(parent, "Delete selected", 8, 316, 126, 28)
	view.deleteVoxels = ui.Button(parent, "Delete selected voxels", 142, 316, 170, 28)
	view.status = ui.Label(parent, "", 8, 350, 340, 30)

	function view.list:onSelect(item)
		local index = item and item.index
		local row = index and view.rows[index]
		if row then SceneManager.setSelectedObjects({row.id}) end
		owner:refresh(view)
	end

	local function runAction(action)
		local ok, err = xpcall(action, debug.traceback)
		if not ok then
			view.status.text = tostring(err)
			Logger.error("Scene hierarchy action failed:\n" .. tostring(err))
		else
			owner:refresh(view)
		end
	end

	function view.delete:onClick()
		runAction(function()
			local selected = SceneManager.getSelectedObjects()
			assert(#selected > 0, "Select one or more objects to delete")
			local deleteVoxelModel = false
			for index = #selected, 1, -1 do
				local object = selected[index]
				if object.className == "StaticVoxelModel" then deleteVoxelModel = true end
				assert(SceneManager.removeObject(object.id), "Could not remove scene object " .. object.id)
			end
			if deleteVoxelModel and rawget(_G, "voxelWorld") then
				_G.voxelWorld = require("Engine.Voxel.World").new()
			end
		end)
	end

	function view.deleteVoxels:onClick()
		runAction(function()
			local voxels = rawget(_G, "selectedVoxels") or {}
			assert(#voxels > 0, "Drag a selection box over voxels in the viewport first")
			local world = assert(rawget(_G, "voxelWorld"), "No voxel world is active")
			for _, voxel in ipairs(voxels) do world:setBlock(voxel.x, voxel.y, voxel.z, 0) end
			local pending = select(2, world:rebuildDirtyMeshes(1000000))
			while pending > 0 do pending = select(2, world:rebuildDirtyMeshes(1000000)) end
			_G.selectedVoxels = {}
		end)
	end

	function view.resize()
		local width = math.max(1, parent.width - 16)
		local height = math.max(1, parent.height - 56)
		view.list.width = width
		view.list.height = height
		view.delete.y = height + 16
		view.deleteVoxels.y = height + 16
		view.status.y = height + 50
		view.status.width = width
	end

	self.views[#self.views + 1] = view
	view.resize()
	self:refresh(view)
	return view
end

function SceneHierarchy:updateViews(views)
	for _, view in ipairs(views) do self:refresh(view) end
end

return SceneHierarchy
