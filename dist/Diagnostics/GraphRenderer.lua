
local Profiler = require("Diagnostics.Profiler")

local GraphRenderer = {}
local channelOrder = {
    "logic",
    "ui",
    "total",
    "interval"
}

function GraphRenderer.draw(canvas, settings)

    local width = canvas.width
    local height = canvas.height

    local left = 48
    local right = width - 12
    local top = 12
    local bottom = height - 25

    if right <= left or bottom <= top then
        return
    end

    local graphWidth = right - left
    local graphHeight = bottom - top

    local maximum = settings.maxTime

    -- Automatic vertical scaling

    if settings.autoScale then

        maximum = 1

        for name, channel in pairs(
            settings.channels
        ) do

            if channel.visible then

                local statsCache = settings.statsCache
                local stats = statsCache and statsCache[name]

                if not stats and statsCache then
                    stats = {}
                    statsCache[name] = stats
                end

                stats = Profiler.getStats(
                    name, settings.history, stats
                )

                maximum = math.max(
                    maximum, stats.max * 1.15
                )

            end

        end

    end

    maximum = math.max(maximum, 0.001)

    canvas:begin()
    canvas:clear(settings.background)

    -- Horizontal grid

    local horizontalGridLines = math.max(
        1, settings.horizontalGridLines or 4
    )

    for i = 0, horizontalGridLines do

        local fraction =
            i / horizontalGridLines

        local y =
            bottom - fraction * graphHeight

        canvas:line(
            left, y, right, y,
            settings.gridColor, 1
        )

        canvas:print(
            string.format(
                "%.1f", maximum * fraction
            ),
            2, y - 7,
            settings.textColor
        )

    end

    -- Vertical grid

    local verticalGridLines = math.max(
        1, settings.verticalGridLines or 6
    )

    for i = 0, verticalGridLines do

        local x = left + graphWidth *
            (i / verticalGridLines)

        canvas:line(
            x, top, x, bottom,
            settings.gridColor, 1
        )

    end

    -- Graph channels

    local count = math.min(
        Profiler.count,
        settings.history
    )

    local step = graphWidth /
        math.max(1, settings.history - 1)

    for _, name in ipairs(channelOrder) do

        local channel = settings.channels[name]

        if channel and channel.visible then

            local lineWidth = settings.lineWidth or 1.5

            if name == settings.activeChannel then
                lineWidth = lineWidth + 1
            end

            local lastX
            local lastY

            for i = count - 1, 0, -1 do

                local sample =
                    Profiler.getSample(i)

                local value =
                    sample[name] or 0

                local x = right - i * step

                local normalized = math.min(
                    1,
                    math.max(0, value / maximum)
                )

                local y = bottom -
                    normalized * graphHeight

                if lastX then

                    canvas:line(
                        lastX, lastY,
                        x, y,
                        channel.color,
                        lineWidth
                    )

                end

                lastX = x
                lastY = y

            end

        end

    end

    canvas:print(
        "Milliseconds",
        left, bottom + 5,
        settings.textColor
    )

    canvas:flip()

end

return GraphRenderer
