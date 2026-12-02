
local Profiler = {}

Profiler.capacity = 512
Profiler.samples = {}
Profiler.count = 0
Profiler.head = 0
Profiler.paused = false
Profiler.active = {}

function Profiler.begin(name)
    Profiler.active[name] = sys.clock()
end

function Profiler.finish(name)

    local start = Profiler.active[name]

    if not start then
        return 0
    end

    Profiler.active[name] = nil

    return sys.clock() - start

end

function Profiler.record(logic, uiTime, interval, renderer)

    if Profiler.paused then
        return
    end

    Profiler.head =
        (Profiler.head % Profiler.capacity) + 1

    local sample = Profiler.samples[Profiler.head]

    if not sample then

        sample = {}
        Profiler.samples[Profiler.head] = sample

    end

    sample.logic = math.max(0, logic)
    sample.ui = math.max(0, uiTime)
    sample.total = sample.logic + sample.ui
    sample.interval = math.max(0, interval)
    -- Renderer measurements arrive a few frames late from GPU timestamp queries.
    sample.gpu = renderer and tonumber(renderer.gpuMs) or 0
    sample.lightingSamples = renderer and tonumber(renderer.averageSamplesPerPixel) or 0
    sample.opticalLod = renderer and tonumber(renderer.opticalLod) or 0
    sample.lightingActive = renderer and renderer.lightingActive or false
    sample.lightingBudget = renderer and tonumber(renderer.lightingBudgetScale) or 1
    sample.raySceneBytes = renderer and tonumber(renderer.raySceneBytes) or 0
    Profiler.renderer = renderer

    Profiler.count = math.min(
        Profiler.count + 1,
        Profiler.capacity
    )

end

function Profiler.getSample(offset)

    offset = offset or 0

    if offset < 0 or offset >= Profiler.count then
        return nil
    end

    local index = (
        (Profiler.head - offset - 1)
        % Profiler.capacity
    ) + 1

    return Profiler.samples[index]

end

function Profiler.getStats(channel, history, result)

    local count = math.min(
        history or Profiler.capacity,
        Profiler.count
    )

    result = result or {}
    result.min = 0
    result.max = 0
    result.average = 0
    result.current = 0

    if count == 0 then
        return result
    end

    local minimum = math.huge
    local maximum = 0
    local sum = 0
    local index = Profiler.head

    for _ = 1, count do

        local sample = Profiler.samples[index]
        local value = sample[channel] or 0

        if value < minimum then
            minimum = value
        end

        if value > maximum then
            maximum = value
        end

        sum = sum + value
        index = index - 1

        if index == 0 then
            index = Profiler.capacity
        end

    end

    result.min = minimum
    result.max = maximum
    result.average = sum / count
    result.current = Profiler.samples[Profiler.head][channel] or 0

    return result

end

function Profiler.pause()
    Profiler.paused = true
end

function Profiler.resume()
    Profiler.paused = false
end

function Profiler.clear()

    Profiler.count = 0
    Profiler.head = 0

end

return Profiler
