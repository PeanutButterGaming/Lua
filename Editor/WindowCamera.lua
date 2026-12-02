local ui = require "ui"
local Graphics = require "Engine.Graphics"
local SceneManager = require "Engine.SceneManager"
local Logger = require "Diagnostics.Logger"
local WindowManager = require "Editor.WindowManager"
local Settings = require "Engine.Settings"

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

local function activeLight(scene)
	if not scene then return nil end
	local ids = {}
	for id in pairs(scene.objects) do
		ids[#ids + 1] = id
	end
	table.sort(ids)
	for _, id in ipairs(ids) do
		local object = scene.objects[id]
		if object.className == "Light" then
			return object
		end
	end
end

function WindowCamera:build(parent)
	local view = {parent = parent}
	local owner = self
	local renderer = Graphics.getRenderer()

	if renderer.createViewport then
		view.viewport = renderer.createViewport(parent)
		view.wireframe = Settings.get("realtimeRenderMode") == "wireframe"
		view.wireframeButton = ui.Button(parent,
			view.wireframe and "Wireframe: On" or "Wireframe: Off", 8, 8, 112, 28)
		view.selectionStatus = ui.Label(parent, "", 8, 40, 260, 22)
		view.selectionBox = {}
		for index = 1, 4 do
			view.selectionBox[index] = ui.Panel(parent, 0, 0, 1, 1)
			view.selectionBox[index].bgcolor = 0xFFE066
			view.selectionBox[index]:hide()
		end
		function view.wireframeButton:onClick()
			local mode = Settings.get("realtimeRenderMode") == "wireframe"
				and "solid" or "wireframe"
			Settings.set("realtimeRenderMode", mode)
			Settings.save()
			if _G.onRenderModeChanged then
				_G.onRenderModeChanged("realtimeRenderMode", mode)
			end
			for _, currentView in ipairs(owner.views) do
				currentView.wireframe = mode == "wireframe"
				currentView.wireframeButton.text = currentView.wireframe
					and "Wireframe: On" or "Wireframe: Off"
			end
		end
	else
		view.message = ui.Label(parent,
			"The configured renderer has no native 3D viewport.",
			12, 12, 420, 26)
	end

	view.resize = function()
		if view.viewport then
			view.viewport:resize(parent.width, parent.height)
			view.viewport:sendToBack()
			view.wireframeButton.x = math.max(8, parent.width - 128)
			view.selectionStatus.y = math.max(40, parent.height - 26)
		end
	end

	self.views[#self.views + 1] = view
	view.resize()
	return view
end

local function updateCameraFromInput(view, cameraObject, deltaTime)
	local mode = rawget(_G, "applicationMode")
	local navigationEnabled = mode == "edit" or mode == "realtime"
	local input = view.viewport:readInput(navigationEnabled)
	if not cameraObject or not navigationEnabled then return input end

	local transform = cameraObject.transform
	local position = transform.position
	local rotation = transform.rotation
	local yaw = math.rad(rotation[2] or 0)
	local pitch = math.rad(rotation[1] or 0)
	local forward = (input.forward and 1 or 0) - (input.backward and 1 or 0)
	local strafe = (input.right and 1 or 0) - (input.left and 1 or 0)
	local vertical = (input.up and 1 or 0) - (input.down and 1 or 0)
	local length = math.sqrt(forward * forward + strafe * strafe + vertical * vertical)
	if length > 0 then
		forward, strafe, vertical = forward / length, strafe / length, vertical / length
		local speed = input.fast and 15 or 5
		position[1] = position[1] + (math.sin(yaw) * math.cos(pitch) * forward
			+ math.cos(yaw) * strafe) * speed * deltaTime
		position[2] = position[2] + (math.sin(pitch) * forward + vertical) * speed * deltaTime
		position[3] = position[3] + (math.cos(yaw) * math.cos(pitch) * forward
			- math.sin(yaw) * strafe) * speed * deltaTime
	end
	if input.mouseX ~= 0 or input.mouseY ~= 0 then
		local sensitivity = Settings.get("cameraLookSensitivity")
		local yawDegrees = ((rotation[2] or 0) + input.mouseX * sensitivity + 180) % 360 - 180
		local pitchDegrees = (rotation[1] or 0) - input.mouseY * sensitivity
		rotation[2] = yawDegrees
		rotation[1] = math.max(-89, math.min(89, pitchDegrees))
	end
	return input
end

local function updateSelectionBox(view, left, top, right, bottom)
	local thickness = 2
	local x = math.min(left, right)
	local y = math.min(top, bottom)
	local width = math.max(1, math.abs(right - left))
	local height = math.max(1, math.abs(bottom - top))
	local rectangles = {
		{x, y, width, thickness}, {x, y + height - thickness, width, thickness},
		{x, y, thickness, height}, {x + width - thickness, y, thickness, height}
	}
	for index, rect in ipairs(rectangles) do
		local panel = view.selectionBox[index]
		panel.x, panel.y, panel.width, panel.height = rect[1], rect[2], rect[3], rect[4]
		panel:show()
	end
end

local function hideSelectionBox(view)
	for _, panel in ipairs(view.selectionBox) do panel:hide() end
end

local function updateVoxelSelection(view, world, camera, input, gridScale)
	if not input.leftDown then
		if not view.selectionStart then return end
		local start = view.selectionStart
		view.selectionStart = nil
		hideSelectionBox(view)
		local dx, dy = input.pointerX - start[1], input.pointerY - start[2]
		if dx * dx + dy * dy < 25 then return end
		local selected = view.viewport:selectScreenRect(world, camera,
			input.width, input.height, gridScale, start[1], start[2], input.pointerX, input.pointerY)
		_G.selectedVoxels = selected
		view.selectionStatus.text = tostring(#selected) .. " voxels selected"
		_G.onVoxelSelectionChanged = true
		return
	end
	if input.pointerY < 38 or (input.pointerY < 64 and input.pointerX > input.width - 140) then return end
	if not view.selectionStart then
		view.selectionStart = {input.pointerX, input.pointerY}
	end
	updateSelectionBox(view, view.selectionStart[1], view.selectionStart[2],
		input.pointerX, input.pointerY)
end

function WindowCamera:updateViews(views)
	local renderer = Graphics.getRenderer()
	if not renderer.createViewport then return end

	local scene = SceneManager.getActive()
	local cameraObject = activeCamera(scene)
	local camera = cameraState(cameraObject)
	local light = activeLight(scene)
	local lightRay = light and light:getRaySegment() or {
		origin = {3, 4, -3},
		endpoint = {0, 0, 0},
		color = {1, 1, 1},
		radiantIntensity = 35
	}
	local gridScale = rawget(_G, "globalVoxelGridScale") or 0.4
	local world = rawget(_G, "voxelWorld")
	local stage = rawget(_G, "diagStage") or function() end
	if not world then stage("camera: no voxelWorld yet") return end

	for _, view in ipairs(views) do
		if view.viewport then
			local now = sys.clock()
			local deltaTime = view.lastControlTime
				and math.min(math.max((now - view.lastControlTime) / 1000, 0), 0.1) or 0
			view.lastControlTime = now
			view.wireframe = Settings.get("realtimeRenderMode") == "wireframe"
			view.wireframeButton.text = view.wireframe
				and "Wireframe: On" or "Wireframe: Off"
			stage("camera: readInput")
			local input = updateCameraFromInput(view, cameraObject, deltaTime)
			stage("camera: selection")
			updateVoxelSelection(view, world, camera, input, gridScale)
			local selectedVoxels = rawget(_G, "selectedVoxels") or {}
			if not view.selectionStart then
				view.selectionStatus.text = #selectedVoxels .. " voxels selected; drag box to select"
			end
			stage("camera: viewport:update (native render)")
			local ok, fps, frameTimeMilliseconds = xpcall(function()
				return view.viewport:update(world, camera, lightRay, gridScale, view.wireframe)
			end, debug.traceback)
			stage("camera: render returned ok=" .. tostring(ok))
			if ok then view.viewport:sendToBack() end
			stage("camera: after sendToBack")
			if not ok then
				Logger.error("Viewport render failed:\n" .. tostring(fps))
			elseif view.windowInstance and Settings.get("showFrameStatistics") then
				local now = sys.clock()
				if not view.lastStatisticsUpdate or now - view.lastStatisticsUpdate >= 250 then
					WindowManager.setTitle(view.windowInstance.id, string.format(
						"%s | %.0f FPS | %.2f ms", view.windowInstance.config.title,
						fps, frameTimeMilliseconds))
					view.lastStatisticsUpdate = now
				end
			elseif view.windowInstance then
				WindowManager.setTitle(view.windowInstance.id, view.windowInstance.config.title)
			end
		end
	end
end

function WindowCamera:shutdown()
	for _, view in ipairs(self.views) do
		if view.viewport then
			view.viewport:destroy()
			view.viewport = nil
		end
	end
end

return WindowCamera
