local Settings = {}

local defaults = {
	targetFrameRate = 60,
	cameraLookSensitivity = 0.12,
	meshRebuildChunksPerFrame = 2,
	showFrameStatistics = true,
	-- [CHANGE 001-03] Anti-aliasing: viewport MSAA supersampling setting (research item 001-03)
	antiAliasing = false,
	realtimeRenderMode = "solid",
	bakedRenderMode = "solid",
	projectName = "Core Lua",
	globalVoxelGridScale = 0.4,
	voxelModelPath = "Assets\\voxelmodel.glb",
	quantumDetectorModel = "expected",
	detectionEfficiency = 1.0,
	spectralSensitivity = 1.0
}

local physicalDefaults = {
	SpatialMode = "continuous",
	SpatialResolution = 1.0,
	SpatialQuantization = 0.25,
	SamplesPerVolume = 4,
	SamplesPerPixel = 1,
	SecondaryRayBudget = 2,
	MaximumCalculationDensity = 1000000,
	AdaptiveResolution = true,
	InterpolationMode = "trilinear",
	CalculationUpdateRate = 10,
	MemoryBudgetMB = 512,
	-- Dynamic Physical Lighting Resolution (DPLR) / GPU ray tracing.
	LightingEnabled = true,
	LightingMode = "automatic",
	DynamicResolution = true,
	MinimumSamplesPerPixel = 1,
	MaximumSamplesPerPixel = 6,
	BaseSpacing = 1.0,
	CameraDistanceInfluence = 0.5,
	ImportanceInfluence = 0.5,
	CurvatureInfluence = 0.5,
	AdaptiveSamplingStrength = 0.5,
	SpectralSamples = 3,
	ThinFilmThicknessNm = 0,
	ThinFilmIndex = 1.38,
	VolumetricStepSize = 0.5,
	GeodesicStepSize = 0.25,
	NumericalErrorTolerance = 0.01,
	TemporalAccumulation = 0.85,
	OpticalCacheMB = 128,
	GpuMemoryBudgetMB = 1024,
	OpticalLodBias = 0,
	SpacetimeMassSolarMasses = 0,
	SpacetimeX = 0,
	SpacetimeY = 0,
	SpacetimeZ = 0,
	Exposure = 1.0,
	LightingDebugView = 0
}

for _, prefix in ipairs({"realtime", "baked"}) do
	for suffix, value in pairs(physicalDefaults) do
		defaults[prefix .. suffix] = value
	end
end

-- BakedRender is an offline-quality profile. These higher accuracy defaults are
-- stored now and consumed by the same DPLR settings schema; the offline bake
-- renderer itself is still a future backend.
local bakedOverrides = {
	LightingEnabled = true,
	LightingMode = "manual",
	DynamicResolution = false,
	SamplesPerPixel = 4,
	MinimumSamplesPerPixel = 2,
	MaximumSamplesPerPixel = 16,
	SecondaryRayBudget = 4,
	SpectralSamples = 8,
	TemporalAccumulation = 0.95,
	OpticalCacheMB = 1024,
	GpuMemoryBudgetMB = 2048,
	MaximumCalculationDensity = 4000000
}
for suffix, value in pairs(bakedOverrides) do
	defaults["baked" .. suffix] = value
end

local values = {}
local settingsPath
local keySections = {
	render = {targetframerate = "targetFrameRate",
		cameralooksensitivity = "cameraLookSensitivity",
		meshrebuildchunksperframe = "meshRebuildChunksPerFrame",
		showframestatistics = "showFrameStatistics",
		antialias = "antiAliasing",
		realtimerendermode = "realtimeRenderMode",
		bakedrendermode = "bakedRenderMode"},
	project = {projectname = "projectName",
		globalvoxelgridscale = "globalVoxelGridScale",
		voxelmodelpath = "voxelModelPath"},
	quantum = {quantumdetectormodel = "quantumDetectorModel",
		detectionefficiency = "detectionEfficiency",
		spectralsensitivity = "spectralSensitivity"},
	realtimerender = {},
	bakedrender = {}
}

for _, entry in ipairs({
	{section = "realtimerender", prefix = "realtime"},
	{section = "bakedrender", prefix = "baked"}
}) do
	for suffix in pairs(physicalDefaults) do
		keySections[entry.section][suffix:lower()] = entry.prefix .. suffix
	end
end

local function parseValue(key, value)
	local default = defaults[key]
	assert(default ~= nil, "Unknown settings key: " .. tostring(key))
	if type(default) == "boolean" then
		local normalized = value:lower()
		assert(normalized == "true" or normalized == "false",
			key .. " must be true or false")
		return normalized == "true"
	elseif type(default) == "number" then
		local number = tonumber(value)
		assert(number and number == number and number ~= math.huge and number ~= -math.huge,
			key .. " must be a finite number")
		return number
	end
	return value
end

local function validate(key, value)
	assert(defaults[key] ~= nil, "Unknown settings key: " .. tostring(key))
	assert(type(value) == type(defaults[key]), "Invalid value type for " .. key)
	if type(value) == "number" then
		assert(value == value and value ~= math.huge and value ~= -math.huge,
			key .. " must be finite")
	elseif key == "projectName" or key == "voxelModelPath" then
		assert(value ~= "" and not value:find("[\r\n]"), key .. " must be non-empty and single-line")
	end
	if key == "targetFrameRate" then
		assert(value >= 1 and value <= 240, "targetFrameRate must be between 1 and 240")
	elseif key == "cameraLookSensitivity" then
		assert(value >= 0.01 and value <= 2, "cameraLookSensitivity must be between 0.01 and 2 degrees per pixel")
	elseif key == "meshRebuildChunksPerFrame" then
		assert(value >= 1 and value <= 64 and value == math.floor(value),
			"meshRebuildChunksPerFrame must be an integer from 1 to 64")
	elseif key == "globalVoxelGridScale" then
		assert(value > 0 and value <= 100, "globalVoxelGridScale must be greater than 0 and at most 100 metres")
	elseif key == "detectionEfficiency" or key == "spectralSensitivity" then
		assert(value >= 0 and value <= 1, key .. " must be between 0 and 1")
	elseif key == "quantumDetectorModel" then
		assert(value == "expected" or value == "coherent-photon-counting",
			"quantumDetectorModel must be expected or coherent-photon-counting")
	elseif key == "realtimeRenderMode" or key == "bakedRenderMode" then
		assert(value == "solid" or value == "wireframe",
			key .. " must be solid or wireframe")
	elseif key == "antiAliasing" then
		assert(type(value) == "boolean", key .. " must be a boolean")
		assert(value == true or value == false, key .. " must be true or false")
	elseif key:match("LightingEnabled$") or key:match("DynamicResolution$")
		or key:match("AdaptiveResolution$") then
		assert(value == true or value == false, key .. " must be true or false")
	elseif key:match("LightingMode$") then
		assert(value == "automatic" or value == "manual" or value == "hybrid",
			key .. " must be automatic, manual, or hybrid")
	elseif key:match("MinimumSamplesPerPixel$") or key:match("MaximumSamplesPerPixel$") then
		assert(value >= 1 and value <= 64 and value == math.floor(value),
			key .. " must be an integer from 1 to 64")
	elseif key:match("SpectralSamples$") then
		assert(value >= 1 and value <= 32 and value == math.floor(value),
			key .. " must be an integer from 1 to 32")
	elseif key:match("LightingDebugView$") then
		assert(value >= 0 and value <= 6 and value == math.floor(value),
			key .. " must be an integer from 0 to 6")
	elseif key:match("BaseSpacing$") or key:match("VolumetricStepSize$")
		or key:match("GeodesicStepSize$") then
		assert(value > 0 and value <= 1000000, key .. " must be positive and at most 1,000,000 world units")
	elseif key:match("CameraDistanceInfluence$") or key:match("ImportanceInfluence$")
		or key:match("CurvatureInfluence$") then
		assert(value >= 0 and value <= 4, key .. " must be between 0 and 4")
	elseif key:match("AdaptiveSamplingStrength$") or key:match("TemporalAccumulation$") then
		assert(value >= 0 and value <= 0.99, key .. " must be between 0 and 0.99")
	elseif key:match("ThinFilmThicknessNm$") then
		assert(value >= 0 and value <= 20000, key .. " must be between 0 and 20,000 nanometres")
	elseif key:match("ThinFilmIndex$") then
		assert(value >= 1 and value <= 3, key .. " must be between 1 and 3")
	elseif key:match("NumericalErrorTolerance$") then
		assert(value >= 1.0e-6 and value <= 1, key .. " must be between 1e-6 and 1")
	elseif key:match("OpticalCacheMB$") then
		assert(value >= 1 and value <= 1048576, key .. " must be between 1 and 1,048,576 MB")
	elseif key:match("GpuMemoryBudgetMB$") then
		assert(value >= 16 and value <= 1048576 and value == math.floor(value),
			key .. " must be an integer from 16 to 1,048,576 MB")
	elseif key:match("OpticalLodBias$") then
		assert(value >= -4 and value <= 4, key .. " must be between -4 and 4")
	elseif key:match("SpacetimeMassSolarMasses$") then
		assert(value >= 0 and value <= 1.0e12, key .. " must be between 0 and 1e12 solar masses")
	elseif key:match("Exposure$") then
		assert(value >= 0.001 and value <= 100, key .. " must be between 0.001 and 100")
	elseif key:match("SpatialMode$") then
		assert(value == "continuous" or value == "quantized" or value == "adaptive",
			key .. " must be continuous, quantized, or adaptive")
	elseif key:match("InterpolationMode$") then
		assert(value == "nearest" or value == "trilinear" or value == "higher-order",
			key .. " must be nearest, trilinear, or higher-order")
	elseif key:match("SpatialResolution$") or key:match("SpatialQuantization$") then
		assert(value > 0 and value <= 1000000, key .. " must be positive and at most 1,000,000 world units")
	elseif key:match("SamplesPerVolume$") then
		assert(value >= 1 and value <= 4096 and value == math.floor(value),
			key .. " must be an integer from 1 to 4096")
	elseif key:match("SamplesPerPixel$") then
		assert(value >= 1 and value <= 65536 and value == math.floor(value),
			key .. " must be an integer from 1 to 65536")
	elseif key:match("SecondaryRayBudget$") then
		assert(value >= 0 and value <= 1000000 and value == math.floor(value),
			key .. " must be a non-negative integer no greater than 1,000,000")
	elseif key:match("MaximumCalculationDensity$") then
		assert(value > 0 and value <= 1.0e12, key .. " must be positive and at most 1e12 cells per cubic world unit")
	elseif key:match("CalculationUpdateRate$") then
		assert(value > 0 and value <= 1000, key .. " must be greater than 0 and at most 1000 Hz")
	elseif key:match("MemoryBudgetMB$") then
		assert(value >= 1 and value <= 1048576 and value == math.floor(value),
			key .. " must be an integer from 1 to 1,048,576 MB")
	end
	return value
end

function Settings.load(path)
	assert(type(path) == "string" and path ~= "", "Settings path is required")
	settingsPath = path
	values = {}
	for key, value in pairs(defaults) do values[key] = value end

	local file, openError = io.open(path, "r")
	assert(file, "Could not open settings file " .. path .. ": " .. tostring(openError))
	local section = ""
	for line in file:lines() do
		local header = line:match("^%s*%[([^%]]+)%]%s*$")
		if header then
			section = header:lower()
		else
			local key, value = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
			if key then
				local canonical = keySections[section] and keySections[section][key:lower()]
				if canonical then
					values[canonical] = validate(canonical, parseValue(canonical, value))
				end
			end
		end
	end
	local closed, closeError = file:close()
	assert(closed, "Could not close settings file: " .. tostring(closeError))
	return values
end

function Settings.get(key)
	assert(defaults[key] ~= nil, "Unknown settings key: " .. tostring(key))
	return values[key]
end

function Settings.set(key, value)
	values[key] = validate(key, value)
	return values[key]
end

function Settings.all()
	local result = {}
	for key, value in pairs(values) do result[key] = value end
	return result
end

function Settings.save()
	assert(settingsPath, "Settings.load must run before saving settings")
	local file, openError = io.open(settingsPath, "w")
	assert(file, "Could not open settings file for writing: " .. tostring(openError))
	local output = {
		"[Render]",
		"targetFrameRate=" .. tostring(values.targetFrameRate),
		"cameraLookSensitivity=" .. tostring(values.cameraLookSensitivity),
		"meshRebuildChunksPerFrame=" .. tostring(values.meshRebuildChunksPerFrame),
		"showFrameStatistics=" .. tostring(values.showFrameStatistics),
		"realtimeRenderMode=" .. values.realtimeRenderMode,
		"bakedRenderMode=" .. values.bakedRenderMode,
		-- [CHANGE 001-03] Anti-aliasing: persisted under [Render]
		"antiAliasing=" .. tostring(values.antiAliasing),
		"",
		"[Project]",
		"projectName=" .. values.projectName,
		"globalVoxelGridScale=" .. tostring(values.globalVoxelGridScale),
		"voxelModelPath=" .. values.voxelModelPath,
		"",
		"[Quantum]",
		"quantumDetectorModel=" .. values.quantumDetectorModel,
		"detectionEfficiency=" .. tostring(values.detectionEfficiency),
		"spectralSensitivity=" .. tostring(values.spectralSensitivity)
	}
	local physicalKeyOrder = {
		"SpatialMode", "SpatialResolution", "SpatialQuantization", "SamplesPerVolume",
		"SamplesPerPixel", "SecondaryRayBudget", "MaximumCalculationDensity", "AdaptiveResolution",
		"InterpolationMode", "CalculationUpdateRate", "MemoryBudgetMB",
		"LightingEnabled", "LightingMode", "DynamicResolution",
		"MinimumSamplesPerPixel", "MaximumSamplesPerPixel", "BaseSpacing",
		"CameraDistanceInfluence", "ImportanceInfluence", "CurvatureInfluence",
		"AdaptiveSamplingStrength", "SpectralSamples", "ThinFilmThicknessNm",
		"ThinFilmIndex", "VolumetricStepSize", "GeodesicStepSize",
		"NumericalErrorTolerance", "TemporalAccumulation", "OpticalCacheMB",
		"GpuMemoryBudgetMB", "OpticalLodBias", "SpacetimeMassSolarMasses",
		"SpacetimeX", "SpacetimeY", "SpacetimeZ", "Exposure", "LightingDebugView",
	}
	for _, entry in ipairs({
		{section = "RealTimeRender", prefix = "realtime"},
		{section = "BakedRender", prefix = "baked"}
	}) do
		output[#output + 1] = ""
		output[#output + 1] = "[" .. entry.section .. "]"
		for _, suffix in ipairs(physicalKeyOrder) do
			output[#output + 1] = suffix .. "=" .. tostring(values[entry.prefix .. suffix])
		end
	end
	local wrote, writeError = file:write(table.concat(output, "\n"), "\n")
	if not wrote then
		file:close()
		error("Could not write settings file: " .. tostring(writeError))
	end
	local closed, closeError = file:close()
	assert(closed, "Could not close settings file: " .. tostring(closeError))
	return true
end

return Settings
