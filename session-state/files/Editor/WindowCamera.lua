local ui = require "ui"
local Graphics = require "Engine.Graphics"
local SceneManager = require "Engine.SceneManager"
local Logger = require "Diagnostics.Logger"

local WindowCamera = {}
WindowCamera.__index = WindowCamera

function WindowCamera.new(config)
	return setmetatable({config = config, views = {}}, WindowCamera)
end

local function activeCamera(scene)
	if not scene then return nil end
	local ids = {}
	for id in pairs(scene.objects) do
		ids[#ids + 1] = id
	end
	table.sort(ids)
	for _, id in ipairs(ids) do
		local object = scene.objects[id]
		if object.className == "Camera" then
			return object
		end
	end
end

local function cameraState(object)
	if not object then
		return {
			position = {0, 0, -12},
			rotation = {0, 0, 0},
			fieldOfView = 60
		}
	end

	local transform = object.transform
	return {
		position = transform.position,
		rotation = transform.rotation,
		fieldOfView = object.properties.fieldOfView or 60
	}
end

function WindowCamera:build(parent)
	local view = {parent = parent}
	local renderer = Graphics.getRenderer()

	if renderer.createViewport then
		view.viewport = renderer.createViewport(parent)
	else
		view.message = ui.Label(parent,
			"The configured renderer has no native 3D viewport.",
			12, 12, 420, 26)
	end

	view.resize = function()
		if view.viewport then
			view.viewport:resize(parent.width, parent.height)
		end
	end

	self.views[#self.views + 1] = view
	view.resize()
	return view
end

function WindowCamera:updateViews(views)
	local renderer = Graphics.getRenderer()
	if not renderer.createViewport then return end

	local scene = SceneManager.getActive()
	local camera = cameraState(activeCamera(scene))
	local world = rawget(_G, "voxelWorld")
	if not world then return end

	for _, view in ipairs(views) do
		if view.viewport then
			local ok, err = xpcall(function()
				view.viewport:update(world, camera)
			end, debug.traceback)
			if not ok then
				Logger.error("Viewport render failed:\n" .. tostring(err))
			end
		end
	end
end

return WindowCamera
