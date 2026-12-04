#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace RendererLibrary {

inline constexpr int ChunkSize = 16;
inline constexpr int LodCount = 4;

struct ChunkKey {
	std::int64_t x{};
	std::int64_t y{};
	std::int64_t z{};

	bool operator==(const ChunkKey& other) const noexcept;
};

struct ChunkKeyHash {
	std::size_t operator()(const ChunkKey& key) const noexcept;
};

struct Vertex {
	float position[3]{};
	float normal[3]{};
};

struct MeshBatch {
	std::uint16_t material{};
	std::vector<Vertex> vertices;
	std::vector<std::uint32_t> indices;
};

struct Mesh {
	std::vector<MeshBatch> batches;
	std::size_t quadCount{};

	std::size_t vertexCount() const noexcept;
	std::size_t indexCount() const noexcept;
};

struct Chunk {
	ChunkKey key;
	std::array<std::uint16_t, ChunkSize * ChunkSize * ChunkSize> blocks{};
	std::array<std::uint64_t, ChunkSize * ChunkSize * ChunkSize / 64> occupancy{};
	std::array<Mesh, LodCount> lodMeshes;
	std::uint64_t revision{};
	std::uint64_t meshRevision{};
	bool dirty{true};
	bool queued{};
	std::size_t blockCount{};
};

struct RayHit {
	std::uint16_t material{};
	std::int64_t x{};
	std::int64_t y{};
	std::int64_t z{};
	double distance{};
	std::array<int, 3> normal{};
};

class VoxelWorld {
public:
	VoxelWorld();
	VoxelWorld(const VoxelWorld&) = delete;
	VoxelWorld& operator=(const VoxelWorld&) = delete;
	std::uint64_t identity() const noexcept { return identity_; }
	bool setBlock(std::int64_t x, std::int64_t y, std::int64_t z, std::uint16_t material);
	std::uint16_t getBlock(std::int64_t x, std::int64_t y, std::int64_t z) const noexcept;
	std::size_t rebuildDirtyMeshes(std::size_t chunkLimit = 4);
	std::size_t pendingMeshCount() const noexcept;
	std::size_t chunkCount() const noexcept;
	const std::unordered_map<ChunkKey, Chunk, ChunkKeyHash>& chunks() const noexcept;
	const std::vector<ChunkKey>& mortonOrderedChunkKeys() const;
	const Mesh* getMesh(const ChunkKey& key, int lod) const noexcept;
	std::uint64_t revision() const noexcept;
	bool castRay(const std::array<double, 3>& origin,
		const std::array<double, 3>& direction, double maxDistance, RayHit& hit) const;

private:
	static std::int64_t floorDiv(std::int64_t value, std::int64_t divisor) noexcept;
	static std::size_t blockIndex(int x, int y, int z) noexcept;
	void markDirty(Chunk* chunk);
	void markBoundaryNeighbors(const ChunkKey& key, int x, int y, int z);
	std::uint16_t sampleLodCell(std::int64_t x, std::int64_t y, std::int64_t z, int lod) const;
	Mesh buildMesh(const Chunk& chunk, int lod) const;

	std::unordered_map<ChunkKey, Chunk, ChunkKeyHash> chunks_;
	std::vector<ChunkKey> dirtyQueue_;
	std::size_t dirtyHead_{};
	mutable std::vector<ChunkKey> mortonOrderedChunkKeys_;
	mutable bool mortonOrderDirty_{true};
	std::uint64_t revision_{};
	const std::uint64_t identity_;
};

}
