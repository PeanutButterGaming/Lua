#include "LightingFramework.h"

#include <algorithm>
#include <cmath>

namespace RendererLibrary {
namespace {

float finiteOr(float value, float fallback) {
	return std::isfinite(value) ? value : fallback;
}

double clampFinite(double value, double low, double high, double fallback) {
	if (!std::isfinite(value)) return fallback;
	return std::clamp(value, low, high);
}

int clampInteger(int value, int low, int high, int fallback) {
	if (value < low || value > high) return std::clamp(fallback, low, high);
	return value;
}

}   // namespace

LightingSettings sanitizeLightingSettings(const LightingSettings& settings) {
	LightingSettings result = settings;
	result.targetFrameRate = static_cast<float>(
		clampFinite(result.targetFrameRate, 1.0, 480.0, 60.0));
	result.allocationMode = clampInteger(result.allocationMode, 0, 2, 0);
	result.minimumSamplesPerPixel = clampInteger(result.minimumSamplesPerPixel, 1, 64, 1);
	result.maximumSamplesPerPixel = clampInteger(result.maximumSamplesPerPixel,
		result.minimumSamplesPerPixel, 64,
		std::max(result.minimumSamplesPerPixel, 8));
	result.secondaryRayBudget = clampInteger(result.secondaryRayBudget, 0, 16, 2);
	result.baseSpacing = static_cast<float>(
		clampFinite(result.baseSpacing, 0.001, 1.0e6, 1.0));
	result.cameraDistanceInfluence = static_cast<float>(
		clampFinite(result.cameraDistanceInfluence, 0.0, 4.0, 0.5));
	result.importanceInfluence = static_cast<float>(
		clampFinite(result.importanceInfluence, 0.0, 4.0, 0.5));
	result.curvatureInfluence = static_cast<float>(
		clampFinite(result.curvatureInfluence, 0.0, 4.0, 0.5));
	result.adaptiveSamplingStrength = static_cast<float>(
		clampFinite(result.adaptiveSamplingStrength, 0.0, 1.0, 0.5));
	result.spectralSamples = clampInteger(result.spectralSamples, 1, 32, 3);
	result.thinFilmThicknessNm = static_cast<float>(
		clampFinite(result.thinFilmThicknessNm, 0.0, 20000.0, 0.0));
	result.thinFilmIndex = static_cast<float>(
		clampFinite(result.thinFilmIndex, 1.0, 3.0, 1.38));
	result.volumetricStepSize = static_cast<float>(
		clampFinite(result.volumetricStepSize, 0.001, 1.0e5, 0.5));
	result.geodesicStepSize = static_cast<float>(
		clampFinite(result.geodesicStepSize, 0.001, 1.0e5, 0.25));
	result.numericalErrorTolerance = static_cast<float>(
		clampFinite(result.numericalErrorTolerance, 1.0e-6, 1.0, 0.01));
	result.temporalAccumulation = static_cast<float>(
		clampFinite(result.temporalAccumulation, 0.0, 0.99, 0.85));
	result.opticalCacheMegabytes = static_cast<float>(
		clampFinite(result.opticalCacheMegabytes, 1.0, 1048576.0, 128.0));
	result.gpuMemoryBudgetMegabytes = static_cast<float>(
		clampFinite(result.gpuMemoryBudgetMegabytes, 16.0, 1048576.0, 1024.0));
	result.lodBias = static_cast<float>(
		clampFinite(result.lodBias, -4.0, 4.0, 0.0));
	result.spacetimeMassSolarMasses = static_cast<float>(
		clampFinite(result.spacetimeMassSolarMasses, 0.0, 1.0e12, 0.0));
	for (int axis = 0; axis < 3; ++axis) {
		result.spacetimePosition[axis] = static_cast<float>(
			clampFinite(result.spacetimePosition[axis], -1.0e9, 1.0e9, 0.0));
	}
	result.exposure = static_cast<float>(
		clampFinite(result.exposure, 0.001, 100.0, 1.0));
	result.debugMode = clampInteger(result.debugMode, 0, 3, 0);
	return result;
}

std::size_t opticalCacheBudgetBytes(const LightingSettings& settings) {
	const auto sanitized = sanitizeLightingSettings(settings);
	const double megabytes = std::min<double>(sanitized.opticalCacheMegabytes,
		sanitized.gpuMemoryBudgetMegabytes * 0.5);
	return static_cast<std::size_t>(std::max(1.0, megabytes) * 1024.0 * 1024.0);
}

double estimateImportance(const ImportanceSample& sample, const LightingSettings& settings) {
	const auto sanitized = sanitizeLightingSettings(settings);
	const double referenceDistance = 8.0;
	const double distance = clampFinite(sample.distanceToCamera, 0.0, 1.0e12, 1.0);
	const double proximity = 1.0 / (1.0 + distance / referenceDistance);
	const double luminance = clampFinite(sample.luminance, 0.0, 1.0, 0.0);
	const double gradient = clampFinite(sample.luminanceGradient, 0.0, 1.0, 0.0);
	const double curvature = clampFinite(sample.curvature, 0.0, 1.0, 0.0);
	const double reflectivity = clampFinite(sample.reflectivity, 0.0, 1.0, 0.0);

	const double cameraWeight = sanitized.cameraDistanceInfluence;
	const double imageWeight = sanitized.importanceInfluence;
	const double curvatureWeight = sanitized.curvatureInfluence;
	const double baselineWeight = 0.25;
	const double totalWeight = cameraWeight + imageWeight + curvatureWeight + baselineWeight;
	if (!(totalWeight > 0.0)) return 0.0;

	const double imageTerm = 0.5 * luminance + 0.3 * gradient + 0.2 * reflectivity;
	const double value = cameraWeight * proximity + imageWeight * imageTerm
		+ curvatureWeight * curvature + baselineWeight * 0.5;
	return std::clamp(value / totalWeight, 0.0, 1.0);
}

int samplesForImportance(double importance, const LightingSettings& settings) {
	const auto sanitized = sanitizeLightingSettings(settings);
	const int minimum = sanitized.minimumSamplesPerPixel;
	const int maximum = std::max(minimum, sanitized.maximumSamplesPerPixel);
	const double clamped = clampFinite(importance, 0.0, 1.0, 0.0);
	const int span = maximum - minimum;
	return std::clamp(minimum + static_cast<int>(std::lround(span * clamped)),
		minimum, maximum);
}

float adjustBudgetScale(float currentScale, double measuredMilliseconds,
	double targetMilliseconds) {
	if (!std::isfinite(currentScale) || currentScale <= 0.0f) currentScale = 1.0f;
	if (!std::isfinite(measuredMilliseconds) || measuredMilliseconds <= 0.0
		|| !std::isfinite(targetMilliseconds) || targetMilliseconds <= 0.0) {
		return std::clamp(currentScale, 0.25f, 4.0f);
	}
	const double ratio = targetMilliseconds / measuredMilliseconds;
	const double target = currentScale * std::pow(ratio, 0.5);
	const double smoothed = currentScale * 0.85 + target * 0.15;
	return static_cast<float>(std::clamp(smoothed, 0.25, 4.0));
}

int opticalLodForImportance(double importance, const LightingSettings& settings) {
	const auto sanitized = sanitizeLightingSettings(settings);
	const double clamped = clampFinite(importance, 0.0, 1.0, 0.0);
	const double level = (1.0 - clamped) * 4.0 + sanitized.lodBias;
	return std::clamp(static_cast<int>(std::lround(level)), 0, 4);
}

RayScene buildRayScene(const VoxelWorld& world, float gridScale, int maxDimension) {
	RayScene scene;
	scene.gridScale = std::isfinite(gridScale) && gridScale > 0.0f ? gridScale : 1.0f;
	scene.revision = world.revision();
	const int dimension = std::clamp(maxDimension, 8, 512);
	if (world.chunkCount() == 0) return scene;

	std::int64_t minimum[3] = {std::numeric_limits<std::int64_t>::max(),
		std::numeric_limits<std::int64_t>::max(),
		std::numeric_limits<std::int64_t>::max()};
	std::int64_t maximum[3] = {std::numeric_limits<std::int64_t>::lowest(),
		std::numeric_limits<std::int64_t>::lowest(),
		std::numeric_limits<std::int64_t>::lowest()};
	for (const auto& entry : world.chunks()) {
		const auto& key = entry.first;
		for (int axis = 0; axis < 3; ++axis) {
			const std::int64_t start = (axis == 0 ? key.x : axis == 1 ? key.y : key.z)
				* ChunkSize;
			const std::int64_t end = start + ChunkSize - 1;
			minimum[axis] = std::min(minimum[axis], start);
			maximum[axis] = std::max(maximum[axis], end);
		}
	}
	// Chunks can be empty: shrink the bounding box to occupied blocks so a
	// single populated region does not allocate an oversized volume.
	std::int64_t occupiedMinimum[3] = {std::numeric_limits<std::int64_t>::max(),
		std::numeric_limits<std::int64_t>::max(),
		std::numeric_limits<std::int64_t>::max()};
	std::int64_t occupiedMaximum[3] = {std::numeric_limits<std::int64_t>::lowest(),
		std::numeric_limits<std::int64_t>::lowest(),
		std::numeric_limits<std::int64_t>::lowest()};
	bool anyOccupied = false;
	for (const auto& entry : world.chunks()) {
		const auto& key = entry.first;
		const auto& chunk = entry.second;
		for (int z = 0; z < ChunkSize; ++z) {
			for (int y = 0; y < ChunkSize; ++y) {
				for (int x = 0; x < ChunkSize; ++x) {
					const int local = x + ChunkSize * (y + ChunkSize * z);
					if ((chunk.occupancy[local / 64]
						& (std::uint64_t{1} << (local % 64))) == 0) {
						continue;
					}
					const std::int64_t coordinate[3] = {
						key.x * ChunkSize + x, key.y * ChunkSize + y,
						key.z * ChunkSize + z};
					for (int axis = 0; axis < 3; ++axis) {
						occupiedMinimum[axis] = std::min(occupiedMinimum[axis],
							coordinate[axis]);
						occupiedMaximum[axis] = std::max(occupiedMaximum[axis],
							coordinate[axis]);
					}
					anyOccupied = true;
				}
			}
		}
	}
	if (!anyOccupied) return scene;
	for (int axis = 0; axis < 3; ++axis) {
		minimum[axis] = occupiedMinimum[axis];
		maximum[axis] = occupiedMaximum[axis];
	}

	std::int64_t extent[3]{};
	for (int axis = 0; axis < 3; ++axis) {
		extent[axis] = maximum[axis] - minimum[axis] + 1;
	}
	const std::int64_t largestExtent = std::max({extent[0], extent[1], extent[2]});
	const int stride = static_cast<int>(std::max<std::int64_t>(1,
		(largestExtent + dimension - 1) / dimension));
	scene.stride = stride;
	for (int axis = 0; axis < 3; ++axis) {
		scene.originX = axis == 0 ? static_cast<int>(minimum[axis]) : scene.originX;
		scene.originY = axis == 1 ? static_cast<int>(minimum[axis]) : scene.originY;
		scene.originZ = axis == 2 ? static_cast<int>(minimum[axis]) : scene.originZ;
	}
	scene.sizeX = static_cast<int>((extent[0] + stride - 1) / stride);
	scene.sizeY = static_cast<int>((extent[1] + stride - 1) / stride);
	scene.sizeZ = static_cast<int>((extent[2] + stride - 1) / stride);
	if (scene.sizeX <= 0 || scene.sizeY <= 0 || scene.sizeZ <= 0) return scene;
	scene.materials.assign(static_cast<std::size_t>(scene.sizeX)
		* static_cast<std::size_t>(scene.sizeY)
		* static_cast<std::size_t>(scene.sizeZ), 0);

	for (const auto& entry : world.chunks()) {
		const auto& key = entry.first;
		const auto& chunk = entry.second;
		for (int z = 0; z < ChunkSize; ++z) {
			for (int y = 0; y < ChunkSize; ++y) {
				for (int x = 0; x < ChunkSize; ++x) {
					const int local = x + ChunkSize * (y + ChunkSize * z);
					if ((chunk.occupancy[local / 64]
						& (std::uint64_t{1} << (local % 64))) == 0) {
						continue;
					}
					const std::int64_t coordinate[3] = {
						key.x * ChunkSize + x, key.y * ChunkSize + y,
						key.z * ChunkSize + z};
					const int texel[3] = {
						static_cast<int>((coordinate[0] - minimum[0]) / stride),
						static_cast<int>((coordinate[1] - minimum[1]) / stride),
						static_cast<int>((coordinate[2] - minimum[2]) / stride)};
					if (texel[0] < 0 || texel[1] < 0 || texel[2] < 0
						|| texel[0] >= scene.sizeX || texel[1] >= scene.sizeY
						|| texel[2] >= scene.sizeZ) {
						continue;
					}
					const std::size_t index = static_cast<std::size_t>(texel[0]
						+ scene.sizeX * (texel[1] + scene.sizeY * texel[2]));
					const std::uint16_t material = chunk.blocks[local];
					scene.materials[index] = static_cast<std::uint8_t>(
						std::min<std::uint16_t>(material, 255u));
				}
			}
		}
	}
	return scene;
}

std::size_t raySceneBytes(const RayScene& scene) {
	return scene.materials.size();
}

MaterialProperties materialPropertiesForId(std::uint16_t materialId) {
	MaterialProperties properties;
	struct Preset {
		float r, g, b, roughness;
	};
	static constexpr Preset presets[] = {
		{0.66f, 0.67f, 0.70f, 0.62f},   // 0: neutral stone
		{0.62f, 0.64f, 0.68f, 0.55f},   // 1: steel
		{0.42f, 0.56f, 0.74f, 0.45f},   // 2: blue alloy
		{0.74f, 0.53f, 0.38f, 0.42f},   // 3: copper
		{0.40f, 0.62f, 0.47f, 0.60f},   // 4: oxidised green
		{0.70f, 0.43f, 0.50f, 0.48f},   // 5: rose
		{0.76f, 0.68f, 0.40f, 0.38f},   // 6: gold
		{0.52f, 0.48f, 0.68f, 0.52f},   // 7: violet
		{0.68f, 0.59f, 0.50f, 0.66f}    // 8: sand
	};
	if (materialId < std::size(presets)) {
		const auto& preset = presets[materialId];
		properties.albedo[0] = preset.r;
		properties.albedo[1] = preset.g;
		properties.albedo[2] = preset.b;
		properties.roughness = preset.roughness;
	} else {
		// Deterministic golden-ratio hue for arbitrary material indices.
		const double hue = std::fmod(static_cast<double>(materialId) * 0.6180339887498949,
			1.0);
		const double saturation = 0.35 + 0.15 * std::fmod(materialId * 0.37, 1.0);
		const double value = 0.55 + 0.25 * std::fmod(materialId * 0.71, 1.0);
		const double h6 = hue * 6.0;
		const int sector = static_cast<int>(h6) % 6;
		const double fraction = h6 - std::floor(h6);
		const double p = value * (1.0 - saturation);
		const double q = value * (1.0 - saturation * fraction);
		const double t = value * (1.0 - saturation * (1.0 - fraction));
		double r = value, g = t, b = p;
		switch (sector) {
		case 0: r = value; g = t; b = p; break;
		case 1: r = q; g = value; b = p; break;
		case 2: r = p; g = value; b = t; break;
		case 3: r = p; g = q; b = value; break;
		case 4: r = t; g = p; b = value; break;
		default: r = value; g = p; b = q; break;
		}
		properties.albedo[0] = static_cast<float>(r);
		properties.albedo[1] = static_cast<float>(g);
		properties.albedo[2] = static_cast<float>(b);
		properties.roughness = 0.4f + 0.4f * static_cast<float>(
			std::fmod(materialId * 0.29, 1.0));
	}
	properties.refractiveIndex = 1.42f + 0.18f * static_cast<float>(
		std::fmod(materialId * 0.53, 1.0));
	return properties;
}

}   // namespace RendererLibrary
