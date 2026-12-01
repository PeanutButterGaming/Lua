local ui = require "ui"
local c = require "c"
local NativeD3D11 = require "RendererLibrary.NativeD3D11"
local Settings = require "Engine.Settings"
local Direct2D = require "Engine.Renderers.Direct2D"
local Logger = require "Diagnostics.Logger"

local D3D11 = {
	name = "Direct3D 11 + Direct2D Canvas",
	api = "dx11",
	capabilities = {
		canvas2D = true,
		mesh3D = true,
		voxelLod = true
	}
}

local Widget = c.Struct("ip", "type", "hwnd")
local rootPath = (arg and arg[0]) or "main.lua"
local slash = math.max(rootPath:match("^.*()/") or 0,
	rootPath:match("^.*()\\") or 0)
local rootDirectory = slash > 0 and rootPath:sub(1, slash) or ""
local shaderPath = rootDirectory .. "RendererLibrary\\VoxelRenderer.hlsl"
local nativeLibrary = c.Library(
    rootDirectory .. "modules\\RendererLibrary\\NativeD3D11.dll"
)
nativeLibrary.RendererLibrary_WindowHandleValue = "(p)."

function D3D11.raiseWidget(parent)
	local widget = Widget(parent)
	local windowHandle = nativeLibrary.RendererLibrary_WindowHandleValue(widget.hwnd)
	assert(NativeD3D11.raiseWindow(windowHandle),
		"Could not raise dockable window above sibling panels")
end

function D3D11.initialize()
	Direct2D.initialize()
end

function D3D11.createCanvas(parent)
	return ui.Canvas(parent)
end

function D3D11.openModelFile()
	return NativeD3D11.openModelFile()
end

function D3D11.drawGraph(canvas, settings)
	return Direct2D.drawGraph(canvas, settings)
end

function D3D11.createViewport(parent)
	local widget = Widget(parent)
	local windowHandle = nativeLibrary.RendererLibrary_WindowHandleValue(widget.hwnd)
	local id = NativeD3D11.createViewport(
		windowHandle,
		math.max(1, parent.width),
		math.max(1, parent.height),
		shaderPath
	)

	local viewport = {id = id}

	function viewport:resize(width, height)
		if not self.id then return true end
		if width < 1 or height < 1 then
			-- Hidden/minimized docks briefly report zero-sized content. Keep the
			-- existing swap chain until the next valid layout pass.
			return true
		end
		local resized, resizeError = NativeD3D11.resizeViewport(
			self.id,
			width,
			height
		)
		if not resized then
			Logger.error("Viewport resize failed: " .. tostring(resizeError))
		end
		return resized
	end

	function viewport:sendToBack()
		if not self.id then return false end
		return NativeD3D11.lowerViewport(self.id)
	end

	function viewport:readInput(navigationEnabled)
		if not self.id then return {} end
		return NativeD3D11.viewportInput(self.id, navigationEnabled)
	end

	function viewport:selectScreenRect(world, camera, width, height, gridScale, x1, y1, x2, y2)
		return world:selectScreenRect(camera, width, height, gridScale, x1, y1, x2, y2)
	end

	function viewport:update(world, camera, light, gridScale, wireframe)
		if not self.id then return 0, 0 end
		-- [CHANGE 001-03] Anti-aliasing: viewport MSAA supersampling via settings
		local antiAliasingSamples = Settings.get("antiAliasing") == true and 4 or 1
		local fps, frameTimeMilliseconds = NativeD3D11.renderViewport(
			self.id, world, camera, light, gridScale,
			Settings.get("meshRebuildChunksPerFrame"), wireframe == true, antiAliasingSamples)
		local message = NativeD3D11.takeShaderMessage(self.id)
		if message then
			if message:find("failed", 1, true) then
				Logger.error(message)
			else
				Logger.info(message)
			end
		end
		return fps, frameTimeMilliseconds
	end

	-- Per-frame renderer measurements. gpuMs comes from GPU timestamp queries read
	-- back a few frames late (0 / gpuTimingAvailable=false until the first result);
	-- the cpu* fields only time command submission, not GPU execution.
	function viewport:getStats()
		if not self.id then return {} end
		return NativeD3D11.getRendererStats(self.id)
	end

	function viewport:compileShaders()
		return NativeD3D11.compileShaders(self.id)
	end

	function viewport:destroy()
		NativeD3D11.destroyViewport(self.id)
		self.id = nil
	end

	return viewport
end

return D3D11
