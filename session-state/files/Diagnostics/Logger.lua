local Logger = {}

local nativeWrite = io and io.write
local sink
local pending = {}
local installed = false

local function format(...)

	local values = {}

	for i = 1, select("#", ...) do
		values[i] = tostring(select(i, ...))
	end

	return table.concat(values, "\t")

end

local function emit(level, ...)

	local message = format(...)
	local line = "[" .. level .. "] " .. message

	if sink then
		sink:write(line)
	else
		pending[#pending + 1] = line
	end

end

function Logger.info(...)
	emit("INFO", ...)
end

function Logger.warn(...)
	emit("WARN", ...)
end

function Logger.error(...)
	emit("ERROR", ...)
end

function Logger.install()

	if installed then
		return
	end

	installed = true
	_G.print = Logger.info
	_G.warn = Logger.warn
	_G.log = Logger.info
	_G.logWarning = Logger.warn
	_G.logError = Logger.error

	if nativeWrite then
		io.write = function(...)
			Logger.info(...)
			return nativeWrite(...)
		end
	end

end

function Logger.setSink(console)

	sink = console

	for _, line in ipairs(pending) do
		sink:write(line)
	end

	pending = {}

end

return Logger
