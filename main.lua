
local Logger = require("Diagnostics.Logger")
Logger.install()

local commandConsole
local pendingCommands = {}
local pendingTables = {}

_G.commandExecute = function(name, callback, description)

    if commandConsole then
        commandConsole:registerCommand(name, callback, description)
    else
        pendingCommands[#pendingCommands + 1] = {name, callback, description}
    end

end

_G.tableExpose = function(name, value)

    if commandConsole then
        commandConsole:registerTable(name, value)
    else
        pendingTables[#pendingTables + 1] = {name, value}
    end

end

local ui = require "ui"
_G.ui = ui

local scriptPath = (arg and arg[0]) or "main.lua"
local lastSlash = scriptPath:match("^.*()/") or 0
local lastBackslash = scriptPath:match("^.*()\\") or 0
local separator = math.max(lastSlash, lastBackslash)
local scriptDirectory = separator > 0
    and scriptPath:sub(1, separator) or ""
package.cpath = scriptDirectory .. "modules\\?.dll;"
    .. scriptDirectory .. "modules\\?\\?.dll;"
    .. package.cpath
-- Diagnostic log, flushed on every line so that a hang still leaves a trail.
-- Look at startup.log next to main.lua after a freeze: the last line shows where it stopped.
local diagLog = io.open(scriptDirectory .. "startup.log", "w")
local diagStart = sys.clock()
local lastDiag = -1000
local function diag(message, force)
    if not diagLog then return end
    local now = sys.clock()
    if not force and now - lastDiag < 200 then return end
    lastDiag = now
    diagLog:write(string.format("%9.1f ms  %s\n", now - diagStart, message))
    diagLog:flush()
end
diag("main.lua started", true)
local engineIniPath = scriptDirectory .. "Engine.ini"
local projectSettingsPath = scriptDirectory .. "ProjectSettings.ini"
local Settings = require("Engine.Settings")
Settings.load(projectSettingsPath)

local WindowManager = require("Editor.WindowManager")
local Profiler = require("Diagnostics.Profiler")
local Graphics = require("Engine.Graphics")
local SceneManager = require("Engine.SceneManager")
require("Engine.Camera")
require("Engine.Light")
require("Engine.Voxel.StaticVoxelModel")
local VoxelWorld = require("Engine.Voxel.World")
local ModelLoader = require("Engine.Voxel.ModelLoader")
_G.WindowManager = WindowManager
_G.SceneManager = SceneManager

local info = {
    name = "Core Lua",
    -- [CHANGE 001-15] Deterministic Settings.save ordering (research item 001-15)
    version = "Core L0.0.5"
}

_G.info = info
_G.main = {info = info}

print("[WINDOW] Creating main window")
local window = ui.Window("Core Window", 1280, 720)
local loadingWindow = ui.Window("Loading CORE Engine", 460, 110)
local loadingLabel = ui.Label(loadingWindow, "Preparing startup...", 16, 20, 420, 40)

local function updateLoadingStatus(message)
    diag("status: " .. message)
    loadingLabel.text = message
    if loadingWindow.visible then ui.update() end
end

local function resolveModelPath(path)
    if not path:match("^[%a]:[\\/]") and not path:match("^[\\/]") then
        return scriptDirectory .. path
    end
    return path
end

local running = true
local windowClosing = false
local viewportWindowRef
local frameCounter = 0
-- Stage markers for the first ~20 s: the last line in startup.log names the call that never returned.
_G.diagStage = function(name)
    if frameCounter < 1200 then diag("f" .. (frameCounter + 1) .. " " .. name, true) end
end
local globalVoxelGridScale = Settings.get("globalVoxelGridScale")
_G.globalVoxelGridScale = globalVoxelGridScale
_G.applicationMode = "edit"

function getInfo()
    return info
end

function createDockableWindow(config)
    return WindowManager.createDockableWindow(
        window, config
    )
end

function updateLogic(deltaTime)
    -- [CHANGE 001-19] Clamp frame delta time before scene update (research item 001-19)
    SceneManager.update(math.min(deltaTime, 0.1))
end

function init()

    print("[CORE] Initializing")
    updateLoadingStatus("Initializing window manager...")
    WindowManager.init(window)

    updateLoadingStatus("Creating dockable menu bar...")
    local menuBarWindow = createDockableWindow(require("WindowConfigs.MenuBar"))

    updateLoadingStatus("Creating console and diagnostics...")
    print("[CORE] Creating Console")

    local consoleWindow = createDockableWindow(
        require("WindowConfigs.Console")
    )

    local console = consoleWindow.content
    commandConsole = console
    Logger.setSink(console)

    for _, command in ipairs(pendingCommands) do
        console:registerCommand(table.unpack(command))
    end

    pendingCommands = {}

    for _, exposed in ipairs(pendingTables) do
        console:registerTable(table.unpack(exposed))
    end

    pendingTables = {}

    updateLoadingStatus("Initializing graphics renderer...")
    Graphics.initialize(engineIniPath)
    local renderer = Graphics.getRenderer()
    if renderer.raiseWidget then
        WindowManager.setRaiseWindow(renderer.raiseWidget)
    end
    updateLoadingStatus("Creating scene objects...")
    SceneManager.create("Main Scene")
    local modelPath = resolveModelPath(Settings.get("voxelModelPath"))
    local model = SceneManager.addObject("StaticVoxelModel", {
        name = Settings.get("projectName") .. " voxel model",
        assetPath = modelPath,
        globalVoxelGridScale = globalVoxelGridScale
    })
    local camera = SceneManager.addObject("Camera", {
        name = "Scene Camera",
        transform = {
            position = {0, 1.8, -5},
            rotation = {-10, 0, 0},
            scale = {1, 1, 1}
        },
        fieldOfView = 60
    })
    local lightDirection = {-3.8, -3.2, 2.6}
    local lightLength = math.sqrt(lightDirection[1] * lightDirection[1]
        + lightDirection[2] * lightDirection[2] + lightDirection[3] * lightDirection[3])
    for component = 1, 3 do
        lightDirection[component] = lightDirection[component] / lightLength
    end
    SceneManager.addObject("Light", {
        name = "Key Light",
        transform = {
            position = {3, 4, -3},
            rotation = {0, 0, 0},
            scale = {1, 1, 1}
        },
        color = {1, 0.96, 0.88},
        radiantIntensity = 45,
        rayDirection = lightDirection,
        rayDistance = 20
    })
    SceneManager.setSelectedObjects({model.id})

    local renderer = Graphics.getRenderer()
    local function voxelizeAndMesh(path, voxelScale)
        local importedWorld = VoxelWorld.new()
        diag("voxelize begin: " .. tostring(path) .. " scale=" .. tostring(voxelScale), true)
        local imported = ModelLoader.voxelize(importedWorld, path, voxelScale,
            function(stage, fraction)
                updateLoadingStatus(string.format("%s: %d%%", stage,
                    math.floor(fraction * 100)))
            end)
        diag(string.format("voxelize done: %d voxels, %d mesh nodes", imported.voxelCount or -1,
            imported.meshNodeCount or -1), true)
        local rebuilt, pending = importedWorld:rebuildDirtyMeshes(8)
        local initialPending = pending
        while pending > 0 do
            updateLoadingStatus(string.format("Meshing static voxels: %d chunks remaining", pending))
            rebuilt, pending = importedWorld:rebuildDirtyMeshes(8)
        end
        imported.meshedChunkCount = rebuilt
        diag(string.format("meshing done (%d chunks were pending)", initialPending), true)
        return importedWorld, imported
    end
    if renderer.capabilities.mesh3D then
        updateLoadingStatus("Voxelizing startup model...")
        local importedWorld, imported = voxelizeAndMesh(model.properties.assetPath, globalVoxelGridScale)
        _G.voxelWorld = importedWorld
        print(string.format("[SCENE] Imported %d GLB mesh nodes into %d voxels at %.2f m/voxel",
            imported.meshNodeCount, imported.voxelCount, globalVoxelGridScale))
        _G.onSettingChanged = function(key, value)
            if key == "projectName" then
                model.name = value .. " voxel model"
            end
            if key == "globalVoxelGridScale" or key == "voxelModelPath" then
                local updatedPath = resolveModelPath(Settings.get("voxelModelPath"))
                local updatedScale = Settings.get("globalVoxelGridScale")
                updateLoadingStatus("Rebuilding model with updated project settings...")
                local updatedWorld = voxelizeAndMesh(updatedPath, updatedScale)
                model.properties.assetPath = updatedPath
                model.properties.globalVoxelGridScale = updatedScale
                _G.voxelWorld = updatedWorld
                _G.globalVoxelGridScale = updatedScale
                updateLoadingStatus("Project model settings applied.")
            end
        end
    end

    console:registerCommand("memory", function()
        collectgarbage("collect")
        local bytes = math.floor(collectgarbage("count") * 1024)

        return string.format(
            "Lua heap: %d bytes (%.2f KB, %.3f MB)",
            bytes,
            bytes / 1024,
            bytes / (1024 * 1024)
        )
    end, "Collect garbage and report Lua-managed memory")

    console:registerCommand("createDockableWindow", function(filename)

        assert(type(filename) == "string", "Usage: /createDockableWindow -window.lua")

        local moduleName = filename:gsub("\\", ".")
            :gsub("/", ".")
            :gsub("%.lua$", "")
            :gsub("^WindowConfigs%.", "")

        assert(moduleName:match("^[%w_%.]+$") and not moduleName:find("..", 1, true), "Invalid window config path")

        local instance = createDockableWindow(
            require("WindowConfigs." .. moduleName)
        )

        return "Created window " .. instance.id

    end, "Create a dockable window from a WindowConfigs Lua file")

    console:write(info.name .. " " .. info.version)
    console:write("Application initialized.")

    updateLoadingStatus("Creating editor panels and menus...")
    print("[CORE] Creating Profiler")

    local profilerWindow = createDockableWindow(
        require("WindowConfigs.Profiler")
    )
    local sceneEditorWindow = createDockableWindow(
        require("WindowConfigs.EngineSceneEditor")
    )
    local sceneHierarchyWindow = createDockableWindow(
        require("WindowConfigs.SceneHierarchy")
    )
    local viewportWindow = createDockableWindow(
        require("WindowConfigs.WindowCamera")
    )
    viewportWindowRef = viewportWindow
    diag("viewport window created", true)
    local propertiesWindow = createDockableWindow(
        require("WindowConfigs.Properties")
    )
    local preferencesWindow = createDockableWindow(
        require("WindowConfigs.Preferences")
    )

    local fileMenu = ui.Menu()
    local editMenu = ui.Menu()
    local viewMenu = ui.Menu()
    local engineMenu = ui.Menu()
    local menus = {File = fileMenu, Edit = editMenu, View = viewMenu, Engine = engineMenu}
    _G.openMainMenu = function(name)
        local menu = menus[name]
        assert(menu, "Unknown main menu: " .. tostring(name))
        window:popup(menu)
    end

    local loadModelItem = fileMenu:add("Load model...")
    loadModelItem.onClick = function()
        if not renderer.openModelFile then
            Logger.error("The active renderer does not provide a model file dialog.")
            return
        end
        local dialogOk, selectedPath = xpcall(renderer.openModelFile, debug.traceback)
        if not dialogOk then
            Logger.error("Could not open the model file dialog:\n" .. tostring(selectedPath))
            console:write("Could not open the model file dialog: " .. tostring(selectedPath))
            return
        end
        if not selectedPath then return end
        loadingWindow:show()
        updateLoadingStatus("Preparing model import...")
        local ok, err = xpcall(function()
            local path = resolveModelPath(selectedPath)
            local voxelScale = Settings.get("globalVoxelGridScale")
            local importedWorld, imported = voxelizeAndMesh(path, voxelScale)
            Settings.set("voxelModelPath", selectedPath)
            Settings.save()
            model.properties.assetPath = path
            model.properties.globalVoxelGridScale = voxelScale
            _G.voxelWorld = importedWorld
            _G.globalVoxelGridScale = voxelScale
            console:write(string.format("Loaded %s: %d voxels across %d chunks",
                selectedPath, imported.voxelCount, importedWorld:getChunkCount()))
        end, debug.traceback)
        loadingWindow:hide()
        if not ok then
            Logger.error("Model import failed:\n" .. tostring(err))
            console:write("Model import failed: " .. tostring(err))
        end
    end

    local preferencesMenu = ui.Menu()
    local preferencesItem = fileMenu:add("Preferences")
    preferencesItem.submenu = preferencesMenu
    for _, preference in ipairs({
        {"Render settings", "render"},
        {"Project settings", "project"},
        {"Quantum options", "quantum"}
    }) do
        local page = preference[2]
        local item = preferencesMenu:add(preference[1])
        item.onClick = function()
            preferencesWindow.content:select(page)
            WindowManager.show(preferencesWindow.id)
        end
    end

    local renderModeMenus = {}
    local function addRenderModeMenu(label, settingKey)
        local submenu = ui.Menu()
        preferencesMenu:add(label).submenu = submenu
        local modeItems = {}
        for _, option in ipairs({{"Solid", "solid"}, {"Wireframe", "wireframe"}}) do
            local optionLabel, mode = option[1], option[2]
            local item = submenu:add(optionLabel)
            modeItems[mode] = item
            renderModeMenus[settingKey] = modeItems
            item.checked = Settings.get(settingKey) == mode
            item.onClick = function()
                Settings.set(settingKey, mode)
                Settings.save()
                for candidate, menuItem in pairs(modeItems) do
                    menuItem.checked = candidate == mode
                end
                if settingKey == "realtimeRenderMode" then
                    for _, view in ipairs(viewportWindow.content.views) do
                        view.wireframe = mode == "wireframe"
                        if view.wireframeButton then
                            view.wireframeButton.text = view.wireframe
                                and "Wireframe: On" or "Wireframe: Off"
                        end
                    end
                end
            end
        end
    end
    addRenderModeMenu("RealTimeRender mode", "realtimeRenderMode")
    addRenderModeMenu("BakedRender mode", "bakedRenderMode")
    _G.onRenderModeChanged = function(settingKey, mode)
        local items = renderModeMenus[settingKey]
        if items then
            for candidate, item in pairs(items) do
                item.checked = candidate == mode
            end
        end
    end

    local physicalModeMenus = {}
    local function addPhysicalCalculationMenu(label, prefix, page)
        local menu = ui.Menu()
        preferencesMenu:add(label).submenu = menu
        local settingsItem = menu:add("Physical Calculation Resolution settings...")
        settingsItem.onClick = function()
            preferencesWindow.content:select(page)
            WindowManager.show(preferencesWindow.id)
        end

        local spatialMenu = ui.Menu()
        menu:add("Spatial calculation mode").submenu = spatialMenu
        local spatialItems = {}
        physicalModeMenus[prefix .. "SpatialMode"] = spatialItems
        for _, option in ipairs({{"Continuous", "continuous"},
            {"Quantized", "quantized"}, {"Adaptive", "adaptive"}}) do
            local labelText, value = option[1], option[2]
            local item = spatialMenu:add(labelText)
            spatialItems[value] = item
            item.checked = Settings.get(prefix .. "SpatialMode") == value
            item.onClick = function()
                Settings.set(prefix .. "SpatialMode", value)
                Settings.save()
                for candidate, menuItem in pairs(spatialItems) do
                    menuItem.checked = candidate == value
                end
            end
        end

        local interpolationMenu = ui.Menu()
        menu:add("Interpolation mode").submenu = interpolationMenu
        local interpolationItems = {}
        physicalModeMenus[prefix .. "InterpolationMode"] = interpolationItems
        for _, option in ipairs({{"Nearest", "nearest"},
            {"Trilinear", "trilinear"}, {"Higher-order", "higher-order"}}) do
            local labelText, value = option[1], option[2]
            local item = interpolationMenu:add(labelText)
            interpolationItems[value] = item
            item.checked = Settings.get(prefix .. "InterpolationMode") == value
            item.onClick = function()
                Settings.set(prefix .. "InterpolationMode", value)
                Settings.save()
                for candidate, menuItem in pairs(interpolationItems) do
                    menuItem.checked = candidate == value
                end
            end
        end
    end
    addPhysicalCalculationMenu("RealTimeRender physical calculation", "realtime", "realtimePhysics")
    addPhysicalCalculationMenu("BakedRender physical calculation", "baked", "bakedPhysics")
    _G.onPhysicalSettingChanged = function(settingKey, value)
        local items = physicalModeMenus[settingKey]
        if items then
            for candidate, item in pairs(items) do
                item.checked = candidate == value
            end
        end
    end

    local newProfiler = fileMenu:add("New profiler graph")
    newProfiler.onClick = function()
        createDockableWindow(require("WindowConfigs.Profiler"))
    end

    local newConsole = fileMenu:add("New console view")
    newConsole.onClick = function()
        createDockableWindow(require("WindowConfigs.Console"))
    end

    local exitItem = fileMenu:add("Exit")
    exitItem.onClick = function()
        running = false
        window:hide()
    end

    local clearConsole = editMenu:add("Clear console output")
    clearConsole.onClick = function()
        console:clear()
    end

    local function refreshViewMenu()
        local replacement = ui.Menu()
        local windows = WindowManager.getWindows()
        local ids = {}
        for id in pairs(windows) do ids[#ids + 1] = id end
        table.sort(ids)
        for _, id in ipairs(ids) do
            local instance = windows[id]
            local item = replacement:add(instance.config.title .. (instance.visible and " (Hide)" or " (Show)"))
            item.checked = instance.visible
            item.onClick = function()
                WindowManager.toggle(id)
                refreshViewMenu()
            end
        end
        replacement:add("-")
        local arrangeWindows = replacement:add("Arrange windows")
        arrangeWindows.onClick = function() WindowManager.requestLayout() end
        menus.View = replacement
    end
    refreshViewMenu()

    local engineSceneEditor = engineMenu:add("Open Scene Editor")
    engineSceneEditor.onClick = function()
        WindowManager.show(sceneEditorWindow.id)
    end

    local newScene = engineMenu:add("New Scene")
    newScene.onClick = function()
        SceneManager.create("Untitled Scene")
        WindowManager.show(sceneEditorWindow.id)
    end

    local pauseProfiler = engineMenu:add("Pause profiling")
    pauseProfiler.checked = Profiler.paused
    pauseProfiler.onClick = function()

        if Profiler.paused then
            Profiler.resume()
        else
            Profiler.pause()
        end

        pauseProfiler.checked = Profiler.paused
    end

    local clearSamples = engineMenu:add("Clear profiler samples")
    clearSamples.onClick = function()
        Profiler.clear()
    end

    local modeMenu = ui.Menu()
    engineMenu:add("Mode").submenu = modeMenu
    local editMode = modeMenu:add("Edit mode")
    local realtimeMode = modeMenu:add("Realtime mode")
    editMode.checked = true
    realtimeMode.checked = false
    local function setApplicationMode(mode)
        _G.applicationMode = mode
        editMode.checked = mode == "edit"
        realtimeMode.checked = mode == "realtime"
    end
    editMode.onClick = function() setApplicationMode("edit") end
    realtimeMode.onClick = function() setApplicationMode("realtime") end

    WindowManager.show(menuBarWindow.id)
    WindowManager.show(viewportWindow.id)
    WindowManager.show(propertiesWindow.id)
    WindowManager.updateLayout()
    updateLoadingStatus("Startup systems are ready.")

end

function window:onResize()
    WindowManager.requestLayout()
end

function window:onClose()
    running = false
    windowClosing = true
    return true
end

local previousFrame
local nextFrameDeadline

local function updateFrame()

    if not running then
        return
    end

    local frameStart = sys.clock()
    local interval = frameStart - previousFrame
    previousFrame = frameStart

    local logicStart = sys.clock()
    _G.diagStage("updateLogic")
    updateLogic(interval / 1000)
    local logicTime = sys.clock() - logicStart

    local uiStart = sys.clock()
    _G.diagStage("ui.update")
    ui.update()

    if not running then
        return
    end

    _G.diagStage("WindowManager.update")
    WindowManager.update()

    local uiTime = sys.clock() - uiStart
    local viewportStats = nil
    local content = viewportWindowRef and viewportWindowRef.content
    local view = content and content.views and content.views[1]
    if view and view.viewport then
        local ok, stats = pcall(view.viewport.getStats, view.viewport)
        if ok and type(stats) == "table" then viewportStats = stats end
    end
    Profiler.record(logicTime, uiTime, interval, viewportStats)

    frameCounter = frameCounter + 1
    if frameCounter <= 10 or interval > 100 then
        diag(string.format("frame %d: interval=%.0f ms logic=%.0f ms ui=%.0f ms",
            frameCounter, interval, logicTime, uiTime), true)
    end
    if frameCounter % 120 == 0 then
        if view and view.viewport then
            local stats = viewportStats
            if stats then
                diag(string.format(
                    "stats frame=%d cpuTotal=%.1f submit=%.1f present=%.1f rebuild=%.1f gpu=%.2f(%s) "
                    .. "chunks=%d/%d batches=%d indices=%d uploads=%d resident=%d (%.1f MB)",
                    frameCounter, stats.cpuTotalMs or 0, stats.cpuSubmitMs or 0,
                    stats.cpuPresentMs or 0, stats.cpuMeshRebuildMs or 0, stats.gpuMs or 0,
                    tostring(stats.gpuTimingAvailable), stats.chunksDrawn or 0,
                    stats.chunksIterated or 0, stats.batchesDrawn or 0, stats.indicesDrawn or 0,
                    stats.bufferUploads or 0, stats.gpuBatchCount or 0,
                    (stats.gpuBufferBytes or 0) / 1048576), true)
                diag(string.format(
                    "lighting frame=%d active=%s spp=%d lod=%d budget=%.2f "
                    .. "voxels=%d cache=%.1f MB debug=%d",
                    frameCounter, tostring(stats.lightingActive),
                    stats.averageSamplesPerPixel or 0, stats.opticalLod or 0,
                    stats.lightingBudgetScale or 1, stats.raySceneVoxels or 0,
                    (stats.raySceneBytes or 0) / 1048576,
                    stats.lightingDebugMode or 0), true)
            end
        end
    end

    _G.diagStage("frame pacing/sleep")
    local targetFrameMilliseconds = 1000 / Settings.get("targetFrameRate")
    nextFrameDeadline = nextFrameDeadline + targetFrameMilliseconds
    local remaining = nextFrameDeadline - sys.clock()
    if remaining >= 1 then
        sleep(math.floor(remaining))
    end
    if sys.clock() > nextFrameDeadline then
        nextFrameDeadline = sys.clock()
    end

end

local function runApplication()

    loadingWindow:show()
    updateLoadingStatus("Starting CORE Engine...")
    init()

    diag("init() finished; showing main window", true)
    print("[CORE] Showing main window")

    window:show()
    WindowManager.raise("windowCamera")
    WindowManager.raise("properties")
    loadingWindow:hide()
    previousFrame = sys.clock()
    nextFrameDeadline = previousFrame

    diag("entering main loop", true)
    print("[CORE] Entering main loop")

    while running and window.visible do

        local success, err = xpcall(updateFrame, debug.traceback)

        if not success then
            Logger.error("Application frame failed:\n" .. tostring(err))
            running = false
        end

    end

end

local success, err = xpcall(runApplication, debug.traceback)

if not success then
    Logger.error("Application failed:\n" .. tostring(err))
end

local shutdownOk, shutdownError = xpcall(function()
    WindowManager.shutdown()
end, debug.traceback)
if not shutdownOk then
    Logger.error("Application shutdown failed:\n" .. tostring(shutdownError))
end
if not windowClosing then
    window:hide()
end
print("[CORE] Application terminated")
