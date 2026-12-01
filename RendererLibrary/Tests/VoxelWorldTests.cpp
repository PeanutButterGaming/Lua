#include "../VoxelWorld.h"

#include <cassert>
#include <cstdint>
#include <iostream>

using RendererLibrary::ChunkKey;
using RendererLibrary::ChunkSize;
using RendererLibrary::Mesh;
using RendererLibrary::RayHit;
using RendererLibrary::VoxelWorld;

int main() {
	{
		VoxelWorld world;
		for (int z = 0; z < ChunkSize; ++z) {
			for (int y = 0; y < ChunkSize; ++y) {
				for (int x = 0; x < ChunkSize; ++x) {
					world.setBlock(x, y, z, 1);
				}
			}
		}
		assert(world.chunkCount() == 1);
		assert(world.rebuildDirtyMeshes(1) == 1);
		const auto* mesh = world.getMesh(ChunkKey{0, 0, 0}, 0);
		assert(mesh != nullptr);
		assert(mesh->quadCount == 6);
		assert(mesh->vertexCount() == 24);
		assert(mesh->indexCount() == 36);
		for (int lod = 1; lod < 4; ++lod) {
			const auto* reduced = world.getMesh(ChunkKey{0, 0, 0}, lod);
			assert(reduced != nullptr && reduced->quadCount == 6);
		}
	}

	{
		VoxelWorld world;
		world.setBlock(0, 0, 0, 7);
		world.setBlock(1, 0, 0, 7);
		world.rebuildDirtyMeshes(1);
		const auto* mesh = world.getMesh(ChunkKey{0, 0, 0}, 0);
		assert(mesh != nullptr && mesh->quadCount == 6);
		assert(mesh->indexCount() == 36);
	}

	{
		VoxelWorld world;
		world.setBlock(15, 4, 4, 1);
		world.setBlock(16, 4, 4, 1);
		assert(world.rebuildDirtyMeshes(2) == 2);
		const auto* left = world.getMesh(ChunkKey{0, 0, 0}, 0);
		const auto* right = world.getMesh(ChunkKey{1, 0, 0}, 0);
		assert(left != nullptr && left->quadCount == 5);
		assert(right != nullptr && right->quadCount == 5);
		world.setBlock(16, 4, 4, 0);
		assert(world.pendingMeshCount() == 1);
		assert(world.rebuildDirtyMeshes(1) == 1);
		left = world.getMesh(ChunkKey{0, 0, 0}, 0);
		assert(left != nullptr && left->quadCount == 6);
	}

	{
		VoxelWorld world;
		world.setBlock(-1, 0, 0, 3);
		assert(world.getBlock(-1, 0, 0) == 3);
		assert(world.getBlock(0, 0, 0) == 0);
		RayHit hit{};
		assert(world.castRay({-3.0, 0.5, 0.5}, {1.0, 0.0, 0.0}, 4.0, hit));
		assert(hit.material == 3 && hit.x == -1 && hit.distance == 2.0);
		assert(!world.castRay({-3.0, 0.5, 0.5}, {0.0, 0.0, 0.0}, 4.0, hit));
	}

	std::cout << "C++ voxel meshing, shared vertices, LOD and raycast checks passed\n";
	return 0;
}
