local json = require "json"

local GLBImporter = {}
local JSONChunkType = 0x4E4F534A
local BINChunkType = 0x004E4942

local function readU32(data, offset)
	local value = string.unpack("<I4", data, offset)
	return value
end

local function readDocument(path)
	local file, openError = io.open(path, "rb")
	assert(file, "Could not open GLB asset " .. path .. ": " .. tostring(openError))
	local contents = file:read("*a")
	local closed, closeError = file:close()
	assert(closed, "Could not close GLB asset " .. path .. ": " .. tostring(closeError))

	assert(#contents >= 20, "GLB file is truncated: " .. path)
	local magic, version, declaredLength = string.unpack("<c4I4I4", contents)
	assert(magic == "glTF" and version == 2, "Expected a glTF 2.0 binary asset: " .. path)
	assert(declaredLength == #contents, "GLB file length does not match its header: " .. path)

	local document
	local binary
	local offset = 13
	while offset <= #contents do
		assert(offset + 7 <= #contents, "Truncated GLB chunk header: " .. path)
		local chunkLength, chunkType, chunkStart = string.unpack("<I4I4", contents, offset)
		local chunkEnd = chunkStart + chunkLength - 1
		assert(chunkEnd <= #contents, "Truncated GLB chunk data: " .. path)
		local chunk = contents:sub(chunkStart, chunkEnd)
		if chunkType == JSONChunkType then
			local jsonText = chunk:gsub("%s+$", "")
			local decoded, result = pcall(json.decode, jsonText)
			assert(decoded, "Could not decode GLB scene JSON: " .. tostring(result))
			document = result
		elseif chunkType == BINChunkType then
			binary = chunk
		end
		offset = chunkEnd + 1
	end

	assert(type(document) == "table", "GLB has no JSON scene chunk: " .. path)
	assert(type(binary) == "string", "GLB has no binary geometry chunk: " .. path)
	return document, binary
end

local function composeNodeTransform(node, parentTransform)
	if node.matrix then
		assert(not node.translation and not node.rotation and not node.scale,
			"GLB node cannot combine matrix and TRS transforms")
		assert(#node.matrix == 16, "GLB node matrix must contain 16 values")
		local matrix = node.matrix
		return function(x, y, z)
			local tx = matrix[1] * x + matrix[5] * y + matrix[9] * z + matrix[13]
			local ty = matrix[2] * x + matrix[6] * y + matrix[10] * z + matrix[14]
			local tz = matrix[3] * x + matrix[7] * y + matrix[11] * z + matrix[15]
			if parentTransform then return parentTransform(tx, ty, tz) end
			return tx, ty, tz
		end
	end
	local translation = node.translation or {0, 0, 0}
	local scale = node.scale or {1, 1, 1}
	local rotation = node.rotation or {0, 0, 0, 1}
	local qx, qy, qz, qw = rotation[1], rotation[2], rotation[3], rotation[4]

	return function(x, y, z)
		x, y, z = x * scale[1], y * scale[2], z * scale[3]
		local xx, yy, zz = qx * qx, qy * qy, qz * qz
		local xy, xz, yz = qx * qy, qx * qz, qy * qz
		local wx, wy, wz = qw * qx, qw * qy, qw * qz
		local tx = (1 - 2 * (yy + zz)) * x + 2 * (xy - wz) * y
			+ 2 * (xz + wy) * z + translation[1]
		local ty = 2 * (xy + wz) * x + (1 - 2 * (xx + zz)) * y
			+ 2 * (yz - wx) * z + translation[2]
		local tz = 2 * (xz - wy) * x + 2 * (yz + wx) * y
			+ (1 - 2 * (xx + yy)) * z + translation[3]
		if parentTransform then
			return parentTransform(tx, ty, tz)
		end
		return tx, ty, tz
	end
end

local function accessorElement(document, binary, accessorIndex, elementIndex, componentCount)
	local accessor = assert(document.accessors[accessorIndex + 1], "GLB references a missing accessor")
	assert(not accessor.sparse, "Sparse GLB accessors are not supported by the voxel loader")
	assert(type(accessor.bufferView) == "number", "GLB accessor has no supported buffer view")
	local view = assert(document.bufferViews[accessor.bufferView + 1], "GLB accessor references a missing buffer view")
	assert(type(view.byteLength) == "number" and view.byteLength >= 0,
		"GLB buffer view has an invalid byte length")
	assert((view.buffer or 0) == 0, "GLB accessor references an unsupported buffer")
	local componentFormats = {[5121] = "<I1", [5123] = "<I2", [5125] = "<I4", [5126] = "<f"}
	local format = assert(componentFormats[accessor.componentType], "Unsupported GLB accessor component type")
	local componentBytes = ({[5121] = 1, [5123] = 2, [5125] = 4, [5126] = 4})[accessor.componentType]
	local packedSize = componentBytes * componentCount
	local stride = view.byteStride or packedSize
	assert(stride >= packedSize, "GLB buffer view stride is smaller than its accessor element")
	local relativeOffset = (accessor.byteOffset or 0) + elementIndex * stride
	assert(relativeOffset >= 0 and relativeOffset + packedSize <= view.byteLength,
		"GLB accessor extends beyond its buffer view")
	local offset = (view.byteOffset or 0) + relativeOffset
	assert(offset + packedSize <= #binary, "GLB accessor extends beyond its binary data")
	local values = {}
	for component = 1, componentCount do
		values[component] = string.unpack(format, binary, offset + (component - 1) * componentBytes + 1)
	end
	return values
end

local function triangleIntersectsBox(triangle, center, half)
	local vertices = {}
	for vertex = 1, 3 do
		vertices[vertex] = {
			triangle[vertex][1] - center[1],
			triangle[vertex][2] - center[2],
			triangle[vertex][3] - center[3]
		}
	end
	local edges = {}
	for edge = 1, 3 do
		local nextVertex = edge % 3 + 1
		edges[edge] = {
			vertices[nextVertex][1] - vertices[edge][1],
			vertices[nextVertex][2] - vertices[edge][2],
			vertices[nextVertex][3] - vertices[edge][3]
		}
	end
	local axes = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}
	local function cross(first, second)
		return {first[2] * second[3] - first[3] * second[2],
			first[3] * second[1] - first[1] * second[3],
			first[1] * second[2] - first[2] * second[1]}
	end
	axes[#axes + 1] = cross(edges[1], edges[2])
	for _, edge in ipairs(edges) do
		axes[#axes + 1] = cross(edge, {1, 0, 0})
		axes[#axes + 1] = cross(edge, {0, 1, 0})
		axes[#axes + 1] = cross(edge, {0, 0, 1})
	end
	for _, axis in ipairs(axes) do
		local p1 = vertices[1][1] * axis[1] + vertices[1][2] * axis[2] + vertices[1][3] * axis[3]
		local p2 = vertices[2][1] * axis[1] + vertices[2][2] * axis[2] + vertices[2][3] * axis[3]
		local p3 = vertices[3][1] * axis[1] + vertices[3][2] * axis[2] + vertices[3][3] * axis[3]
		local radius = half * (math.abs(axis[1]) + math.abs(axis[2]) + math.abs(axis[3]))
		if math.min(p1, p2, p3) > radius or math.max(p1, p2, p3) < -radius then
			return false
		end
	end
	return true
end

local function voxelizePrimitive(world, document, binary, primitive, transform, voxelScale, onProgress)
	assert(primitive.mode == nil or primitive.mode == 4, "Only GLB triangle-list primitives can be voxelized")
	local positionIndex = primitive.attributes and primitive.attributes.POSITION
	assert(type(positionIndex) == "number", "GLB mesh primitive has no POSITION accessor")
	local positionAccessor = assert(document.accessors[positionIndex + 1], "GLB POSITION accessor is missing")
	assert(positionAccessor.type == "VEC3" and positionAccessor.componentType == 5126,
		"GLB POSITION accessor must contain FLOAT VEC3 values")
	local vertexCount = positionAccessor.count
	assert(type(vertexCount) == "number" and vertexCount >= 3
		and vertexCount == math.floor(vertexCount), "GLB mesh has an invalid vertex count")
	local indices = {}
	if primitive.indices ~= nil then
		local indexAccessor = assert(document.accessors[primitive.indices + 1], "GLB index accessor is missing")
		assert(indexAccessor.type == "SCALAR", "GLB index accessor must be SCALAR")
		assert(indexAccessor.componentType == 5121 or indexAccessor.componentType == 5123
			or indexAccessor.componentType == 5125, "GLB indices must use unsigned integer components")
		assert(type(indexAccessor.count) == "number" and indexAccessor.count >= 3,
			"GLB index accessor has an invalid element count")
		for index = 0, indexAccessor.count - 1 do
			indices[#indices + 1] = accessorElement(document, binary, primitive.indices, index, 1)[1]
		end
	else
		for index = 0, vertexCount - 1 do indices[#indices + 1] = index end
	end
	assert(#indices >= 3 and #indices % 3 == 0, "GLB triangle index count must be divisible by three")
	local vertices = {}
	for index = 0, vertexCount - 1 do
		local point = accessorElement(document, binary, positionIndex, index, 3)
		for component = 1, 3 do
			assert(point[component] == point[component]
				and math.abs(point[component]) < math.huge,
				"GLB position contains a non-finite coordinate")
		end
		local x, y, z = transform(point[1], point[2], point[3])
		assert(math.abs(x) < math.huge and math.abs(y) < math.huge and math.abs(z) < math.huge,
			"GLB node transform produced a non-finite coordinate")
		vertices[index + 1] = {x, y, z}
	end

	local material = (primitive.material or 0) + 1
	local changed = 0
	local candidateCount = 0
	local triangleCount = #indices / 3
	for triangleIndex = 1, #indices, 3 do
		local triangle = {vertices[indices[triangleIndex] + 1],
			vertices[indices[triangleIndex + 1] + 1], vertices[indices[triangleIndex + 2] + 1]}
		for vertex = 1, 3 do
			assert(triangle[vertex], "GLB triangle index exceeds POSITION accessor count")
		end
		local minimum = {math.huge, math.huge, math.huge}
		local maximum = {-math.huge, -math.huge, -math.huge}
		for axis = 1, 3 do
			for vertex = 1, 3 do
				minimum[axis] = math.min(minimum[axis], triangle[vertex][axis])
				maximum[axis] = math.max(maximum[axis], triangle[vertex][axis])
			end
		end
		local first, last = {}, {}
		for axis = 1, 3 do
			first[axis] = math.floor(minimum[axis] / voxelScale)
			last[axis] = math.floor(maximum[axis] / voxelScale)
		end
		local candidates = (last[1] - first[1] + 1) * (last[2] - first[2] + 1)
			* (last[3] - first[3] + 1)
		candidateCount = candidateCount + candidates
		assert(candidateCount <= 10000000,
			"GLB primitive exceeds the 10-million triangle/voxel test limit; increase voxel size")
		for z = first[3], last[3] do
			for y = first[2], last[2] do
				for x = first[1], last[1] do
					local center = {(x + 0.5) * voxelScale, (y + 0.5) * voxelScale, (z + 0.5) * voxelScale}
					if triangleIntersectsBox(triangle, center, voxelScale * 0.5)
						and world:setBlock(x, y, z, material) then
						changed = changed + 1
					end
				end
			end
		end
		local triangleNumber = (triangleIndex + 2) / 3
		if onProgress and triangleNumber % 100 == 1 then
			onProgress("Voxelizing triangles", triangleNumber / triangleCount)
		end
	end
	return changed
end

local function voxelizeNode(world, document, binary, nodeIndex, parentTransform, voxelScale, statistics, onProgress)
	local node = document.nodes[nodeIndex]
	assert(node, "GLB scene references a missing node")
	local transform = composeNodeTransform(node, parentTransform)
	if node.mesh ~= nil then
		local mesh = document.meshes[node.mesh + 1]
		assert(mesh and type(mesh.primitives) == "table", "GLB node references a missing mesh")
		for _, primitive in ipairs(mesh.primitives) do
			statistics.voxelCount = statistics.voxelCount
				+ voxelizePrimitive(world, document, binary, primitive, transform, voxelScale, onProgress)
			statistics.primitiveCount = statistics.primitiveCount + 1
		end
		statistics.meshNodeCount = statistics.meshNodeCount + 1
	end
	for _, childIndex in ipairs(node.children or {}) do
		voxelizeNode(world, document, binary, childIndex + 1, transform, voxelScale, statistics, onProgress)
	end
end

function GLBImporter.voxelize(world, path, voxelScale, onProgress)
	assert(world ~= nil, "Voxel world is required")
	assert(type(path) == "string" and path ~= "", "GLB asset path is required")
	assert(type(voxelScale) == "number" and voxelScale > 0
		and voxelScale < math.huge, "Voxel scale must be a positive finite number")

	local document, binary = readDocument(path)
	assert(#binary > 0, "GLB binary geometry chunk is empty")
	local scene = document.scenes and document.scenes[(document.scene or 0) + 1]
	assert(scene and type(scene.nodes) == "table", "GLB has no active scene node list")
	local statistics = {meshNodeCount = 0, primitiveCount = 0, voxelCount = 0}
	for nodeNumber, nodeIndex in ipairs(scene.nodes) do
		voxelizeNode(world, document, binary, nodeIndex + 1, nil, voxelScale, statistics, onProgress)
		if onProgress then onProgress("Voxelizing scene nodes", nodeNumber / #scene.nodes) end
	end
	assert(statistics.meshNodeCount > 0 and statistics.voxelCount > 0,
		"GLB scene contained no voxelizable mesh geometry")
	return statistics
end

return GLBImporter
