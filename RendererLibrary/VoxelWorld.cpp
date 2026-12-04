#include "VoxelWorld.h"
#include "Morton.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace RendererLibrary {
namespace {

struct VertexKey {
	std::array<int, 6> values{};

	bool operator==(const VertexKey& other) const noexcept {
		return values == other.values;
	}
};

struct VertexKeyHash {
	std::size_t operator()(const VertexKey& key) const noexcept {
		std::size_t result = 1469598103934665603ull;
		for (const int value : key.values) {
			result ^= static_cast<std::size_t>(value);
			result *= 1099511628211ull;
		}
		return result;
	}
};

struct FaceAxes {
	int u;
	int v;
};

constexpr FaceAxes Axes[] = {{1, 2}, {0, 2}, {0, 1}};
constexpr int Signs[] = {-1, 1};

std::size_t meshVertexCount(const Mesh& mesh) noexcept {
	std::size_t count = 0;
	for (const auto& batch : mesh.batches) {
		count += batch.vertices.size();
	}
	return count;
}

std::size_t meshIndexCount(const Mesh& mesh) noexcept {
	std::size_t count = 0;
	for (const auto& batch : mesh.batches) {
		count += batch.indices.size();
	}
	return count;
}

void addQuad(Mesh& mesh, std::unordered_map<std::uint16_t, std::size_t>& batchIndices,
	std::unordered_map<std::uint16_t,
		std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash>>& vertexLookups,
	std::uint16_t material, int axis, int sign, int plane, int u, int v,
	int width, int height) {
	auto found = batchIndices.find(material);
	if (found == batchIndices.end()) {
		const std::size_t index = mesh.batches.size();
		mesh.batches.push_back(MeshBatch{});
		mesh.batches.back().material = material;
		found = batchIndices.emplace(material, index).first;
	}

	auto& batch = mesh.batches[found->second];
	const std::array<std::array<int, 2>, 4> points{{
		{{u, v}}, {{u + width, v}}, {{u + width, v + height}}, {{u, v + height}}
	}};
	const bool reverse = (axis == 1 && sign > 0) || (axis != 1 && sign < 0);
	const std::array<int, 3> normal{{axis == 0 ? sign : 0,
		axis == 1 ? sign : 0, axis == 2 ? sign : 0}};
	const std::array<int, 3> normalAxes = normal;
	std::array<std::uint32_t, 4> indices{};
	auto& lookup = vertexLookups[material];

	for (std::size_t i = 0; i < points.size(); ++i) {
		const auto& point = points[reverse ? (i == 1 ? 3 : (i == 3 ? 1 : i)) : i];
		std::array<int, 3> position{};
		position[axis] = plane;
		position[Axes[axis].u] = point[0];
		position[Axes[axis].v] = point[1];
		const VertexKey key{{position[0], position[1], position[2],
			normalAxes[0], normalAxes[1], normalAxes[2]}};
		const auto existing = lookup.find(key);
		if (existing != lookup.end()) {
			indices[i] = existing->second;
			continue;
		}

		const auto vertexIndex = static_cast<std::uint32_t>(batch.vertices.size());
		Vertex vertex{};
		for (int component = 0; component < 3; ++component) {
			vertex.position[component] = static_cast<float>(position[component]);
			vertex.normal[component] = static_cast<float>(normalAxes[component]);
		}
		batch.vertices.push_back(vertex);
		lookup.emplace(key, vertexIndex);
		indices[i] = vertexIndex;
	}

	batch.indices.insert(batch.indices.end(), {
		indices[0], indices[1], indices[2], indices[0], indices[2], indices[3]
	});
	++mesh.quadCount;
}

}

bool ChunkKey::operator==(const ChunkKey& other) const noexcept {
	return x == other.x && y == other.y && z == other.z;
}

std::size_t ChunkKeyHash::operator()(const ChunkKey& key) const noexcept {
	const auto mix = [](std::uint64_t value) {
		value ^= value >> 30;
		value *= 0xbf58476d1ce4e5b9ull;
		value ^= value >> 27;
		value *= 0x94d049bb133111ebull;
		value ^= value >> 31;
		return value;
	};
	std::uint64_t mortonCode = 0;
	if (Morton3D::tryEncode(key.x, key.y, key.z, mortonCode)) {
		return static_cast<std::size_t>(mix(mortonCode));
	}
	return static_cast<std::size_t>(mix(static_cast<std::uint64_t>(key.x))
		^ (mix(static_cast<std::uint64_t>(key.y)) << 1)
		^ (mix(static_cast<std::uint64_t>(key.z)) >> 1));
}

std::size_t Mesh::vertexCount() const noexcept { return meshVertexCount(*this); }
std::size_t Mesh::indexCount() const noexcept { return meshIndexCount(*this); }

VoxelWorld::VoxelWorld() : identity_([] {
	static std::atomic<std::uint64_t> nextIdentity{1};
	return nextIdentity.fetch_add(1, std::memory_order_relaxed);
}()) {}

std::int64_t VoxelWorld::floorDiv(std::int64_t value, std::int64_t divisor) noexcept {
	const std::int64_t quotient = value / divisor;
	const std::int64_t remainder = value % divisor;
	return quotient - ((remainder != 0 && remainder < 0) ? 1 : 0);
}

std::size_t VoxelWorld::blockIndex(int x, int y, int z) noexcept {
	return static_cast<std::size_t>(x + ChunkSize * (y + ChunkSize * z));
}

std::uint16_t VoxelWorld::getBlock(std::int64_t x, std::int64_t y, std::int64_t z) const noexcept {
	const ChunkKey key{floorDiv(x, ChunkSize), floorDiv(y, ChunkSize), floorDiv(z, ChunkSize)};
	const auto found = chunks_.find(key);
	if (found == chunks_.end()) {
		return 0;
	}
	const int lx = static_cast<int>(x - key.x * ChunkSize);
	const int ly = static_cast<int>(y - key.y * ChunkSize);
	const int lz = static_cast<int>(z - key.z * ChunkSize);
	const auto index = blockIndex(lx, ly, lz);
	if ((found->second.occupancy[index / 64] & (std::uint64_t{1} << (index % 64))) == 0) {
		return 0;
	}
	return found->second.blocks[index];
}

void VoxelWorld::markDirty(Chunk* chunk) {
	if (chunk != nullptr && !chunk->queued) {
		chunk->dirty = true;
		chunk->queued = true;
		dirtyQueue_.push_back(chunk->key);
	}
}

void VoxelWorld::markBoundaryNeighbors(const ChunkKey& key, int x, int y, int z) {
	// A coarse LOD cell of size `lod` samples `lod` blocks into the adjacent chunk,
	// so an edit up to (coarsest lod - 1) blocks away from a chunk face can change
	// the neighbor's LOD meshes, not only an edit exactly on the face.
	constexpr int Reach = 1 << (LodCount - 1);
	const auto touch = [this](const ChunkKey& neighborKey) {
		const auto found = chunks_.find(neighborKey);
		if (found == chunks_.end()) return;
		// The neighbor's blocks are unchanged, but its mesh is not. Advancing the
		// revision gives the rebuilt mesh a new meshRevision; otherwise the renderer
		// would keep the stale GPU buffers because it compares meshRevision values.
		++found->second.revision;
		markDirty(&found->second);
	};
	const int local[3] = {x, y, z};
	const std::int64_t base[3] = {key.x, key.y, key.z};
	for (int axis = 0; axis < 3; ++axis) {
		if (local[axis] < Reach) {
			std::int64_t neighbor[3] = {base[0], base[1], base[2]};
			--neighbor[axis];
			touch({neighbor[0], neighbor[1], neighbor[2]});
		}
		if (local[axis] >= ChunkSize - Reach) {
			std::int64_t neighbor[3] = {base[0], base[1], base[2]};
			++neighbor[axis];
			touch({neighbor[0], neighbor[1], neighbor[2]});
		}
	}
}

bool VoxelWorld::setBlock(std::int64_t x, std::int64_t y, std::int64_t z, std::uint16_t material) {
	const ChunkKey key{floorDiv(x, ChunkSize), floorDiv(y, ChunkSize), floorDiv(z, ChunkSize)};
	auto found = chunks_.find(key);
	if (found == chunks_.end()) {
		if (material == 0) return false;
		Chunk chunk{};
		chunk.key = key;
		found = chunks_.emplace(key, std::move(chunk)).first;
		mortonOrderDirty_ = true;
	}

	const int lx = static_cast<int>(x - key.x * ChunkSize);
	const int ly = static_cast<int>(y - key.y * ChunkSize);
	const int lz = static_cast<int>(z - key.z * ChunkSize);
	auto& chunk = found->second;
	const auto index = blockIndex(lx, ly, lz);
	auto& block = chunk.blocks[index];
	if (block == material) return false;
	if (block == 0 && material != 0) {
		++chunk.blockCount;
		chunk.occupancy[index / 64] |= std::uint64_t{1} << (index % 64);
	}
	if (block != 0 && material == 0) {
		--chunk.blockCount;
		chunk.occupancy[index / 64] &= ~(std::uint64_t{1} << (index % 64));
	}
	block = material;
	++chunk.revision;
	++revision_;
	markBoundaryNeighbors(key, lx, ly, lz);

	if (chunk.blockCount == 0) {
		chunks_.erase(found);
		mortonOrderDirty_ = true;
	} else {
		markDirty(&chunk);
	}
	return true;
}

std::uint16_t VoxelWorld::sampleLodCell(std::int64_t x, std::int64_t y, std::int64_t z, int lod) const {
	std::unordered_map<std::uint16_t, unsigned> counts;
	for (int dz = 0; dz < lod; ++dz) {
		for (int dy = 0; dy < lod; ++dy) {
			for (int dx = 0; dx < lod; ++dx) {
				const auto block = getBlock(x + dx, y + dy, z + dz);
				if (block != 0) ++counts[block];
			}
		}
	}
	std::uint16_t selected = 0;
	unsigned selectedCount = 0;
	for (const auto& [material, count] : counts) {
		if (count > selectedCount || (count == selectedCount && material < selected)) {
			selected = material;
			selectedCount = count;
		}
	}
	return selected;
}

Mesh VoxelWorld::buildMesh(const Chunk& chunk, int lod) const {
	const int gridSize = ChunkSize / lod;
	const std::int64_t coarseOrigin[3] = {chunk.key.x * gridSize, chunk.key.y * gridSize,
		chunk.key.z * gridSize};
	Mesh mesh;
	std::unordered_map<std::uint16_t, std::size_t> batchIndices;
	std::unordered_map<std::uint16_t,
		std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash>> vertexLookups;

	for (int axis = 0; axis < 3; ++axis) {
		const int uAxis = Axes[axis].u;
		const int vAxis = Axes[axis].v;
		for (const int sign : Signs) {
			for (int slice = 0; slice < gridSize; ++slice) {
				std::vector<std::uint16_t> mask(static_cast<std::size_t>(gridSize * gridSize));
				for (int v = 0; v < gridSize; ++v) {
					for (int u = 0; u < gridSize; ++u) {
						std::int64_t cell[3]{};
						cell[axis] = coarseOrigin[axis] + slice;
						cell[uAxis] = coarseOrigin[uAxis] + u;
						cell[vAxis] = coarseOrigin[vAxis] + v;
						const auto material = sampleLodCell(
							cell[0] * lod, cell[1] * lod, cell[2] * lod, lod);
						if (material == 0) continue;
						const auto adjacentMaterial = sampleLodCell(
							(cell[0] + (axis == 0 ? sign : 0)) * lod,
							(cell[1] + (axis == 1 ? sign : 0)) * lod,
							(cell[2] + (axis == 2 ? sign : 0)) * lod, lod);
						if (adjacentMaterial == 0) {
							mask[static_cast<std::size_t>(v * gridSize + u)] = material;
						}
					}
				}

				for (int v = 0; v < gridSize; ++v) {
					int u = 0;
					while (u < gridSize) {
						const auto index = static_cast<std::size_t>(v * gridSize + u);
						const auto material = mask[index];
						if (material == 0) {
							++u;
							continue;
						}
						int width = 1;
						while (u + width < gridSize
							&& mask[index + static_cast<std::size_t>(width)] == material) {
							++width;
						}
						int height = 1;
						bool canGrow = true;
						while (v + height < gridSize && canGrow) {
							for (int offset = 0; offset < width; ++offset) {
								if (mask[static_cast<std::size_t>((v + height) * gridSize + u + offset)] != material) {
									canGrow = false;
									break;
								}
							}
							if (canGrow) ++height;
						}

						const int plane = static_cast<int>(slice * lod
							+ (sign > 0 ? lod : 0));
						addQuad(mesh, batchIndices, vertexLookups, material, axis, sign,
							plane, u * lod, v * lod, width * lod, height * lod);
						for (int row = 0; row < height; ++row) {
							for (int column = 0; column < width; ++column) {
								mask[static_cast<std::size_t>((v + row) * gridSize + u + column)] = 0;
							}
						}
						u += width;
					}
				}
			}
		}
	}

	return mesh;
}

std::size_t VoxelWorld::rebuildDirtyMeshes(std::size_t chunkLimit) {
	std::size_t built = 0;
	while (built < chunkLimit && dirtyHead_ < dirtyQueue_.size()) {
		const auto key = dirtyQueue_[dirtyHead_++];
		const auto found = chunks_.find(key);
		if (found == chunks_.end()) continue;
		auto& chunk = found->second;
		chunk.queued = false;
		if (!chunk.dirty) continue;
		for (int lodIndex = 0; lodIndex < LodCount; ++lodIndex) {
			chunk.lodMeshes[static_cast<std::size_t>(lodIndex)] = buildMesh(
				chunk, 1 << lodIndex);
		}
		chunk.dirty = false;
		chunk.meshRevision = chunk.revision;
		++built;
	}
	if (dirtyHead_ == dirtyQueue_.size()) {
		dirtyQueue_.clear();
		dirtyHead_ = 0;
	}
	return built;
}

std::size_t VoxelWorld::pendingMeshCount() const noexcept {
	return dirtyQueue_.size() - dirtyHead_;
}

std::size_t VoxelWorld::chunkCount() const noexcept { return chunks_.size(); }

const std::unordered_map<ChunkKey, Chunk, ChunkKeyHash>& VoxelWorld::chunks() const noexcept {
	return chunks_;
}

const std::vector<ChunkKey>& VoxelWorld::mortonOrderedChunkKeys() const {
	if (mortonOrderDirty_) {
		mortonOrderedChunkKeys_.clear();
		mortonOrderedChunkKeys_.reserve(chunks_.size());
		for (const auto& entry : chunks_) mortonOrderedChunkKeys_.push_back(entry.first);
		std::sort(mortonOrderedChunkKeys_.begin(), mortonOrderedChunkKeys_.end(),
			[](const ChunkKey& left, const ChunkKey& right) {
				std::uint64_t leftCode = 0;
				std::uint64_t rightCode = 0;
				const bool leftEncodable = Morton3D::tryEncode(left.x, left.y, left.z, leftCode);
				const bool rightEncodable = Morton3D::tryEncode(right.x, right.y, right.z, rightCode);
				if (leftEncodable != rightEncodable) return leftEncodable;
				if (leftEncodable && leftCode != rightCode) return leftCode < rightCode;
				if (left.x != right.x) return left.x < right.x;
				if (left.y != right.y) return left.y < right.y;
				return left.z < right.z;
			});
		mortonOrderDirty_ = false;
	}
	return mortonOrderedChunkKeys_;
}

const Mesh* VoxelWorld::getMesh(const ChunkKey& key, int lod) const noexcept {
	if (lod < 0 || lod >= LodCount) return nullptr;
	const auto found = chunks_.find(key);
	if (found == chunks_.end() || found->second.dirty) return nullptr;
	return &found->second.lodMeshes[static_cast<std::size_t>(lod)];
}

std::uint64_t VoxelWorld::revision() const noexcept { return revision_; }

bool VoxelWorld::castRay(const std::array<double, 3>& origin,
	const std::array<double, 3>& direction, double maxDistance, RayHit& hit) const {
	if (!std::isfinite(maxDistance) || maxDistance < 0.0) return false;
	double scale = 0.0;
	for (int axis = 0; axis < 3; ++axis) {
		if (!std::isfinite(origin[axis]) || !std::isfinite(direction[axis])) return false;
		scale = std::max(scale, std::abs(direction[axis]));
	}
	if (scale == 0.0) return false;
	std::array<double, 3> ray{};
	double lengthSquared = 0.0;
	for (int axis = 0; axis < 3; ++axis) {
		ray[axis] = direction[axis] / scale;
		lengthSquared += ray[axis] * ray[axis];
	}
	const double length = std::sqrt(lengthSquared);
	for (auto& component : ray) component /= length;

	std::array<std::int64_t, 3> cell{};
	std::array<int, 3> step{};
	std::array<double, 3> delta{};
	std::array<double, 3> next{};
	for (int axis = 0; axis < 3; ++axis) {
		cell[axis] = static_cast<std::int64_t>(std::floor(origin[axis]));
		step[axis] = ray[axis] > 0 ? 1 : (ray[axis] < 0 ? -1 : 0);
		delta[axis] = step[axis] == 0 ? std::numeric_limits<double>::infinity()
			: std::abs(1.0 / ray[axis]);
		next[axis] = step[axis] > 0
			? (static_cast<double>(cell[axis] + 1) - origin[axis]) / ray[axis]
			: (step[axis] < 0 ? (static_cast<double>(cell[axis]) - origin[axis]) / ray[axis]
				: std::numeric_limits<double>::infinity());
	}

	double distance = 0.0;
	std::array<int, 3> normal{};
	auto material = getBlock(cell[0], cell[1], cell[2]);
	if (material != 0) {
		hit = {material, cell[0], cell[1], cell[2], 0.0, normal};
		return true;
	}
	while (distance <= maxDistance) {
		int axis = 0;
		if (next[1] < next[axis]) axis = 1;
		if (next[2] < next[axis]) axis = 2;
		cell[axis] += step[axis];
		distance = next[axis];
		next[axis] += delta[axis];
		normal = {};
		normal[axis] = -step[axis];
		if (distance > maxDistance) break;
		material = getBlock(cell[0], cell[1], cell[2]);
		if (material != 0) {
			hit = {material, cell[0], cell[1], cell[2], distance, normal};
			return true;
		}
	}
	return false;
}

}
