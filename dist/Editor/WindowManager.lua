
local ui = require "ui"

local WindowManager = {}

local windows = {}
local firstWindowByType = {}
local contentResources = {}
local instanceCounts = {}
local updatedResources = {}
local order = {}
local pending = {}

local mainWindow
local layoutDirty = true
local shuttingDown = false
local raiseWindow
local activeDockedPanel

local function findWindow(id)
    return windows[id] or firstWindowByType[id]
end

local function clamp(value, minimum, maximum)

    return math.max(
        minimum,
        math.min(maximum, value)
    )

end

local function setRect(widget, x, y, w, h)

    x = math.floor(x)
    y = math.floor(y)
    w = math.max(1, math.floor(w))
    h = math.max(1, math.floor(h))

    if widget.x ~= x then
        widget.x = x
    end

    if widget.y ~= y then
        widget.y = y
    end

    if widget.width ~= w then
        widget.width = w
    end

    if widget.height ~= h then
        widget.height = h
    end

end

-- INITIALIZATION

function WindowManager.init(parent)

    mainWindow = parent
    layoutDirty = true

end

function WindowManager.requestLayout()
    layoutDirty = true
end

function WindowManager.setRaiseWindow(callback)
    assert(callback == nil or type(callback) == "function",
        "Window raise callback must be a function or nil")
    raiseWindow = callback
end

local function raiseDockedPanel(instance)
    if not raiseWindow or not instance.docked then
        return
    end
    raiseWindow(instance.panel)
end

local function raiseActiveDockedPanel()
    local instance = activeDockedPanel and windows[activeDockedPanel]
    if not instance or not instance.visible or instance.isFloating then
        instance = nil
        for index = #order, 1, -1 do
            local candidate = order[index]
            if candidate.visible and not candidate.isFloating then
                instance = candidate
                activeDockedPanel = candidate.id
                break
            end
        end
    end
    if instance then raiseDockedPanel(instance) end
end

function WindowManager.defer(callback)
    pending[#pending + 1] = callback
end

-- DOCK LAYOUT

function WindowManager.updateLayout()

    if not mainWindow then
        return
    end

    layoutDirty = false

    local x = 0
    local y = 0

    local w = math.max(1, mainWindow.width)
    local h = math.max(1, mainWindow.height)

    for _, instance in ipairs(order) do

        if instance.visible and not instance.isFloating then

            local dock = instance.config.placement.dock

            if dock == "bottom" then

                local size = math.min(
                    instance.dockHeight,
                    math.max(1, h - 60)
                )

                setRect(
                    instance.panel,
                    x, y + h - size,
                    w, size
                )

                h = math.max(1, h - size)

            elseif dock == "top" then

                local size = math.min(
                    instance.dockHeight,
                    math.max(1, h - 60)
                )

                setRect(instance.panel, x, y, w, size)

                y = y + size
                h = math.max(1, h - size)

            elseif dock == "left" then

                local size = math.min(
                    instance.dockWidth,
                    math.max(1, w - 60)
                )

                setRect(instance.panel, x, y, size, h)

                x = x + size
                w = math.max(1, w - size)

            elseif dock == "right" then

                local size = math.min(
                    instance.dockWidth,
                    math.max(1, w - 60)
                )

                setRect(
                    instance.panel,
                    x + w - size, y,
                    size, h
                )

                w = math.max(1, w - size)

            end

        end

    end

    for _, instance in ipairs(order) do

        if instance.visible
            and not instance.isFloating
            and instance.config.placement.dock == "all" then

            setRect(instance.panel, x, y, w, h)

        end

    end

    for _, instance in ipairs(order) do

        if instance.docked then
            instance.docked.resize()
        end

    end
    raiseActiveDockedPanel()

end

-- MANUAL DOCK RESIZING

function WindowManager.resizeDock(id, amount)

    local instance = findWindow(id)

    if not instance
        or instance.isFloating
        or not instance.config.behavior.resizable then

        return
    end

    local placement = instance.config.placement
    local dock = placement.dock

    if dock == "bottom" or dock == "top" then

        local minimum = placement.minHeight or 120

        local maximum = math.max(
            minimum,
            mainWindow.height - 60
        )

        instance.dockHeight = clamp(
            instance.dockHeight + amount,
            minimum,
            maximum
        )

    elseif dock == "left" or dock == "right" then

        local minimum = placement.minWidth or 160

        local maximum = math.max(
            minimum,
            mainWindow.width - 60
        )

        instance.dockWidth = clamp(
            instance.dockWidth + amount,
            minimum,
            maximum
        )

    end

    layoutDirty = true

end

-- CONTEXT MENUS

local function createMenu(instance, floating)

    local menu

    if floating then

        menu = ui.Menu(
            "Re-dock",
            "Close"
        )

        function menu:onClick(item)

            local index = item.index

            WindowManager.defer(function()

                if index == 1 then
                    WindowManager.redock(instance.id)
                else
                    WindowManager.hide(instance.id)
                end

            end)

        end

    else

        menu = ui.Menu(
            "Separate to Window",
            "Increase Dock Size",
            "Decrease Dock Size",
            "Close"
        )

        function menu:onClick(item)

            local index = item.index

            WindowManager.defer(function()

                if index == 1 then
                    WindowManager.detach(instance.id)

                elseif index == 2 then
                    WindowManager.resizeDock(
                        instance.id, 40
                    )

                elseif index == 3 then
                    WindowManager.resizeDock(
                        instance.id, -40
                    )

                elseif index == 4 then
                    WindowManager.hide(instance.id)
                end

            end)

        end

    end

    return menu

end

local function createViewMenu(instance, view)

    local menu = ui.Menu()

    local function duplicateView()

        local copy = WindowManager.createDockableWindow(
            instance.parent, instance.config
        )

        if instance.content.copyViewSettings then
            instance.content:copyViewSettings(
                view, copy.docked.view
            )
        end

    end

    local duplicateLabel = instance.typeId == "profiler"
        and "Duplicate graph" or "Duplicate window"
    local duplicate = menu:add(duplicateLabel)
    duplicate.onClick = function()
        WindowManager.defer(duplicateView)
    end

    if instance.content.addViewMenu then
        instance.content:addViewMenu(menu, view)
    end

    return menu

end

-- DOCKED INTERFACE

local function buildDocked(instance)

    print("[WINDOW] Creating docked window " .. instance.id)

    local config = instance.config
    local appearance = config.appearance
    local placement = config.placement

    local panel = ui.Panel(
        instance.parent,
        placement.x or 0,
        placement.y or 0,
        instance.dockWidth,
        instance.dockHeight
    )

    panel.bgcolor = appearance.background

    local titlebar = ui.Panel(
        panel, 0, 0, panel.width, 28
    )

    titlebar.bgcolor = appearance.titlebar

    local title = ui.Label(
        titlebar, config.title, 8, 5, 200, 20
    )

    title.fgcolor = appearance.text
    if config.chrome == false then
        titlebar:hide()
    end

    local contentTop = config.chrome == false and 0 or 28
    local container = ui.Panel(
        panel, 0, contentTop,
        panel.width,
        math.max(1, panel.height - contentTop)
    )

    container.bgcolor = appearance.background

    local closeButton
    local detachButton
    local growButton
    local shrinkButton
    local viewButton = ui.Button(
        titlebar, "View", 0, 0, 48, 28
    )

    function viewButton:onClick()
        instance.parent:popup(instance.docked.viewMenu)
    end

    if config.buttons.close then

        closeButton = ui.Button(
            titlebar, "X", 0, 0, 28, 28
        )

        function closeButton:onClick()

            WindowManager.defer(function()
                WindowManager.hide(instance.id)
            end)

        end

    end

    if config.behavior.detachable then

        detachButton = ui.Button(
            titlebar, "^", 0, 0, 28, 28
        )

        function detachButton:onClick()

            WindowManager.defer(function()
                WindowManager.detach(instance.id)
            end)

        end

    end

    if config.behavior.resizable then

        growButton = ui.Button(
            titlebar, "+", 0, 0, 28, 28
        )

        shrinkButton = ui.Button(
            titlebar, "-", 0, 0, 28, 28
        )

        function growButton:onClick()

            WindowManager.resizeDock(
                instance.id, 32
            )

        end

        function shrinkButton:onClick()

            WindowManager.resizeDock(
                instance.id, -32
            )

        end

    end

    local view = instance.content:build(container)
    view.windowInstance = instance

    if instance.content.attachKeyWindow then
        instance.content:attachKeyWindow(instance.parent)
    end

    instance.contentResource.views[#instance.contentResource.views + 1] = view

    local function resize()

        local w = panel.width
        local h = panel.height

        local contentTop = config.chrome == false and 0 or 28
        if config.chrome == false then
            titlebar:hide()
        else
            setRect(titlebar, 0, 0, w, 28)
        end

        setRect(container, 0, contentTop, w, h - contentTop)

        local right = w

        local function position(button, width)

            if button then

                width = width or 28
                right = right - width

                setRect(
                    button,
                    math.max(0, right),
                    0, width, 28
                )

            end

        end

        position(viewButton, 48)
        position(closeButton)
        position(detachButton)
        position(growButton)
        position(shrinkButton)

        title.width = math.max(1, right - 16)

        if view.resize then
            view.resize()
        end

    end

    local menu = createMenu(instance, false)
    local viewMenu = createViewMenu(instance, view)

    function panel:onContext()
        instance.parent:popup(menu)
    end

    function titlebar:onContext()
        instance.parent:popup(menu)
    end

    function title:onContext()
        instance.parent:popup(menu)
    end

    instance.panel = panel

    instance.docked = {
        panel = panel,
        titlebar = titlebar,
        title = title,
        container = container,
        view = view,
        menu = menu,
        viewMenu = viewMenu,
        viewButton = viewButton,
        resize = resize
    }

    resize()

    panel:hide()

end

-- FLOATING INTERFACE

local function buildFloating(instance)

    print("[WINDOW] Creating floating window " .. instance.id)

    local config = instance.config
    local settings = config.floating or {}

    local floating = ui.Window(
        config.title,
        settings.width or 800,
        settings.height or 400
    )

    floating.bgcolor =
        config.appearance.background

    local toolbar = ui.Panel(
        floating, 0, 0, floating.width, 28
    )

    toolbar.bgcolor =
        config.appearance.titlebar

    local redock = ui.Button(
        toolbar, "Re-dock", 4, 0, 90, 28
    )

    local viewButton = ui.Button(
        toolbar, "View", 0, 0, 48, 28
    )

    function viewButton:onClick()
        floating:popup(instance.floating.viewMenu)
    end

    function redock:onClick()

        WindowManager.defer(function()
            WindowManager.redock(instance.id)
        end)

    end

    local container = ui.Panel(
        floating, 0, 28,
        floating.width,
        math.max(1, floating.height - 28)
    )

    container.bgcolor =
        config.appearance.background

    local view = instance.content:build(container)
    view.windowInstance = instance

    if instance.content.attachKeyWindow then
        instance.content:attachKeyWindow(floating)
    end

    instance.contentResource.views[#instance.contentResource.views + 1] = view

    local resizeDirty = true

    local function resize()

        setRect(
            toolbar,
            0, 0, floating.width, 28
        )

        setRect(
            viewButton,
            math.max(0, floating.width - 48),
            0, 48, 28
        )

        setRect(
            container,
            0, 28,
            floating.width,
            floating.height - 28
        )

        if view.resize then
            view.resize()
        end

        resizeDirty = false

    end

    function floating:onResize()
        resizeDirty = true
    end

    local menu = createMenu(instance, true)
    local viewMenu = createViewMenu(instance, view)

    function floating:onContext()
        floating:popup(menu)
    end

    function toolbar:onContext()
        floating:popup(menu)
    end

    function floating:onClose()

        if shuttingDown then
            return true
        end

        WindowManager.defer(function()

            if config.behavior.closeToDock then
                WindowManager.redock(instance.id)
            else
                WindowManager.hide(instance.id)
            end

        end)

        return false

    end

    instance.floatingWindow = floating

    instance.floating = {
        window = floating,
        container = container,
        toolbar = toolbar,
        view = view,
        menu = menu,
        viewMenu = viewMenu,
        viewButton = viewButton,

        updateLayout = function()

            if resizeDirty then
                resize()
            end

        end
    }

    resize()

    floating:hide()

end

-- WINDOW FACTORY

function WindowManager.createDockableWindow(parent, config)

    assert(type(config) == "table", "Invalid config")
    assert(config.id, "Missing window ID")
    assert(config.contentClass, "Missing content class")

    local typeId = config.id
    local contentKey = config.contentKey or typeId
    local resource = contentResources[contentKey]

    if resource then
        assert(resource.contentClass == config.contentClass,
            "Window content key is already associated with a different content class")
    else
        resource = {
            contentClass = config.contentClass,
            content = config.contentClass.new(config),
            views = {},
            activeViews = {}
        }
        contentResources[contentKey] = resource
    end

    instanceCounts[typeId] = instanceCounts[typeId] or 0

    local instanceId = typeId

    if windows[instanceId] then
        repeat
            instanceCounts[typeId] = instanceCounts[typeId] + 1
            instanceId = typeId .. "#" .. instanceCounts[typeId]
        until not windows[instanceId]
    else
        instanceCounts[typeId] = 1
    end

    print("[WINDOW] Creating dockable window " .. instanceId)

    if not mainWindow then
        WindowManager.init(parent)
    end

    local instance = {

        id = instanceId,
        typeId = typeId,
        contentKey = contentKey,
        parent = parent,
        config = config,

        content = resource.content,
        contentResource = resource,

        dockWidth = config.placement.width or 400,
        dockHeight = config.placement.height or 240,

        visible = false,
        isFloating = false

    }

    print("[WINDOW] Building " .. config.id)

    buildDocked(instance)

    windows[instanceId] = instance
    firstWindowByType[typeId] = firstWindowByType[typeId] or instance
    order[#order + 1] = instance

    if config.behavior.visible ~= false then
        WindowManager.show(instanceId)
    end

    return instance

end

-- WINDOW VISIBILITY

function WindowManager.raise(id)
    local instance = findWindow(id)
    if not instance then return false end
    if not instance.isFloating then activeDockedPanel = instance.id end
    raiseDockedPanel(instance)
    return true
end

function WindowManager.show(id)

    local instance = findWindow(id)

    if not instance then
        return false
    end

    instance.visible = true

    if instance.isFloating then
        instance.floatingWindow:show()
    else
        activeDockedPanel = instance.id
        instance.panel:show()
        raiseDockedPanel(instance)
    end

    layoutDirty = true

    return true

end

function WindowManager.hide(id)

    local instance = findWindow(id)

    if not instance then
        return false
    end

    instance.visible = false
    if activeDockedPanel == instance.id then activeDockedPanel = nil end

    instance.panel:hide()

    if instance.floatingWindow then
        instance.floatingWindow:hide()
    end

    layoutDirty = true

    return true

end

-- DETACH AND RE-DOCK

function WindowManager.detach(id)

    local instance = findWindow(id)

    if not instance
        or instance.isFloating
        or not instance.config.behavior.detachable then

        return false

    end

    if not instance.floating then
        buildFloating(instance)
    end

    instance.panel:hide()

    instance.isFloating = true
    instance.visible = true

    instance.floatingWindow:show()

    layoutDirty = true

    return true

end

function WindowManager.redock(id)

    local instance = findWindow(id)

    if not instance
        or not instance.isFloating
        or not instance.config.behavior.dockable then

        return false

    end

    instance.floatingWindow:hide()

    instance.isFloating = false
    instance.visible = true
    activeDockedPanel = instance.id

    instance.panel:show()
    raiseDockedPanel(instance)

    layoutDirty = true

    return true

end

-- WINDOW UPDATES

function WindowManager.update()

    local stage = rawget(_G, "diagStage") or function() end
    local actions = pending
    pending = {}
    stage("WM: pending actions=" .. #actions)

    for _, action in ipairs(actions) do
        action()
    end

    if layoutDirty then
        stage("WM: updateLayout")
        WindowManager.updateLayout()
        stage("WM: updateLayout done")
    end

    for resource in pairs(updatedResources) do
        updatedResources[resource] = nil
    end

    for _, instance in ipairs(order) do

        if instance.visible then

            local view

            if instance.isFloating then

                instance.floating.updateLayout()

                view = instance.floating.view

            else

                view = instance.docked.view

            end

            local content = instance.content
            stage("WM: update window " .. tostring(instance.id))

            if content.updateViews then
                local resource = instance.contentResource

                if not updatedResources[resource] then
                    updatedResources[resource] = true

                    local activeViews = resource.activeViews or {}
                    resource.activeViews = activeViews

                    for i = #activeViews, 1, -1 do
                        activeViews[i] = nil
                    end

                    for _, contentView in ipairs(resource.views) do
                        if contentView.windowInstance.visible then
                            activeViews[#activeViews + 1] = contentView
                        end
                    end

                    content:updateViews(activeViews)
                end
            elseif content.update then
                content:update(view)
            end

        end

    end

end

-- PUBLIC ACCESS

function WindowManager.setTitle(id, title)
    local instance = findWindow(id)
    if not instance then return false end
    assert(type(title) == "string", "Window title must be a string")
    if instance.docked and instance.docked.title then
        instance.docked.title.text = title
    end
    return true
end

function WindowManager.getWindow(id)
    return findWindow(id)
end

function WindowManager.getWindows()
    return windows
end

function WindowManager.getConfigurations()
    local configurations = {}
    local seen = {}
    for _, instance in ipairs(order) do
        if not seen[instance.typeId] then
            seen[instance.typeId] = true
            configurations[#configurations + 1] = instance.config
        end
    end
    return configurations
end

function WindowManager.toggle(id)
    local instance = findWindow(id)
    if not instance then return false end
    if instance.visible then return WindowManager.hide(instance.id) end
    return WindowManager.show(instance.id)
end

function WindowManager.getContent(id)

    local instance = findWindow(id)

    return instance and instance.content or nil

end

-- SHUTDOWN

function WindowManager.shutdown()

    shuttingDown = true
    pending = {}

    for _, resource in pairs(contentResources) do
        if resource.content.shutdown then
            resource.content:shutdown()
        end
    end

    for _, instance in ipairs(order) do

        instance.visible = false

        instance.panel:hide()

        if instance.floatingWindow then
            instance.floatingWindow:hide()
        end

    end

end

return WindowManager
