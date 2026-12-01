
local ui = require "ui"
local CommandProcessor = require "Console.CommandProcessor"

local Console = {}
Console.__index = Console

function Console.new(config)

    local self = setmetatable({}, Console)

    self.config = config
    self.messages = {}
    self.views = {}
    self.keyWindows = {}
    self.commands = CommandProcessor.new(function(message)
        self:write(message)
    end)

    return self

end

function Console:registerCommand(name, callback, description)
    self.commands:register(name, callback, description)
end

function Console:registerTable(name, value)
    self.commands:registerTable(name, value)
end

function Console:execute(line)
    return self.commands:execute(line)
end

function Console:attachKeyWindow(window)

    if self.keyWindows[window] then
        return
    end

    self.keyWindows[window] = true
    local previousOnKey = window.onKey
    local owner = self

    function window:onKey(key)

        if key == "VK_RETURN" and owner.activeView then
            owner:submit(owner.activeView)
            return
        end

        if previousOnKey then
            return previousOnKey(self, key)
        end

    end

end

function Console:submit(view)

    local line = view.input.text

    if line == "" then
        return
    end

    view.input.text = ""
    self:write("> " .. line)
    self:execute(line)

end

function Console:build(parent)

    local owner = self
    local view = {}

    view.output = ui.Edit(
        parent, "", 8, 8, 300, 100
    )

    view.output.readonly = true

    view.input = ui.Entry(
        parent, "",
        8, 120, 200, 26
    )

    view.clear = ui.Button(
        parent, "Clear",
        294, 120, 60, 26
    )

    function view.input:onChange()
        owner.activeView = view
    end

    function view.clear:onClick()
        owner:clear()
    end

    function view.resize()

        local w = parent.width
        local h = parent.height

        view.output.width = math.max(1, w - 16)
        view.output.height = math.max(1, h - 48)

        view.input.y = math.max(8, h - 34)
        view.input.width = math.max(1, w - 84)

        view.clear.x = math.max(8, w - 68)
        view.clear.y = view.input.y

    end

    self.views[#self.views + 1] = view

    view.resize()

    self:refresh()

    return view

end

function Console:refresh()

    local text = table.concat(
        self.messages, "\r\n"
    )

    for _, view in ipairs(self.views) do

        if view.output.text ~= text then
            view.output.text = text
        end

    end

end

function Console:write(message)

    self.messages[#self.messages + 1] =
        tostring(message)

    if #self.messages > 1000 then
        table.remove(self.messages, 1)
    end

    self:refresh()

end

function Console:clear()

    self.messages = {}
    self:refresh()

end

return Console
