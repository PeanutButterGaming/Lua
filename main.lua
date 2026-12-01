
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
local engineIniPath = scriptDirectory .. "Engine.ini"

local WindowManager = require("Editor.WindowManager")
local Profiler = require("Diagnostics.Profiler")
local Graphics = require("Engine.Graphics")
local SceneManager = require("Engine.SceneManager")
require("Engine.Camera")
_G.WindowManager = WindowManager
_G.SceneManager = SceneManager

local info = {
    name = "Core Lua",
    version = "Core L0.0.1"
}

_G.info = info
_G.main = {info = info}

print("[WINDOW] Creating main window")
local window = ui.Window("Core Window", 1280, 720)

local running = true

function getInfo()
    return info
end

function createDockableWindow(config)
    return WindowManager.createDockableWindow(
        window, config
    )
end

function updateLogic(deltaTime)
    SceneManager.update(deltaTime)
end

function init()

    print("[CORE] Initializing")

    WindowManager.init(window)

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

    Graphics.initialize(engineIniPath)
    SceneManager.create("Main Scene")
    local camera = SceneManager.addObject("Camera", {
        name = "WindowCamera",
        transform = {
            position = {0, 8, -20},
            rotation = {-15, 0, 0},
            scale = {1, 1, 1}
        },
        fieldOfView = 60
    })
    SceneManager.setSelectedObjects({camera.id})

    local renderer = Graphics.getRenderer()
    if renderer.capabilities.mesh3D then
        _G.voxelWorld = require("Engine.Voxel.World").new()
        for z = -8, 7 do
            for x = -8, 7 do
                voxelWorld:setBlock(x, 0, z, ((x + z) % 4 == 0) and 2 or 1)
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

    print("[CORE] Creating Profiler")

    local profilerWindow = createDockableWindow(
        require("WindowConfigs.Profiler")
    )
    local sceneEditorWindow = createDockableWindow(
        require("WindowConfigs.EngineSceneEditor")
    )
    local viewportWindow = createDockableWindow(
        require("WindowConfigs.WindowCamera")
    )
    local propertiesWindow = createDockableWindow(
        require("WindowConfigs.Properties")
    )

    WindowManager.show(viewportWindow.id)
    WindowManager.show(propertiesWindow.id)

    local fileMenu = ui.Menu()
    local editMenu = ui.Menu()
    local viewMenu = ui.Menu()
    local engineMenu = ui.Menu()
    local mainMenu = ui.Menu()

    mainMenu:add("&File").submenu = fileMenu
    mainMenu:add("&Edit").submenu = editMenu
    mainMenu:add("&View").submenu = viewMenu
    mainMenu:add("&Engine").submenu = engineMenu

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

    local showConsole = viewMenu:add("Show console")
    showConsole.onClick = function()
        WindowManager.show(consoleWindow.id)
    end

    local showProfiler = viewMenu:add("Show profiler")
    showProfiler.onClick = function()
        WindowManager.show(profilerWindow.id)
    end

    local arrangeWindows = viewMenu:add("Arrange windows")
    arrangeWindows.onClick = function()
        WindowManager.requestLayout()
    end

    local showSceneEditor = viewMenu:add("Engine Scene Editor")
    showSceneEditor.onClick = function()
        WindowManager.show(sceneEditorWindow.id)
    end

    local showViewport = viewMenu:add("Viewport (WindowCamera)")
    showViewport.onClick = function()
        WindowManager.show(viewportWindow.id)
    end

    local showProperties = viewMenu:add("Properties")
    showProperties.onClick = function()
        WindowManager.show(propertiesWindow.id)
    end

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

    window.menu = mainMenu

end

function window:onResize()
    WindowManager.requestLayout()
end

function window:onClose()
    running = false
    return false
end

local previousFrame

local function updateFrame()

    local frameStart = sys.clock()
    local interval = frameStart - previousFrame
    previousFrame = frameStart

    local logicStart = sys.clock()
    updateLogic(interval / 1000)
    local logicTime = sys.clock() - logicStart

    local uiStart = sys.clock()
    ui.update()

    if not running then
        return
    end

    WindowManager.update()

    local uiTime = sys.clock() - uiStart
    Profiler.record(logicTime, uiTime, interval)

    local elapsed = sys.clock() - frameStart

    if elapsed < 16.67 then
        sleep(math.floor(16.67 - elapsed))
    end

end

local function runApplication()

    init()

    print("[CORE] Showing main window")

    window:show()

    WindowManager.updateLayout()
    previousFrame = sys.clock()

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

WindowManager.shutdown()
window:hide()
print("[CORE] Application terminated")
