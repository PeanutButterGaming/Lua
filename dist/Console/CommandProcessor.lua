local CommandProcessor = {}
CommandProcessor.__index = CommandProcessor

local blockedRoots = {
	collectgarbage = true,
	debug = true,
	dofile = true,
	io = true,
	load = true,
	loadfile = true,
	os = true,
	package = true,
	rawset = true,
	require = true,
	setmetatable = true
}

local function tokenize(text)

	local tokens = {}
	local current = {}
	local quote
	local escaped = false
	local depth = 0

	local function finish()
		if #current > 0 then
			tokens[#tokens + 1] = table.concat(current)
			current = {}
		end
	end

	for i = 1, #text do

		local character = text:sub(i, i)

		if quote then

			if escaped then
				current[#current + 1] = character
				escaped = false
			elseif character == "\\" then
				escaped = true
			elseif character == quote then
				quote = nil
			else
				current[#current + 1] = character
			end

		elseif character == "'" or character == '"' then
			quote = character
		elseif character == "(" then
			depth = depth + 1
			current[#current + 1] = character
		elseif character == ")" then
			depth = math.max(0, depth - 1)
			current[#current + 1] = character
		elseif character:match("%s") and depth == 0 then
			finish()
		else
			current[#current + 1] = character
		end

	end

	if escaped then
		current[#current + 1] = "\\"
	end

	if quote then
		error("Unclosed quote in command")
	end

	finish()
	return tokens

end

local function argumentValue(token)

	local number = tonumber(token)

	if number ~= nil then
		return number
	elseif token == "true" then
		return true
	elseif token == "false" then
		return false
	elseif token == "nil" then
		return nil
	end

	if token:sub(1, 1) == "-" then
		return token:sub(2)
	end

	return token

end

local function pathParts(path)

	path = path:gsub("%(", "."):gsub("%)", "")

	local parts = {}

	for part in path:gmatch("[^%.]+") do
		parts[#parts + 1] = part
	end

	return parts

end

local function resolvePath(path)

	local parts = pathParts(path)

	if #parts == 0 or blockedRoots[parts[1]] then
		return nil
	end

	local module = package.loaded[path]

	if module ~= nil then
		return module
	end

	local value = rawget(_G, parts[1])

	if value == nil then
		return nil
	end

	for i = 2, #parts do

		if type(value) == "table" then
			value = rawget(value, parts[i])
		else
			local ok, member = pcall(function()
				return value[parts[i]]
			end)

			if not ok then
				return nil
			end

			value = member
		end

		if value == nil then
			return nil
		end

	end

	return value

end

local function scalar(value)

	if type(value) == "string" then
		return string.format("%q", value)
	elseif type(value) == "table" then
		return "{...}"
	else
		return tostring(value)
	end

end

local function tableText(value, seen)

	if seen[value] then
		return "<cycle>"
	end

	seen[value] = true

	local keys = {}

	for key in pairs(value) do
		keys[#keys + 1] = key
	end

	table.sort(keys, function(a, b)
		return tostring(a) < tostring(b)
	end)

	local entries = {}

	for _, key in ipairs(keys) do

		local keyText

		if type(key) == "string" and key:match("^[%a_][%w_]*$") then
			keyText = key
		else
			keyText = "[" .. scalar(key) .. "]"
		end

		local item = value[key]
		local valueText

		if type(item) == "table" then
			valueText = tableText(item, seen)
		else
			valueText = scalar(item)
		end

		entries[#entries + 1] = keyText .. "=" .. valueText

	end

	seen[value] = nil
	return table.concat(entries, ",")

end

function CommandProcessor.new(write)

	assert(type(write) == "function", "Command output callback required")

	return setmetatable({
		write = write,
		registered = {},
		tables = {}
	}, CommandProcessor)

end

function CommandProcessor:registerTable(name, value)

	assert(type(name) == "string" and name:match("^[%w_%.]+$"), "Invalid table name")
	assert(type(value) == "table", "Only tables can be exposed")

	self.tables[name] = value

end

function CommandProcessor:register(name, callback, description)

	assert(type(name) == "string" and name:match("^[%w_%.]+$"), "Invalid command name")
	assert(type(callback) == "function", "Command handler must be a function")

	self.registered[name] = {
		callback = callback,
		description = description or "Registered command"
	}

end

function CommandProcessor:resolveTable(path)

	if path:sub(1, 1) == "-" then
		path = path:sub(2)
	end

	local registeredPath = path:gsub("%(", "."):gsub("%)", "")
	local value = self.tables[registeredPath] or resolvePath(path)

	if type(value) ~= "table" then
		error("No public table found at '" .. path .. "'")
	end

	return value

end

function CommandProcessor:lookup(path)

	local value = self:resolveTable(path)
	self.write(tableText(value, {}))

end

local function callHandler(callback, args)
	return callback(table.unpack(args, 1, args.n))
end

function CommandProcessor:execute(line)

	local ok, result = xpcall(function()

		local text = line:gsub("^%s+", ""):gsub("%s+$", "")

		if text:sub(1, 1) ~= "/" then
			error("Commands must start with '/'")
		end

		local tokens = tokenize(text:sub(2))
		local name = table.remove(tokens, 1)

		if not name or name == "" then
			error("Enter a command name")
		end

		local args = {n = #tokens}

		for i, token in ipairs(tokens) do
			args[i] = argumentValue(token)
		end

		if name == "tableLook" then
			if #args ~= 1 or type(args[1]) ~= "string" then
				error("Usage: /tableLook -table(path)")
			end

			self:lookup(args[1])
			return
		end

		local registered = self.registered[name]
		local callback

		if registered then
			callback = registered.callback
		else
			local target = resolvePath(name)

			if type(target) == "table" and #args > 0 then
				local memberName = tostring(args[1])
				local member = rawget(target, memberName)

				if type(member) == "function" then
					callback = member

					for i = 1, args.n - 1 do
						args[i] = args[i + 1]
					end

					args[args.n] = nil
					args.n = args.n - 1
				end
			elseif type(target) == "function" then
				callback = target
			end

		end

		if type(callback) ~= "function" then
			error("No public function or registered commandExecute handler named '" .. name .. "'")
		end

		return callHandler(callback, args)

	end, function(err)
		return debug.traceback(tostring(err), 2)
	end)

	if not ok then
		self.write("[ERROR] " .. tostring(result))
		return false
	end

	if type(result) == "string" or type(result) == "number" or type(result) == "boolean" then
		self.write(tostring(result))
	end

	return true

end

return CommandProcessor
