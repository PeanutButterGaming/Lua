local Graphics = {}
local initialized = false
local renderer

local rendererModules = {
	dx11 = "Engine.Renderers.D3D11",
	direct2d = "Engine.Renderers.Direct2D",
	canvas = "Engine.Renderers.Direct2D"
}

local function normalize(value)
	return tostring(value or ""):lower():gsub("^%s+", ""):gsub("%s+$", "")
end

local function readConfiguration(path)

	local file, openError = io.open(path, "r")
	assert(file, "Could not open graphics configuration " .. path .. ": " .. tostring(openError))

	local values = {}
	local section = ""

	for line in file:lines() do
		local header = line:match("^%s*%[([^%]]+)%]%s*$")

		if header then
			section = normalize(header)
		else
			local key, value = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")

			if key then
				values[section .. "." .. normalize(key)] = value
			end
		end
	end

	file:close()

	return values

end

local function updateRuntimeSection(path, updates)

	local file, openError = io.open(path, "r")
	assert(file, "Could not reopen graphics configuration " .. path .. ": " .. tostring(openError))

	local lines = {}

	for line in file:lines() do
		lines[#lines + 1] = line
	end

	file:close()

	local output = {}
	local section = ""
	local foundSection = false
	local written = {}

	local function addMissingKeys()
		for key, value in pairs(updates) do
			if not written[key] then
				output[#output + 1] = key .. "=" .. value
				written[key] = true
			end
		end
	end

	for _, line in ipairs(lines) do
		local header = line:match("^%s*%[([^%]]+)%]%s*$")

		if header then
			if section == "runtime" then
				addMissingKeys()
			end

			section = normalize(header)

			if section == "runtime" then
				foundSection = true
			end

			output[#output + 1] = line
		else
			local key = line:match("^%s*([%w_]+)%s*=")

			if section == "runtime" and key then
				local normalizedKey = normalize(key)
				local value = updates[normalizedKey]

				if value then
					output[#output + 1] = normalizedKey .. "=" .. value
					written[normalizedKey] = true
				else
					output[#output + 1] = line
				end
			else
				output[#output + 1] = line
			end
		end
	end

	if section == "runtime" then
		addMissingKeys()
	elseif not foundSection then
		output[#output + 1] = ""
		output[#output + 1] = "[Runtime]"
		addMissingKeys()
	end

	local outputFile, writeOpenError = io.open(path, "w")
	assert(outputFile, "Could not update graphics configuration " .. path .. ": " .. tostring(writeOpenError))

	local wrote, writeError = outputFile:write(table.concat(output, "\n"), "\n")
	if not wrote then
		outputFile:close()
		error("Could not write graphics configuration: " .. tostring(writeError))
	end

	local closed, closeError = outputFile:close()
	assert(closed, "Could not close graphics configuration: " .. tostring(closeError))

end

local function queryGpuDrivers()

	local command = [[powershell.exe -NoProfile -NonInteractive -Command "Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name + ' [' + $_.DriverVersion + ']' }"]]
	local opened, pipeOrError = pcall(io.popen, command, "r")

	if not opened then
		return "unavailable", tostring(pipeOrError)
	end

	local pipe = pipeOrError
	local readOk, output = pcall(function()
		return pipe:read("*a")
	end)
	local closed, reason, status = pipe:close()

	if not readOk then
		return "unavailable", tostring(output)
	end

	if not closed or status ~= 0 then
		return "unavailable", tostring(reason) .. " " .. tostring(status)
	end

	local drivers = {}

	for line in output:gmatch("[^\r\n]+") do
		drivers[#drivers + 1] = line
	end

	if #drivers == 0 then
		return "unavailable", "No video controller driver information was returned"
	end

	return table.concat(drivers, "; ")

end

local function tryLoad(api)

	local moduleName = rendererModules[api]

	if not moduleName then
		return nil, "Unsupported graphics API: " .. api
	end

	local ok, loaded = pcall(require, moduleName)

	if not ok then
		return nil, tostring(loaded)
	end

	if type(loaded) ~= "table"
		or type(loaded.initialize) ~= "function"
		or type(loaded.createCanvas) ~= "function"
		or type(loaded.drawGraph) ~= "function" then
		return nil, "Renderer module does not implement the required interface: " .. moduleName
	end

	local initializedOk, initError = pcall(loaded.initialize)

	if not initializedOk then
		return nil, tostring(initError)
	end

	return loaded

end

function Graphics.registerRenderer(api, moduleName)

	assert(not initialized, "Renderers must be registered before Graphics.initialize")
	assert(type(api) == "string" and normalize(api) ~= "", "Renderer API name is required")
	assert(type(moduleName) == "string" and moduleName ~= "", "Renderer module name is required")

	rendererModules[normalize(api)] = moduleName

end

function Graphics.initialize(path)

	if initialized then
		return renderer
	end

	path = path or "Engine.ini"

	local configuration = readConfiguration(path)
	local configuredApi = normalize(configuration["graphics.api"])
	local fallbackApi = normalize(configuration["graphics.fallback"])

	assert(configuredApi ~= "", "[Graphics] api is required in " .. path)

	local lastApi = configuration["runtime.last_api"] or "unknown"
	local lastDrivers = configuration["runtime.last_gpu_drivers"] or "unknown"
	local currentDrivers, driverError = queryGpuDrivers()

	print("[GRAPHICS] Last used Graphics API: " .. lastApi)
	print("[GRAPHICS] Last GPU drivers: " .. lastDrivers)
	print("[GRAPHICS] Current GPU drivers: " .. currentDrivers)
	print("[GRAPHICS] Configured renderer: " .. configuredApi)

	if driverError then
		warn("[GRAPHICS] GPU driver query failed: " .. driverError)
	end

	local loaded, loadError = tryLoad(configuredApi)
	local actualApi = configuredApi

	if not loaded then
		warn("[GRAPHICS] Could not load renderer '" .. configuredApi .. "': " .. loadError)
		assert(fallbackApi ~= "", "[Graphics] fallback is required when the configured renderer is unavailable")

		if fallbackApi == configuredApi then
			error("[GRAPHICS] Configured renderer and fallback are unavailable: " .. loadError)
		end

		loaded, loadError = tryLoad(fallbackApi)
		actualApi = fallbackApi

		if not loaded then
			error("[GRAPHICS] Could not load fallback renderer '" .. fallbackApi .. "': " .. loadError)
		end
	end

	renderer = loaded
	renderer.api = actualApi
	initialized = true

	print("[GRAPHICS] Loaded renderer: " .. renderer.name .. " (" .. actualApi .. ")")

	updateRuntimeSection(path, {
		last_api = actualApi,
		last_gpu_drivers = currentDrivers
	})

	return renderer

end

function Graphics.getRenderer()
	assert(initialized, "Graphics.initialize must run before requesting the renderer")
	return renderer
end

function Graphics.isInitialized()
	return initialized
end

return Graphics
