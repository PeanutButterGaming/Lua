local ui = require "ui"
local Settings = require "Engine.Settings"
local Logger = require "Diagnostics.Logger"

local Preferences = {}
Preferences.__index = Preferences

local sections = {
	render = {
		title = "Render settings",
		keys = {"targetFrameRate", "cameraLookSensitivity", "meshRebuildChunksPerFrame", "showFrameStatistics",
			"antiAliasing", "realtimeRenderMode", "bakedRenderMode"},
		description = "FPS cap (targetFrameRate, 1-240), camera-look speed, viewport frame-budget and anti-aliasing (antiAliasing) settings."
	},
	project = {
		title = "Project settings",
		keys = {"projectName", "voxelModelPath", "globalVoxelGridScale"},
		description = "Project identity, model path, and metres per voxel. Load model supports GLB triangle meshes; voxel size controls triangle-to-grid conversion."
	},
	quantum = {
		title = "Quantum options",
		keys = {"quantumDetectorModel", "detectionEfficiency", "spectralSensitivity"},
		description = "Detector configuration for supported ideal coherent-state calculations."
	},
	realtimePhysics = {
		title = "RealTimeRender Physical Calculation Resolution",
		keys = {"realtimeLightingEnabled", "realtimeLightingMode",
			"realtimeDynamicResolution", "realtimeMinimumSamplesPerPixel",
			"realtimeMaximumSamplesPerPixel", "realtimeBaseSpacing",
			"realtimeCameraDistanceInfluence", "realtimeImportanceInfluence",
			"realtimeCurvatureInfluence", "realtimeAdaptiveSamplingStrength",
			"realtimeSpectralSamples", "realtimeThinFilmThicknessNm",
			"realtimeThinFilmIndex", "realtimeVolumetricStepSize",
			"realtimeGeodesicStepSize", "realtimeNumericalErrorTolerance",
			"realtimeTemporalAccumulation", "realtimeOpticalCacheMB",
			"realtimeGpuMemoryBudgetMB", "realtimeOpticalLodBias",
			"realtimeSpacetimeMassSolarMasses", "realtimeSpacetimeX",
			"realtimeSpacetimeY", "realtimeSpacetimeZ", "realtimeExposure",
			"realtimeLightingDebugView", "realtimeSpatialMode",
			"realtimeSpatialResolution", "realtimeSamplesPerVolume",
			"realtimeSamplesPerPixel", "realtimeSecondaryRayBudget",
			"realtimeMaximumCalculationDensity", "realtimeInterpolationMode",
			"realtimeCalculationUpdateRate", "realtimeMemoryBudgetMB"},
		description = "Realtime DPLR and GPU ray-tracing configuration: mode (automatic/manual/hybrid), samples, spectral samples, optical LOD, cache budget and debug view (0 shaded, 1 density, 2 LOD, 3 curvature, 4 variance, 5 GPU cost, 6 residency)."
	},
	bakedPhysics = {
		title = "BakedRender Physical Calculation Resolution",
		keys = {"bakedLightingEnabled", "bakedLightingMode",
			"bakedDynamicResolution", "bakedMinimumSamplesPerPixel",
			"bakedMaximumSamplesPerPixel", "bakedBaseSpacing",
			"bakedCameraDistanceInfluence", "bakedImportanceInfluence",
			"bakedCurvatureInfluence", "bakedAdaptiveSamplingStrength",
			"bakedSpectralSamples", "bakedThinFilmThicknessNm",
			"bakedThinFilmIndex", "bakedVolumetricStepSize",
			"bakedGeodesicStepSize", "bakedNumericalErrorTolerance",
			"bakedTemporalAccumulation", "bakedOpticalCacheMB",
			"bakedGpuMemoryBudgetMB", "bakedOpticalLodBias",
			"bakedSpacetimeMassSolarMasses", "bakedSpacetimeX",
			"bakedSpacetimeY", "bakedSpacetimeZ", "bakedExposure",
			"bakedLightingDebugView", "bakedSpatialMode",
			"bakedSpatialResolution", "bakedSamplesPerVolume",
			"bakedSamplesPerPixel", "bakedSecondaryRayBudget",
			"bakedMaximumCalculationDensity", "bakedInterpolationMode",
			"bakedCalculationUpdateRate", "bakedMemoryBudgetMB"},
		description = "Offline-quality DPLR profile with higher sample and spectral defaults. BakedRender has no offline renderer yet; these values are stored for it and documented rather than silently applied."
	}
}

local function displayValue(value)
	if type(value) == "string" then return value end
	return tostring(value)
end

function Preferences.new(config)
	return setmetatable({config = config, selected = "render", views = {}}, Preferences)
end

function Preferences:select(section)
	assert(sections[section], "Unknown preferences section: " .. tostring(section))
	self.selected = section
	for _, view in ipairs(self.views) do self:refresh(view) end
end

function Preferences:refresh(view)
	local section = sections[self.selected]
	view.heading.text = section.title
	local lines = {section.description, ""}
	for _, key in ipairs(section.keys) do
		local label = key == "targetFrameRate" and "FPS cap (targetFrameRate)" or key
		lines[#lines + 1] = label .. " = " .. displayValue(Settings.get(key))
	end
	if self.selected == "quantum" then
		lines[#lines + 1] = ""
		lines[#lines + 1] = "Experimental settings are saved but are not yet connected to the viewport renderer."
	elseif self.selected == "render" then
		lines[#lines + 1] = ""
		lines[#lines + 1] = "Render mode menus are available under File > Preferences."
		lines[#lines + 1] = "BakedRender settings are stored for its future renderer; it is not implemented yet."
		lines[#lines + 1] = "Anti-aliasing renders the viewport with 4 MSAA samples when antiAliasing is enabled."
	elseif self.selected == "realtimePhysics" or self.selected == "bakedPhysics" then
		lines[#lines + 1] = ""
		lines[#lines + 1] = "Enter a setting above as key=value to edit it. These controls store workload limits; they do not quantize geometry, physical constants, phase, or ray paths."
	end
	view.values.text = table.concat(lines, "\r\n")
	view.edit.text = ""
end

function Preferences:build(parent)
	local owner = self
	local view = {}
	view.render = ui.Button(parent, "Render", 8, 8, 84, 26)
	view.project = ui.Button(parent, "Project", 98, 8, 84, 26)
	view.quantum = ui.Button(parent, "Quantum", 188, 8, 84, 26)
	view.heading = ui.Label(parent, "Render settings", 8, 42, 320, 22)
	view.values = ui.Edit(parent, "", 8, 68, 420, 160)
	view.values.readonly = true
	view.values.font = "Cascadia Mono"
	view.values.fontsize = 10
	view.edit = ui.Entry(parent, "", 8, 238, 300, 26)
	view.apply = ui.Button(parent, "Apply key=value", 316, 238, 112, 26)
	view.status = ui.Label(parent, "Enter one setting from the selected section as key=value.",
		8, 272, 420, 52)

	function view.render:onClick() owner:select("render") end
	function view.project:onClick() owner:select("project") end
	function view.quantum:onClick() owner:select("quantum") end

	function view.apply:onClick()
		local ok, err = xpcall(function()
			local key, rawValue = view.edit.text:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
			assert(key and rawValue ~= "", "Enter a setting as key=value")
			local section = sections[owner.selected]
			local allowed = false
			for _, candidate in ipairs(section.keys) do
				if candidate == key then allowed = true end
			end
			assert(allowed, "Setting is not part of " .. section.title .. ": " .. key)

			local current = Settings.get(key)
			local value = rawValue
			if type(current) == "number" then
				value = tonumber(rawValue)
				assert(value, "Enter a numeric value for " .. key)
			elseif type(current) == "boolean" then
				value = rawValue:lower()
				assert(value == "true" or value == "false", "Enter true or false for " .. key)
				value = value == "true"
			end
			Settings.set(key, value)
			Settings.save()
			if _G.onSettingChanged then _G.onSettingChanged(key, value) end
			if _G.onPhysicalSettingChanged then _G.onPhysicalSettingChanged(key, value) end
			view.status.text = "Saved " .. key .. "."
			owner:refresh(view)
		end, debug.traceback)
		if not ok then
			view.status.text = tostring(err)
			Logger.error("Preferences update failed:\n" .. tostring(err))
		end
	end

	function view.resize()
		local width = math.max(1, parent.width - 16)
		local height = math.max(1, parent.height - 116)
		view.values.width = width
		view.values.height = height
		view.heading.width = width
		view.edit.width = math.max(1, width - 122)
		view.apply.x = view.edit.x + view.edit.width + 8
		view.status.width = width
	end

	self.views[#self.views + 1] = view
	self:refresh(view)
	view.resize()
	return view
end

return Preferences
