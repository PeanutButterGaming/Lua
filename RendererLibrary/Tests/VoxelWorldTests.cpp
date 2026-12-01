#include "../VoxelWorld.h"
#include "../Morton.h"
#include "../RenderingPhysics.h"
#include "../Spacetime.h"
#include "../D3D11Renderer.h"

#include <cassert>
#include <cmath>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

using RendererLibrary::ChunkKey;
using RendererLibrary::ChunkSize;
using RendererLibrary::Mesh;
using RendererLibrary::RayHit;
using RendererLibrary::VoxelWorld;

namespace {

// Regression test for the DXGI_ERROR_INVALID_CALL (0x887A0001) resize failure:
// a cached reference to swap-chain buffer 0 used to remain alive when
// ResizeBuffers was called for the second time.
bool runViewportLifecycleTest() {
	const wchar_t* className = L"VoxelViewportLifecycleTest";
	WNDCLASSEXW windowClass{};
	windowClass.cbSize = sizeof(windowClass);
	windowClass.lpfnWndProc = DefWindowProcW;
	windowClass.hInstance = GetModuleHandleW(nullptr);
	windowClass.lpszClassName = className;
	if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
		std::cerr << "Could not register the viewport lifecycle test window class\n";
		return false;
	}
	HWND parent = CreateWindowExW(0, className, L"Viewport lifecycle test",
		WS_OVERLAPPEDWINDOW, 100, 100, 900, 700, nullptr, nullptr,
		windowClass.hInstance, nullptr);
	if (parent == nullptr) {
		std::cerr << "Could not create the viewport lifecycle test parent window\n";
		return false;
	}
	ShowWindow(parent, SW_SHOWNA);
	UpdateWindow(parent);

	const auto shaderPath = std::filesystem::absolute(
		std::filesystem::path(__FILE__)).parent_path().parent_path()
		/ L"VoxelRenderer.hlsl";
	std::string error;
	auto viewport = RendererLibrary::D3D11Viewport::create(parent, 400, 300,
		shaderPath.wstring(), error);
	if (!viewport) {
		std::cout << "Viewport lifecycle test skipped (no D3D11 device): "
			<< error << "\n";
		DestroyWindow(parent);
		return true;
	}

	bool ok = true;
	const auto expectResize = [&](int width, int height) {
		std::string resizeError;
		if (!viewport->resize(width, height, resizeError)) {
			std::cerr << "Viewport resize " << width << "x" << height
				<< " failed: " << resizeError << "\n";
			ok = false;
		}
	};

	// The first post-create resize is the exact sequence that previously failed
	// because the initial back-buffer texture was still referenced.
	expectResize(500, 320);
	expectResize(640, 480);
	expectResize(300, 200);
	expectResize(800, 600);
	expectResize(0, 0);       // invalid dimensions are deferred
	expectResize(800, 600);

	ShowWindow(parent, SW_HIDE);
	expectResize(720, 540);   // deferred while hidden
	ShowWindow(parent, SW_SHOWNA);
	expectResize(720, 540);

	ShowWindow(parent, SW_MINIMIZE);
	expectResize(600, 400);   // deferred while minimized
	ShowWindow(parent, SW_RESTORE);
	expectResize(600, 400);

	viewport->destroy();
	viewport.reset();
	DestroyWindow(parent);
	return ok;
}

}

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
		// A rebuild caused only by a neighboring edit must advance meshRevision, because
		// the renderer re-uploads GPU buffers by comparing meshRevision values.
		VoxelWorld world;
		world.setBlock(15, 0, 0, 1);
		world.setBlock(16, 0, 0, 1);
		world.rebuildDirtyMeshes(100);
		const ChunkKey left{0, 0, 0};
		const auto revisionBefore = world.chunks().at(left).meshRevision;
		const auto quadsBefore = world.getMesh(left, 0)->quadCount;
		world.setBlock(16, 0, 0, 0);
		world.setBlock(16, 5, 5, 1);
		world.rebuildDirtyMeshes(100);
		assert(world.getMesh(left, 0)->quadCount > quadsBefore);
		assert(world.chunks().at(left).meshRevision != revisionBefore);
	}

	{
		// A coarse LOD cell samples up to 7 blocks into the neighbor chunk, so an edit
		// that is not on the chunk face can still change this chunk's LOD mesh.
		VoxelWorld world;
		world.setBlock(14, 0, 0, 1);
		world.setBlock(15, 0, 0, 1);
		world.setBlock(17, 0, 0, 1);
		world.setBlock(20, 5, 5, 1);
		world.rebuildDirtyMeshes(100);
		const ChunkKey left{0, 0, 0};
		const auto lodQuadsBefore = world.getMesh(left, 1)->quadCount;
		world.setBlock(17, 0, 0, 0);
		world.rebuildDirtyMeshes(100);
		const auto* lodMesh = world.getMesh(left, 1);
		assert(lodMesh != nullptr && lodMesh->quadCount > lodQuadsBefore);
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

	if (!runViewportLifecycleTest()) return 1;

	std::cout << "C++ voxel, Morton, optical physics and photodetection checks passed\n";
	return 0;
}
