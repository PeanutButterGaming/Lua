#include "../VoxelWorld.h"
#include "../Morton.h"
#include "../RenderingPhysics.h"
#include "../Spacetime.h"

#include <cassert>
#include <cmath>
#include <complex>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>

using RendererLibrary::ChunkKey;
using RendererLibrary::ChunkSize;
using RendererLibrary::Mesh;
using RendererLibrary::RayHit;
using RendererLibrary::VoxelWorld;

int main() {
	{
		const std::int64_t coordinates[][3] = {
			{0, 0, 0}, {-1, 0, 1}, {RendererLibrary::Morton3D::MinimumCoordinate,
				RendererLibrary::Morton3D::MaximumCoordinate, 17},
			{RendererLibrary::Morton3D::MaximumCoordinate,
				RendererLibrary::Morton3D::MinimumCoordinate, -29}
		};
		for (const auto& coordinate : coordinates) {
			std::int64_t x = 0, y = 0, z = 0;
			RendererLibrary::Morton3D::decode(
				RendererLibrary::Morton3D::encode(coordinate[0], coordinate[1], coordinate[2]),
				x, y, z);
			assert(x == coordinate[0] && y == coordinate[1] && z == coordinate[2]);
		}
		std::uint64_t ignored = 0;
		assert(!RendererLibrary::Morton3D::tryEncode(
			RendererLibrary::Morton3D::MaximumCoordinate + 1, 0, 0, ignored));
	}

	{
		using namespace RendererLibrary::RenderingPhysics::Spacetime;
		const MinkowskiMetric flat;
		const Position origin{0.0, 0.0, 0.0, 0.0};
		const FourVector nullTangent{1.0, 1.0, 0.0, 0.0};
		assert(std::abs(nullConstraint(flat, origin, nullTangent)) < 1.0e-15);
		assert(inverseMetric(flat.evaluate(origin))[0][0] == -1.0);
		const auto flatConnection = christoffelSymbols(flat, origin);
		for (const auto& upper : flatConnection) {
			for (const auto& first : upper) {
				for (const double value : first) assert(value == 0.0);
			}
		}
		const std::array<double, 4> oneSecondTimelike{
			RendererLibrary::RenderingPhysics::PhysicalConstants::SpeedOfLight, 0.0, 0.0, 0.0};
		assert(std::abs(properTimeSeconds(flat.evaluate(origin), oneSecondTimelike) - 1.0) < 1.0e-15);

		constexpr double mass = 1.0e30;
		const SchwarzschildMetric schwarzschild(mass);
		const double rg = RendererLibrary::RenderingPhysics::PhysicalConstants::GravitationalConstant
			* mass / std::pow(RendererLibrary::RenderingPhysics::PhysicalConstants::SpeedOfLight, 2.0);
		assert(std::abs(schwarzschild.gravitationalRadiusMetres() / rg - 1.0) < 1.0e-15);
		assert(schwarzschild.eventHorizonRadiusMetres() == 2.0 * rg);
		assert(schwarzschild.photonSphereRadiusMetres() == 3.0 * rg);
		assert(std::abs(schwarzschild.criticalImpactParameterMetres()
			/ (3.0 * std::sqrt(3.0) * rg) - 1.0) < 1.0e-15);
		const Position exterior{0.0, 4.0 * rg, Pi / 2.0, 0.0};
		assert(std::abs(schwarzschild.evaluate(exterior)[0][0] + 0.5) < 1.0e-15);
		assert(std::abs(christoffelSymbols(schwarzschild, exterior)[1][0][0]
			- 1.0 / (32.0 * rg)) < 1.0e-15);
		bool rejectedHorizonCoordinate = false;
		try {
			schwarzschild.evaluate({0.0, 2.0 * rg, Pi / 2.0, 0.0});
		} catch (const std::domain_error&) {
			rejectedHorizonCoordinate = true;
		}
		assert(rejectedHorizonCoordinate);
		const WeakFieldPointMassMetric weakField(mass);
		const Position weakFieldPoint{0.0, 1000.0 * rg, 0.0, 0.0};
		assert(std::isfinite(weakField.evaluate(weakFieldPoint)[0][0]));
		assert(weakFieldPointMassDeflectionRadians(mass, 1000.0 * rg) > 0.0);
		bool rejectedStrongWeakField = false;
		try {
			weakField.evaluate({0.0, 10.0 * rg, 0.0, 0.0});
		} catch (const std::domain_error&) {
			rejectedStrongWeakField = true;
		}
		assert(rejectedStrongWeakField);
	}

	{
		using namespace RendererLibrary::RenderingPhysics;
		constexpr double frequency = 5.0e14;
		const double wavelength = OpticalPhysics::vacuumWavelength(frequency);
		assert(std::abs(OpticalPhysics::opticalFrequency(wavelength) / frequency - 1.0) < 1e-14);
		assert(std::abs(OpticalPhysics::photonEnergy(frequency)
			- PhysicalConstants::PlanckConstant * frequency) < 1e-35);
		assert(std::abs(OpticalPhysics::mediumWavelength(wavelength, 1.5)
			- wavelength / 1.5) < 1e-22);
		assert(std::abs(OpticalPhysics::photonMomentum(frequency)
			- OpticalPhysics::photonEnergy(frequency) / PhysicalConstants::SpeedOfLight) < 1e-33);
		assert(std::abs(OpticalPhysics::waveNumber(wavelength)
			- 2.0 * 3.14159265358979323846 / wavelength) < 1e-7);
		assert(std::abs(OpticalPhysics::opticalPhase(2.0 * 3.14159265358979323846,
			0.25) - 0.5 * 3.14159265358979323846) < 1e-14);
		const auto coherent = QuantumOptics::combineCoherentAmplitudes(
			{{1.0, 0.0}, {-1.0, 0.0}});
		assert(std::abs(coherent) == 0.0);
		assert(QuantumProbability::coherentStateDetectionRate(1.0, 1.0e-6,
			frequency, 0.5) > 0.0);
		assert(Electromagnetism::coherentPlaneWaveIrradiance({1.0, 0.0})
			== Electromagnetism::vacuumPlaneWaveIrradiance(1.0));
		assert(QuantumProbability::twoPathPartiallyCoherentIntensity(
			{1.0, 0.0}, {1.0, 0.0}, {0.0, 0.0}) == 2.0);
		assert(QuantumProbability::twoPathPartiallyCoherentIntensity(
			{1.0, 0.0}, {1.0, 0.0}, {1.0, 0.0}) == 4.0);
		assert(WaveOptics::singleSlitFraunhoferIrradiance(
			0.0, 1.0, 1.0e-4, 500.0e-9, 2.0) == 2.0);
		assert(OpticalMaterials::normalIncidenceReflectance(1.0, 1.0) == 0.0);
		assert(std::abs(OpticalMaterials::beerLambertTransmittance(2.0, 0.5)
			- std::exp(-1.0)) < 1e-15);
		std::mt19937_64 generator(12345);
		std::uint64_t accumulatedDetections = 0;
		for (int sample = 0; sample < 10000; ++sample) {
			accumulatedDetections += QuantumProbability::sampleCoherentDetectionCount(
				100.0, 1.0, generator);
		}
		assert(std::abs(static_cast<double>(accumulatedDetections) / 10000.0 - 100.0) < 1.0);
		const double expectedPlanck = 2.0 * PhysicalConstants::PlanckConstant
			* std::pow(PhysicalConstants::SpeedOfLight, 2.0)
			/ (std::pow(500.0e-9, 5.0) * std::expm1(
				PhysicalConstants::PlanckConstant * PhysicalConstants::SpeedOfLight
				/ (500.0e-9 * PhysicalConstants::BoltzmannConstant * 5778.0)));
		assert(std::abs(SpectralRadiometry::planckSpectralRadiance(500.0e-9, 5778.0)
			/ expectedPlanck - 1.0) < 1e-14);
		bool rejectedInvalidWavelength = false;
		try {
			OpticalPhysics::opticalFrequency(0.0);
		} catch (const std::invalid_argument&) {
			rejectedInvalidWavelength = true;
		}
		assert(rejectedInvalidWavelength);
	}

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
		world.setBlock(-1, 1, 0, 5);
		world.setBlock(0, 0, 0, 4);
		const auto& order = world.mortonOrderedChunkKeys();
		assert(order.size() == world.chunkCount());
		for (std::size_t index = 1; index < order.size(); ++index) {
			assert(RendererLibrary::Morton3D::encode(order[index - 1].x, order[index - 1].y,
				order[index - 1].z) < RendererLibrary::Morton3D::encode(
					order[index].x, order[index].y, order[index].z));
		}
		const auto& chunk = world.chunks().at({-1, 0, 0});
		assert((chunk.occupancy[0] & (std::uint64_t{1} << 15)) != 0);
		assert(world.getBlock(-1, 0, 0) == 3);
		assert(world.getBlock(0, 0, 0) == 4);
		assert(world.setBlock(-1, 0, 0, 0));
		assert((world.chunks().at({-1, 0, 0}).occupancy[0] & (std::uint64_t{1} << 15)) == 0);
		assert(world.getBlock(-1, 0, 0) == 0);
		assert(world.getBlock(1, 0, 0) == 0);
		assert(world.setBlock(-1, 0, 0, 3));
		RayHit hit{};
		assert(world.castRay({-3.0, 0.5, 0.5}, {1.0, 0.0, 0.0}, 4.0, hit));
		assert(hit.material == 3 && hit.x == -1 && hit.distance == 2.0);
		assert(!world.castRay({-3.0, 0.5, 0.5}, {0.0, 0.0, 0.0}, 4.0, hit));
	}

	std::cout << "C++ voxel, Morton, optical physics and photodetection checks passed\n";
	return 0;
}
