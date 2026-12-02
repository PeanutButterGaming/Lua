
local ui = require "ui"

local Backend = require(
    "Diagnostics.Profiler"
)

local Graphics = require "Engine.Graphics"

local Profiler = {}
Profiler.__index = Profiler

local channelNames = {
    "logic",
    "ui",
    "total",
    "interval",
    "gpu"
}

function Profiler.new(config)

    local self = setmetatable({}, Profiler)

    self.config = config
    self.views = {}

    self.renderTypes = channelNames

    return self

end

function Profiler:setRenderType(view, renderType)

    assert(type(view) == "table", "Profiler view required")
    assert(type(renderType) == "string", "Render type must be a string")

    for _, availableType in ipairs(channelNames) do
        if availableType == renderType then
            view.renderType = renderType
            view.dirty = true
            view.lastRefresh = -math.huge
            return true
        end
    end

    return false

end

-- BUILD UI

function Profiler:build(parent)

    local owner = self
    local renderer = Graphics.getRenderer()
    local graphConfig = self.config.graph
    local channels = {}

    for _, name in ipairs(channelNames) do
        local configured = graphConfig.channels[name]
            or {visible = name == "gpu", color = 0x66D9C8FF}
        channels[name] = {
            visible = configured.visible,
            color = configured.color
        }
    end

    local view = {
        renderType = graphConfig.defaultChannel or "logic",
        statsCache = {},
        channels = channels,
        history = graphConfig.history,
        maxTime = graphConfig.maxTime,
        autoScale = graphConfig.autoScale,
        refreshRate = graphConfig.refreshRate,
        lastRefresh = -math.huge,
        lastPaint = -math.huge,
        dirty = true
    }

    view.graphSettings = {
        history = view.history,
        maxTime = view.maxTime,
        autoScale = view.autoScale,
        background = graphConfig.background,
        gridColor = graphConfig.gridColor,
        textColor = graphConfig.textColor,
        horizontalGridLines = graphConfig.horizontalGridLines,
        verticalGridLines = graphConfig.verticalGridLines,
        lineWidth = graphConfig.lineWidth,
        channels = channels,
        statsCache = view.statsCache,
        activeChannel = view.renderType
    }

    view.stats = ui.Label(
        parent,
        "Waiting for profiler samples...",
        8, 4, 700, 24
    )

    view.stats.fgcolor =
        self.config.appearance.text

    view.graph = renderer.createCanvas(parent)
    view.graph.x = 8
    view.graph.y = 34
    view.graph.width = 600
    view.graph.height = 140
    view.graph.bgcolor = graphConfig.background

    function view.graph:onPaint()

        local now = sys.clock()
        local interval = 1000 / view.refreshRate

        if now - view.lastPaint >= interval then
            renderer.drawGraph(self, view.graphSettings)
            view.lastPaint = now
        end

    end

    view.controls = {}

    local function button(text, callback)

        local control = ui.Button(
            parent, text, 0, 0, 110, 26
        )

        function control:onClick()

            callback()

            view.dirty = true
            view.lastRefresh = -math.huge

        end

        view.controls[#view.controls + 1] =
            control

        return control

    end

    view.channelButton = button(
        "Plot: " .. view.renderType,

        function()

            local index = 1

            for i, name in ipairs(channelNames) do
                if name == view.renderType then
                    index = i
                    break
                end
            end

            owner:setRenderType(
                view,
                channelNames[(index % #channelNames) + 1]
            )

        end
    )

    view.historyButton = button(
        "History",

        function()

            if view.history == 120 then
                view.history = 240

            elseif view.history == 240 then
                view.history = 512

            elseif view.history == 512 then
                view.history = 60

            else
                view.history = 120
            end

        end
    )

    view.scaleButton = button(
        "Auto scale",

        function()

            view.autoScale =
                not view.autoScale

        end
    )

    view.rangeButton = button(
        "16.67 ms",

        function()

            view.autoScale = false

            if view.maxTime == 16.67 then
                view.maxTime = 33.33

            elseif view.maxTime == 33.33 then
                view.maxTime = 50

            elseif view.maxTime == 50 then
                view.maxTime = 8.33

            else
                view.maxTime = 16.67
            end

        end
    )

    view.pauseButton = button(
        "Pause",

        function()

            if Backend.paused then
                Backend.resume()
            else
                Backend.pause()
            end

        end
    )

    view.clearButton = button(
        "Clear",

        function()
            Backend.clear()
        end
    )

    function view.resize()

        local w = parent.width
        local h = parent.height

        local columns = math.max(
            1,
            math.floor((w - 16) / 114)
        )

        local rows = math.ceil(
            #view.controls / columns
        )

        local controlsHeight = rows * 30 + 8

        view.stats.width = math.max(1, w - 16)

        view.graph.width = math.max(1, w - 16)

        view.graph.height = math.max(
            1,
            h - 42 - controlsHeight
        )

        for i, control in ipairs(view.controls) do

            local column = (i - 1) % columns

            local row = math.floor(
                (i - 1) / columns
            )

            control.x = 8 + column * 114

            control.y =
                38 + view.graph.height + row * 30

        end

        view.dirty = true
        view.lastRefresh = -math.huge

    end

    self.views[#self.views + 1] = view

    view.resize()

    return view

end

function Profiler:addViewMenu(menu, view)

    menu:add("")

    for _, name in ipairs(channelNames) do

        local channel = view.channels[name]
        local plotItem = menu:add("Plot only " .. name)

        plotItem.onClick = function()

            view.renderType = name

            for _, channelName in ipairs(channelNames) do
                view.channels[channelName].visible =
                    channelName == name
            end

            view.dirty = true
            view.lastRefresh = -math.huge

        end

        local toggleItem = menu:add("Show " .. name)
        toggleItem.checked = channel.visible

        toggleItem.onClick = function()
            channel.visible = not channel.visible
            toggleItem.checked = channel.visible
            view.dirty = true
            view.lastRefresh = -math.huge
        end

        local colorItem = menu:add("Change " .. name .. " color")
        colorItem.onClick = function()

            local palette = {
                0x65B9FFFF,
                0xE9B765FF,
                0x81CF9CFF,
                0xCB91FFFF,
                0xFF7185FF
            }
            local current = 1

            for index, color in ipairs(palette) do
                if color == channel.color then
                    current = index
                    break
                end
            end

            channel.color = palette[
                (current % #palette) + 1
            ]

            view.dirty = true
            view.lastRefresh = -math.huge

        end

    end

end

function Profiler:copyViewSettings(source, destination)

    destination.renderType = source.renderType
    destination.history = source.history
    destination.maxTime = source.maxTime
    destination.autoScale = source.autoScale
    destination.graphSettings.activeChannel = source.renderType

    for _, name in ipairs(channelNames) do
        destination.channels[name].visible =
            source.channels[name].visible
        destination.channels[name].color =
            source.channels[name].color
    end

    destination.dirty = true
    destination.lastRefresh = -math.huge

end

-- RENDER ACTIVE VIEW

local function getViewStats(view, channel)

    local stats = view.statsCache[channel]

    if not stats then
        stats = {}
        view.statsCache[channel] = stats
    end

    return Backend.getStats(channel, view.history, stats)

end

function Profiler:draw(view)

    local channel = view.renderType
    local stats = getViewStats(view, channel)

    local maximum = view.maxTime

    if view.autoScale then

        maximum = math.max(
            0.1,
            stats.max * 1.15
        )

    end

    view.graphSettings.history = view.history
    view.graphSettings.maxTime = maximum
    view.graphSettings.autoScale = view.autoScale
    view.graphSettings.activeChannel = channel

    local logic = getViewStats(view, "logic")
    local uiTime = getViewStats(view, "ui")
    local interval = getViewStats(view, "interval")

    local fps = 0

    if interval.average > 0 then
        fps = 1000 / interval.average
    end

    local renderer = Backend.getSample(0)
    local lightingText
    if renderer and renderer.lightingActive then
        lightingText = string.format(
            " | GPU %.2f ms | RT %.0f spp LOD %d budget %.2f | optical %.1f MB",
            renderer.gpu or 0,
            renderer.lightingSamples or 0,
            renderer.opticalLod or 0,
            renderer.lightingBudget or 1,
            (renderer.raySceneBytes or 0) / 1048576)
    else
        lightingText = string.format(" | GPU %.2f ms | Raster reference",
            renderer and renderer.gpu or 0)
    end

    view.stats.text = string.format(

        "Logic %.3f ms | UI %.3f ms | %.1f Hz | Peak %.3f ms%s",

        logic.current,
        uiTime.current,
        fps,
        stats.max,
        lightingText

    )

    view.channelButton.text =
        "Plot: " .. channel

    view.historyButton.text =
        tostring(view.history) .. " samples"

    view.scaleButton.text =
        view.autoScale and "Auto scale" or "Manual scale"

    view.rangeButton.text =
        string.format("%.2f ms", maximum)

    view.pauseButton.text =
        Backend.paused and "Resume" or "Pause"

end

-- UPDATE SCHEDULING

function Profiler:updateViews(views)

    for _, view in ipairs(views or self.views) do

        local now = sys.clock()
        local interval = 1000 / view.refreshRate

        if view.dirty or now - view.lastRefresh >= interval then
            self:draw(view)
            view.lastRefresh = now
            view.dirty = false
        end

    end

end

function Profiler:update(view)

    if view then
        self:updateViews({view})
    end

end

return Profiler
