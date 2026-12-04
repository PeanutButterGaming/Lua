#include "../VoxelWorld.h"
#include "../Morton.h"
#include "../RenderingPhysics.h"
#include "../Spacetime.h"
#include "../LightingFramework.h"
#include "../D3D11Renderer.h"

#include <array>
#include <cassert>
#include <chrono>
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

bool runLightingShaderTests();

namespace {

void pumpMessages() {
	MSG message{};
	while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
}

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
	const auto creationStart = std::chrono::steady_clock::now();
	auto viewport = RendererLibrary::D3D11Viewport::create(parent, 400, 300,
		shaderPath.wstring(), error);
	if (!viewport) {
		std::cout << "Viewport lifecycle test skipped (no D3D11 device): "
			<< error << "\n";
		DestroyWindow(parent);
		return true;
	}

	bool ok = true;
	const auto expect = [&](bool condition, const char* message) {
		if (!condition) {
			std::cerr << message << '\n';
			ok = false;
		}
	};
	expect(std::chrono::steady_clock::now() - creationStart < std::chrono::seconds(5),
		"Viewport creation blocked on lighting shader compilation");
	// A second view must share compilation, and closing it while the worker is
	// running must neither wait for the compiler nor leave a dangling viewport.
	const auto duplicateStart = std::chrono::steady_clock::now();
	auto duplicate = RendererLibrary::D3D11Viewport::create(parent, 64, 64,
		shaderPath.wstring(), error);
	expect(duplicate != nullptr, "Could not create a second viewport");
	if (duplicate) duplicate->destroy();
	duplicate.reset();
	expect(std::chrono::steady_clock::now() - duplicateStart < std::chrono::seconds(5),
		"Creating/closing a duplicate waited for shader compilation");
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

	expectResize(64, 64);
	VoxelWorld firstWorld;
	firstWorld.setBlock(0, 0, 0, 1);
	firstWorld.setBlock(1, 0, 0, 1);
	VoxelWorld secondWorld;
	secondWorld.setBlock(0, 0, 0, 2);
	secondWorld.setBlock(10, 0, 0, 2);
	expect(firstWorld.revision() == secondWorld.revision(), "Test requires matching revisions");
	expect(firstWorld.identity() != secondWorld.identity(), "World identities must be distinct");
	RendererLibrary::LightingSettings lighting;
	lighting.enabled = true;
	lighting.minimumSamplesPerPixel = lighting.maximumSamplesPerPixel = 1;
	lighting.secondaryRayBudget = 0;
	viewport->setLightingSettings(lighting);
	const auto render = [&](VoxelWorld& world, bool wireframe) {
		double fps = 0.0, frameTime = 0.0;
		std::string renderError;
		if (!viewport->render(world, {}, {}, 0.4f, 4, wireframe, 1,
			fps, frameTime, renderError)) {
			std::cerr << "Viewport render failed: " << renderError << '\n';
			ok = false;
		}
	};
	const auto compileDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
	do {
		pumpMessages();
		render(firstWorld, false);
		if (viewport->renderStats().lightingActive) break;
		Sleep(10);
	} while (ok && std::chrono::steady_clock::now() < compileDeadline);
	expect(viewport->renderStats().lightingActive, "Lighting compilation did not complete");
	if (!viewport->renderStats().lightingActive) std::cerr << viewport->takeShaderMessage() << '\n';
	expect(viewport->renderStats().raySceneVoxels == 2, "Unexpected first ray-scene extent");
	render(secondWorld, false);
	expect(viewport->renderStats().raySceneVoxels == 11,
		"World replacement reused the previous lighting volume");
	expect(viewport->renderStats().bufferUploads > 0,
		"World replacement reused the previous geometry buffers");
	render(secondWorld, true);
	expect(!viewport->renderStats().lightingActive, "Wireframe must use the forward pipeline");
	render(secondWorld, false);
	expect(viewport->renderStats().lightingActive, "Solid mode did not restore lighting");
	lighting.enabled = false;
	viewport->setLightingSettings(lighting);
	render(secondWorld, false);
	expect(!viewport->renderStats().lightingActive, "Disabling lighting did not restore raster rendering");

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

	{
		using namespace RendererLibrary;
		// DPLR settings are sanitised before they reach the GPU: hostile or
		// nonsensical values must become finite and usable, never crash the render
		// pass or starve the sample budget.
		LightingSettings hostile;
		hostile.enabled = true;
		hostile.minimumSamplesPerPixel = -5;
		hostile.maximumSamplesPerPixel = 10000;
		hostile.spectralSamples = 999;
		hostile.temporalAccumulation = 3.0f;
		hostile.numericalErrorTolerance = 0.0f;
		hostile.exposure = -1.0f;
		hostile.spacetimeMassSolarMasses = -4.0f;
		hostile.thinFilmIndex = 0.0f;
		hostile.lodBias = 99.0f;
		hostile.adaptiveSamplingStrength = -2.0f;
		hostile.geodesicStepSize = 0.0f;
		const auto sanitized = sanitizeLightingSettings(hostile);
		assert(sanitized.minimumSamplesPerPixel >= 1);
		assert(sanitized.maximumSamplesPerPixel >= sanitized.minimumSamplesPerPixel);
		assert(sanitized.secondaryRayBudget >= 0);
		assert(sanitized.spectralSamples >= 1 && sanitized.spectralSamples <= 32);
		assert(sanitized.temporalAccumulation >= 0.0f && sanitized.temporalAccumulation < 1.0f);
		assert(sanitized.numericalErrorTolerance > 0.0f);
		assert(sanitized.exposure > 0.0f);
		assert(sanitized.spacetimeMassSolarMasses >= 0.0f);
		assert(sanitized.thinFilmIndex > 0.0f);
		assert(sanitized.geodesicStepSize > 0.0f);
		assert(sanitized.adaptiveSamplingStrength >= 0.0f);
		assert(std::abs(sanitized.lodBias) <= 4.0f);
		assert(opticalCacheBudgetBytes(sanitized) > 0);
		for (int mode = 0; mode <= 6; ++mode) {
			LightingSettings debug;
			debug.debugMode = mode;
			assert(sanitizeLightingSettings(debug).debugMode == mode);
		}

		// The GPU-time budget controller raises resolution with headroom, lowers it
		// when over budget and always stays inside [0.25, 4].
		assert(adjustBudgetScale(1.0f, 2.0, 12.0) > 1.0f);
		assert(adjustBudgetScale(1.0f, 20.0, 12.0) < 1.0f);
		assert(adjustBudgetScale(1.0f, 2.0, 12.0) <= 4.0f);
		assert(adjustBudgetScale(1.0f, 100.0, 12.0) >= 0.25f);

		// Importance is bounded, and distance alone must not erase a significant
		// surface: a near, bright sample outranks a distant one, but the distant
		// sample still receives non-zero importance.
		LightingSettings importanceSettings;
		ImportanceSample nearSample;
		nearSample.distanceToCamera = 5.0;
		nearSample.luminance = 1.0;
		nearSample.reflectivity = 1.0;
		nearSample.luminanceGradient = 0.5;
		ImportanceSample farSample = nearSample;
		farSample.distanceToCamera = 500.0;
		const double nearImportance = estimateImportance(nearSample, importanceSettings);
		const double farImportance = estimateImportance(farSample, importanceSettings);
		assert(nearImportance >= 0.0 && nearImportance <= 1.0);
		assert(farImportance >= 0.0 && farImportance <= 1.0);
		assert(nearImportance >= farImportance);
		assert(farImportance > 0.0);
		assert(samplesForImportance(1.0, importanceSettings)
			>= samplesForImportance(0.0, importanceSettings));
		assert(opticalLodForImportance(0.0, importanceSettings) >= 0);
		assert(opticalLodForImportance(1.0, importanceSettings) <= 4);
	}

	{
		// Spectral helpers stay finite and normalized across the visible band, and
		// a white material must reconstruct as a neutral (flat) spectrum.
		const auto scale = RendererLibrary::Spectral::uniformSpectrumScale();
		for (double value : scale) assert(std::isfinite(value) && value > 0.0);
		const std::array<double, 3> white{1.0, 1.0, 1.0};
		for (double wavelength = 380.0; wavelength <= 720.0; wavelength += 10.0) {
			const double reflectance =
				RendererLibrary::Spectral::reflectanceAtWavelength(white, wavelength);
			assert(std::isfinite(reflectance) && reflectance >= 0.0 && reflectance <= 1.0);
			const double film = RendererLibrary::Spectral::thinFilmReflectance(
				wavelength, 100.0e-9, 1.38);
			assert(std::isfinite(film) && film >= 0.0 && film <= 1.0);
		}
		const auto basis = RendererLibrary::Spectral::reflectanceBasisWeights(532.0);
		assert(std::abs(basis[0] + basis[1] + basis[2] - 1.0) < 1.0e-12);
	}

	{
		// The GPU ray scene mirrors the voxel world without per-voxel lighting
		// records: empty cells stay 0 and occupied cells keep their material id.
		using namespace RendererLibrary;
		VoxelWorld world;
		world.setBlock(0, 0, 0, 2);
		world.setBlock(1, 0, 0, 3);
		world.setBlock(2, 0, 0, 3);
		world.setBlock(1, 1, 0, 3);
		const RayScene scene = buildRayScene(world, 0.5f, 64);
		assert(scene.gridScale == 0.5f);
		assert(scene.stride == 1);
		assert(scene.originX == 0 && scene.originY == 0 && scene.originZ == 0);
		assert(scene.sizeX >= 3 && scene.sizeY >= 2 && scene.sizeZ >= 1);
		assert(!scene.empty());
		assert(scene.revision == world.revision());
		assert(raySceneBytes(scene) >= scene.materials.size());
		const auto at = [&](int x, int y, int z) -> std::uint8_t {
			if (x < 0 || y < 0 || z < 0 || x >= scene.sizeX || y >= scene.sizeY
				|| z >= scene.sizeZ) {
				return 0;
			}
			return scene.materials[static_cast<std::size_t>(x)
				+ static_cast<std::size_t>(scene.sizeX)
				* (static_cast<std::size_t>(y) + static_cast<std::size_t>(scene.sizeY)
					* static_cast<std::size_t>(z))];
		};
		assert(at(0, 0, 0) == 2);
		assert(at(1, 0, 0) == 3);
		assert(at(2, 0, 0) == 3);
		assert(at(1, 1, 0) == 3);
		assert(at(0, 1, 0) == 0);
		assert(at(3, 0, 0) == 0);

		// Downsampling keeps the scene inside the requested dimension budget.
		const RayScene coarse = buildRayScene(world, 0.5f, 8);
		assert(coarse.sizeX <= 8 && coarse.sizeY <= 8 && coarse.sizeZ <= 8);
		assert(coarse.stride >= 1);
	}

	if (!runViewportLifecycleTest()) return 1;
	if (!runLightingShaderTests()) return 1;

	std::cout << "C++ voxel, Morton, optical physics and photodetection checks passed\n";
	return 0;
}
