#pragma once

#include "RenderingPhysics.h"
#include "Spacetime.h"
#include "VoxelWorld.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace RendererLibrary {

// ---------------------------------------------------------------------------
// Dynamic Physical Lighting Resolution (DPLR)
//
// These settings are shared by the native renderer and the Lua front end. All
// values are validated/clamped before use; the GPU consumes a normalized copy.
// ---------------------------------------------------------------------------
struct LightingSettings {
	bool enabled = false;
	bool dynamicResolution = true;
	// 0 = automatic, 1 = manual, 2 = hybrid.
	int allocationMode = 0;
	float targetFrameRate = 60.0f;
	int minimumSamplesPerPixel = 1;
	int maximumSamplesPerPixel = 8;
	int secondaryRayBudget = 2;
	// World-space distance between independent optical calculation points.
	float baseSpacing = 1.0f;
	float cameraDistanceInfluence = 0.5f;
	float importanceInfluence = 0.5f;
	float curvatureInfluence = 0.5f;
	float adaptiveSamplingStrength = 0.5f;
	int spectralSamples = 3;
	// Thin-film wave optics: 0 disables, otherwise thickness in nanometres.
	float thinFilmThicknessNm = 0.0f;
	float thinFilmIndex = 1.38f;
	float volumetricStepSize = 0.5f;
	float geodesicStepSize = 0.25f;
	float numericalErrorTolerance = 0.01f;
	float temporalAccumulation = 0.85f;
	float opticalCacheMegabytes = 128.0f;
	float gpuMemoryBudgetMegabytes = 1024.0f;
	float lodBias = 0.0f;
	// Relativistic weak-field source. 0 disables geodesic bending.
	float spacetimeMassSolarMasses = 0.0f;
	float spacetimePosition[3]{0.0f, 0.0f, 0.0f};
	float exposure = 1.0f;
	// 0 = shaded, 1 = calculation density, 2 = optical LOD, 3 = curvature,
	// 4 = variance/error proxy, 5 = GPU ray cost proxy, 6 = scene residency.
	int debugMode = 0;
};

// Clamps every field into a range the GPU can consume safely. Invalid (NaN or
// infinite) inputs are replaced by their defaults.
LightingSettings sanitizeLightingSettings(const LightingSettings& settings);

// Rough GPU/CPU data budget for the optical cache in bytes. Used to clamp the
// DPLR allocation before textures are created.
std::size_t opticalCacheBudgetBytes(const LightingSettings& settings);

// ---------------------------------------------------------------------------
// Spectral representation
//
// The engine stores colours as linear sRGB. For spectral transport each path
// samples wavelengths and reconstructs a smooth reflectance spectrum from the
// material colour. The reconstruction uses a partition-of-unity Gaussian basis
// centred on the three display primaries, so a neutral (white) material maps
// back to a flat spectrum and therefore to neutral white after integration.
// ---------------------------------------------------------------------------
namespace Spectral {

inline constexpr double MinimumWavelengthNm = 380.0;
inline constexpr double MaximumWavelengthNm = 720.0;
inline constexpr double Pi = 3.14159265358979323846;

// Piecewise Gaussian used by the CIE 1931 multi-lobe fit (Wyman, Sloan and
// Shirley, "Simple Analytic Approximations to the CIE XYZ Color Matching
// Functions", JCGT 2013).
inline double piecewiseGaussian(double wavelength, double mean, double widthLeft,
	double widthRight) {
	const double width = wavelength < mean ? widthLeft : widthRight;
	const double t = (wavelength - mean) / width;
	return std::exp(-0.5 * t * t);
}

inline double cieX(double wavelength) {
	return 1.056 * piecewiseGaussian(wavelength, 599.8, 37.9, 31.0)
		+ 0.362 * piecewiseGaussian(wavelength, 442.0, 16.0, 26.7)
		- 0.065 * piecewiseGaussian(wavelength, 501.1, 20.4, 26.2);
}

inline double cieY(double wavelength) {
	return 0.821 * piecewiseGaussian(wavelength, 568.8, 46.9, 40.5)
		+ 0.286 * piecewiseGaussian(wavelength, 530.9, 16.3, 31.1);
}

inline double cieZ(double wavelength) {
	return 1.217 * piecewiseGaussian(wavelength, 437.0, 11.8, 36.0)
		+ 0.681 * piecewiseGaussian(wavelength, 459.0, 26.0, 13.8);
}

inline std::array<double, 3> cieXyz(double wavelength) {
	return {cieX(wavelength), cieY(wavelength), cieZ(wavelength)};
}

// Linear sRGB from CIE XYZ (D65 white point).
inline std::array<double, 3> xyzToLinearRgb(const std::array<double, 3>& xyz) {
	return {
		3.2406 * xyz[0] - 1.5372 * xyz[1] - 0.4986 * xyz[2],
		-0.9689 * xyz[0] + 1.8758 * xyz[1] + 0.0415 * xyz[2],
		0.0557 * xyz[0] - 0.2040 * xyz[1] + 1.0570 * xyz[2]};
}

// Per-channel scale that makes the *average* of CIE-derived linear-sRGB band
// weights over 380-720 nm equal to one. The GPU samples wavelengths uniformly,
// so multiplying each sample by this scale and dividing by the sample count
// reconstructs a uniform unit spectrum as neutral white.
inline std::array<double, 3> uniformSpectrumScale() {
	constexpr int Count = 341;
	std::array<double, 3> mean{};
	for (int index = 0; index < Count; ++index) {
		const auto rgb = xyzToLinearRgb(cieXyz(MinimumWavelengthNm + index));
		for (int component = 0; component < 3; ++component) {
			mean[component] += rgb[component];
		}
	}
	for (double& value : mean) value /= static_cast<double>(Count);
	std::array<double, 3> scale{};
	for (int component = 0; component < 3; ++component) {
		scale[component] = mean[component] > 1.0e-6 ? 1.0 / mean[component] : 0.0;
	}
	return scale;
}

// Numerically integrates a spectral radiance function over the visible band and
// returns linear sRGB. The white normalization is computed once so that a
// uniform unit spectrum integrates to (1,1,1).
inline std::array<double, 3> spectrumToLinearRgb(
	const std::vector<double>& wavelengths, const std::vector<double>& radiance) {
	if (wavelengths.size() != radiance.size() || wavelengths.empty()) {
		return {0.0, 0.0, 0.0};
	}
	std::array<double, 3> xyz{};
	for (std::size_t index = 0; index < wavelengths.size(); ++index) {
		const auto matching = cieXyz(wavelengths[index]);
		for (int component = 0; component < 3; ++component) {
			xyz[component] += matching[component] * radiance[index];
		}
	}
	const double step = (MaximumWavelengthNm - MinimumWavelengthNm)
		/ static_cast<double>(wavelengths.size());
	for (double& value : xyz) value *= step;
	static const std::array<double, 3> white = [] {
		std::array<double, 3> sum{};
		constexpr int Count = 341;
		for (int index = 0; index < Count; ++index) {
			const double wavelength = MinimumWavelengthNm + index;
			const auto matching = cieXyz(wavelength);
			for (int component = 0; component < 3; ++component) {
				sum[component] += matching[component];
			}
		}
		return sum;
	}();
	std::array<double, 3> normalized{};
	for (int component = 0; component < 3; ++component) {
		normalized[component] = white[component] > 0.0 ? xyz[component] / white[component] : 0.0;
	}
	return xyzToLinearRgb(normalized);
}

// Partition-of-unity spectral basis for linear sRGB reflectances. Weights for a
// given wavelength sum to one, which keeps a white material physically neutral.
inline std::array<double, 3> reflectanceBasisWeights(double wavelengthNm) {
	constexpr double Sigma = 52.0;
	const std::array<double, 3> centers{610.0, 550.0, 455.0};
	std::array<double, 3> weights{};
	double total = 0.0;
	for (int component = 0; component < 3; ++component) {
		const double t = (wavelengthNm - centers[component]) / Sigma;
		weights[component] = std::exp(-0.5 * t * t);
		total += weights[component];
	}
	if (total <= 1.0e-12) {
		// Far outside the basis support: fall back to a flat spectrum.
		return {1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0};
	}
	for (double& weight : weights) weight /= total;
	return weights;
}

// Spectral reflectance of a linear sRGB albedo at a wavelength, in [0,1].
inline double reflectanceAtWavelength(const std::array<double, 3>& linearRgb,
	double wavelengthNm) {
	const auto weights = reflectanceBasisWeights(wavelengthNm);
	double reflectance = linearRgb[0] * weights[0] + linearRgb[1] * weights[1]
		+ linearRgb[2] * weights[2];
	return std::clamp(reflectance, 0.0, 1.0);
}

// Two-beam thin-film interference reflectance for a dielectric film of
// thickness d (metres) between media n0 and n1. theta is the incidence angle
// from the surface normal. This is the standard two-beam (Airy, first-order)
// approximation; multiple internal reflections are not included.
inline double thinFilmReflectance(double wavelengthNm, double filmThicknessMetres,
	double filmIndex, double incidentIndex = 1.0, double transmittedIndex = 1.5,
	double incidenceAngleRadians = 0.0) {
	if (!(wavelengthNm > 0.0) || !(filmThicknessMetres > 0.0) || !(filmIndex > 0.0)) {
		return 0.0;
	}
	const double sinIncident = std::sin(incidenceAngleRadians) * incidentIndex / filmIndex;
	const double cosFilm = std::sqrt(std::max(0.0, 1.0 - sinIncident * sinIncident));
	const double r01 = (incidentIndex - filmIndex) / (incidentIndex + filmIndex);
	const double r12 = (filmIndex - transmittedIndex) / (filmIndex + transmittedIndex);
	const double r01Squared = r01 * r01;
	const double r12Squared = r12 * r12;
	const double lambdaMetres = wavelengthNm * 1.0e-9;
	const double phase = 4.0 * Pi * filmIndex * filmThicknessMetres * cosFilm / lambdaMetres;
	const double interference = 2.0 * std::sqrt(r01Squared * r12Squared) * std::cos(phase);
	return std::clamp(r01Squared + r12Squared + interference, 0.0, 1.0);
}

}   // namespace Spectral

// ---------------------------------------------------------------------------
// Physical importance estimation
// ---------------------------------------------------------------------------
struct ImportanceSample {
	double distanceToCamera = 0.0;
	double luminance = 0.0;
	double luminanceGradient = 0.0;
	double curvature = 0.0;   // normalized |2 GM / (r c^2)|, 0 without spacetime
	double reflectivity = 0.0;
};

// Conservative importance in [0,1]. Camera distance, material response, image
// gradient and spacetime curvature are combined; no term is allowed to remove
// physically significant effects entirely.
double estimateImportance(const ImportanceSample& sample, const LightingSettings& settings);

// Number of primary samples for an importance value. Monotonic in importance
// and clamped to the configured range.
int samplesForImportance(double importance, const LightingSettings& settings);

// Applies a frame-time budget to the current sample scale. Returns the new
// scale in [0.25, 4]. A GPU time is used when available, otherwise CPU time.
float adjustBudgetScale(float currentScale, double measuredMilliseconds,
	double targetMilliseconds);

// Optical LOD level (0..4) from importance and the configured bias.
int opticalLodForImportance(double importance, const LightingSettings& settings);

// ---------------------------------------------------------------------------
// Ray-traced scene data
//
// The voxel world is flattened into a compact R8_UINT material volume. A value
// of 0 means empty. The volume uses the world's logical voxel coordinates and
// is sampled with nearest-neighbour during GPU ray traversal. Large worlds are
// downsampled uniformly, and the exact sampling stride is stored so rays can
// convert world positions back to voxel coordinates.
// ---------------------------------------------------------------------------
struct RayScene {
	int sizeX = 0;
	int sizeY = 0;
	int sizeZ = 0;
	int originX = 0;   // logical voxel coordinate of texel (0,0,0)
	int originY = 0;
	int originZ = 0;
	int stride = 1;    // logical voxels per texel
	float gridScale = 1.0f;   // metres per logical voxel
	std::vector<std::uint8_t> materials;
	std::uint64_t revision = 0;

	bool empty() const noexcept { return materials.empty(); }
};

// Builds the flattening used by the GPU ray tracer. maxDimension bounds each
// axis; the world is downsampled as needed. The build is deterministic.
RayScene buildRayScene(const VoxelWorld& world, float gridScale, int maxDimension = 256);

// Approximate GPU memory occupied by a ray scene when uploaded as R8_UINT.
std::size_t raySceneBytes(const RayScene& scene);

// ---------------------------------------------------------------------------
// Material palette shared by the G-buffer pass and the ray tracer
// ---------------------------------------------------------------------------
struct MaterialProperties {
	float albedo[3]{0.8f, 0.8f, 0.8f};
	float roughness{0.6f};
	float absorption{};   // m^-1; 0 for opaque surfaces in the default palette
	float refractiveIndex{1.5f};
};

MaterialProperties materialPropertiesForId(std::uint16_t materialId);

}   // namespace RendererLibrary
