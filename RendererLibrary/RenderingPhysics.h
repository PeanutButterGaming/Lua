#pragma once

#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <vector>

namespace RendererLibrary::RenderingPhysics {

namespace PhysicalConstants {

// NIST CODATA 2022 (https://physics.nist.gov/cuu/Constants/). Exact SI-defining
// values have zero uncertainty; others carry standard experimental uncertainties.
inline constexpr double SpeedOfLight = 299792458.0; // m s^-1, exact
inline constexpr double PlanckConstant = 6.62607015e-34; // J s, exact
inline constexpr double GravitationalConstant = 6.67430e-11; // m^3 kg^-1 s^-2
inline constexpr double GravitationalConstantStandardUncertainty = 1.5e-15; // m^3 kg^-1 s^-2
inline constexpr double ReducedPlanckConstant = PlanckConstant / (2.0 * 3.14159265358979323846); // J s, exact-derived
inline constexpr double ElementaryCharge = 1.602176634e-19; // C, exact
inline constexpr double ElectronRestMass = 9.1093837139e-31; // kg
inline constexpr double ElectronRestMassStandardUncertainty = 2.8e-40; // kg
inline constexpr double FineStructureConstant = 7.2973525643e-3; // dimensionless
inline constexpr double FineStructureStandardUncertainty = 1.1e-12; // dimensionless
inline constexpr double VacuumPermittivity = 8.8541878188e-12; // F m^-1
inline constexpr double VacuumPermittivityStandardUncertainty = 1.4e-21; // F m^-1
inline constexpr double VacuumPermeability = 1.25663706127e-6; // N A^-2
inline constexpr double VacuumPermeabilityStandardUncertainty = 2.0e-16; // N A^-2
inline constexpr double BoltzmannConstant = 1.380649e-23; // J K^-1, exact
inline constexpr double StefanBoltzmannConstant = 5.670374419e-8; // W m^-2 K^-4, exact-derived

}

namespace NumericalMethods {
inline void requirePositiveFinite(double value, const char* name) {
	if (!std::isfinite(value) || value <= 0.0) {
		throw std::invalid_argument(name);
	}
}

inline void requireUnitInterval(double value, const char* name) {
	if (!std::isfinite(value) || value < 0.0 || value > 1.0) {
		throw std::invalid_argument(name);
	}
}
}

namespace OpticalPhysics {

// Frequency is Hz; energy is joules. Applies to a single photon in vacuum or
// a transparent medium where photon frequency is conserved.
inline double photonEnergy(double frequencyHz) {
	NumericalMethods::requirePositiveFinite(frequencyHz, "frequency must be positive and finite");
	return PhysicalConstants::PlanckConstant * frequencyHz;
}

// Momentum magnitude in kg m s^-1 for a photon in vacuum.
inline double photonMomentum(double frequencyHz) {
	return photonEnergy(frequencyHz) / PhysicalConstants::SpeedOfLight;
}

// Vacuum wavelength in metres.
inline double vacuumWavelength(double frequencyHz) {
	NumericalMethods::requirePositiveFinite(frequencyHz, "frequency must be positive and finite");
	return PhysicalConstants::SpeedOfLight / frequencyHz;
}

// Frequency in hertz from vacuum wavelength in metres.
inline double opticalFrequency(double wavelengthMetres) {
	NumericalMethods::requirePositiveFinite(wavelengthMetres, "wavelength must be positive and finite");
	return PhysicalConstants::SpeedOfLight / wavelengthMetres;
}

// Angular frequency in rad s^-1 from ordinary frequency in hertz.
inline double angularFrequency(double frequencyHz) {
	NumericalMethods::requirePositiveFinite(frequencyHz, "frequency must be positive and finite");
	return 2.0 * 3.14159265358979323846 * frequencyHz;
}

// Vacuum wave-number magnitude in rad m^-1.
inline double waveNumber(double vacuumWavelengthMetres) {
	NumericalMethods::requirePositiveFinite(vacuumWavelengthMetres,
		"wavelength must be positive and finite");
	return 2.0 * 3.14159265358979323846 / vacuumWavelengthMetres;
}

// Phase in radians for angular frequency (rad s^-1), time (s), and initial phase (rad).
inline double opticalPhase(double angularFrequencyRadiansPerSecond,
	double timeSeconds, double initialPhaseRadians = 0.0) {
	if (!std::isfinite(angularFrequencyRadiansPerSecond) || !std::isfinite(timeSeconds)
		|| !std::isfinite(initialPhaseRadians)) {
		throw std::invalid_argument("phase inputs must be finite");
	}
	return std::remainder(angularFrequencyRadiansPerSecond * timeSeconds
		+ initialPhaseRadians, 2.0 * 3.14159265358979323846);
}

// Optical path length in metres for geometric path length in metres and
// dimensionless refractive index. Assumes a homogeneous, isotropic medium.
inline double opticalPathLength(double distanceMetres, double refractiveIndex) {
	NumericalMethods::requirePositiveFinite(distanceMetres, "distance must be positive and finite");
	NumericalMethods::requirePositiveFinite(refractiveIndex, "refractive index must be positive and finite");
	const double result = distanceMetres * refractiveIndex;
	if (!std::isfinite(result)) throw std::overflow_error("optical path length overflowed");
	return result;
}

// Wavelength in metres in a homogeneous, transparent, non-dispersive medium.
inline double mediumWavelength(double vacuumWavelengthMetres, double refractiveIndex) {
	NumericalMethods::requirePositiveFinite(vacuumWavelengthMetres,
		"wavelength must be positive and finite");
	NumericalMethods::requirePositiveFinite(refractiveIndex,
		"refractive index must be positive and finite");
	return vacuumWavelengthMetres / refractiveIndex;
}

}

namespace Electromagnetism {

// Time-averaged irradiance (W m^-2) for a monochromatic plane wave in vacuum,
// given peak electric-field amplitude (V m^-1). Assumes sinusoidal fields.
inline double vacuumPlaneWaveIrradiance(double peakElectricFieldVoltsPerMetre) {
	if (!std::isfinite(peakElectricFieldVoltsPerMetre)) {
		throw std::invalid_argument("electric field must be finite");
	}
	const double irradiance = 0.5 * PhysicalConstants::VacuumPermittivity
		* PhysicalConstants::SpeedOfLight * peakElectricFieldVoltsPerMetre
		* peakElectricFieldVoltsPerMetre;
	if (!std::isfinite(irradiance)) throw std::overflow_error("irradiance overflowed");
	return irradiance;
}

// Time-averaged vacuum plane-wave irradiance (W m^-2) for a peak complex
// electric-field phasor (V m^-1); appropriate for monochromatic coherent fields.
inline double coherentPlaneWaveIrradiance(const std::complex<double>& peakElectricField) {
	if (!std::isfinite(peakElectricField.real()) || !std::isfinite(peakElectricField.imag())) {
		throw std::invalid_argument("complex electric field must be finite");
	}
	const double magnitudeSquared = std::norm(peakElectricField);
	const double irradiance = 0.5 * PhysicalConstants::VacuumPermittivity
		* PhysicalConstants::SpeedOfLight * magnitudeSquared;
	if (!std::isfinite(irradiance)) throw std::overflow_error("irradiance overflowed");
	return irradiance;
}

// Time-averaged Poynting vector (W m^-2) from peak complex phasors E (V m^-1)
// and H (A m^-1): 1/2 Re(E x conjugate(H)).
inline std::array<double, 3> timeAveragedPoyntingVector(
	const std::array<std::complex<double>, 3>& electricField,
	const std::array<std::complex<double>, 3>& magneticField) noexcept {
	const auto cross = [](const std::array<std::complex<double>, 3>& a,
		const std::array<std::complex<double>, 3>& b) {
		return std::array<std::complex<double>, 3>{{
			a[1] * std::conj(b[2]) - a[2] * std::conj(b[1]),
			a[2] * std::conj(b[0]) - a[0] * std::conj(b[2]),
			a[0] * std::conj(b[1]) - a[1] * std::conj(b[0])}};
	};
	const auto product = cross(electricField, magneticField);
	return {{0.5 * product[0].real(), 0.5 * product[1].real(), 0.5 * product[2].real()}};
}

}

namespace WaveOptics {

// Fraunhofer single-slit irradiance at transverse screen coordinate x (m),
// distance z (m), slit width a (m), vacuum wavelength lambda (m), and on-axis
// irradiance (W m^-2). Assumes a uniformly illuminated, narrow slit and the
// far-field regime; near-field Fresnel diffraction is not represented here.
inline double singleSlitFraunhoferIrradiance(double xMetres, double distanceMetres,
	double slitWidthMetres, double vacuumWavelengthMetres, double onAxisIrradiance) {
	if (!std::isfinite(xMetres) || !std::isfinite(onAxisIrradiance) || onAxisIrradiance < 0.0) {
		throw std::invalid_argument("screen coordinate and non-negative on-axis irradiance are required");
	}
	NumericalMethods::requirePositiveFinite(distanceMetres, "distance must be positive and finite");
	NumericalMethods::requirePositiveFinite(slitWidthMetres, "slit width must be positive and finite");
	NumericalMethods::requirePositiveFinite(vacuumWavelengthMetres,
		"wavelength must be positive and finite");
	const double sinTheta = xMetres / std::hypot(xMetres, distanceMetres);
	const double beta = 3.14159265358979323846 * slitWidthMetres * sinTheta
		/ vacuumWavelengthMetres;
	const double sinc = beta == 0.0 ? 1.0 : std::sin(beta) / beta;
	return onAxisIrradiance * sinc * sinc;
}

}

namespace OpticalMaterials {

// Power reflectance at normal incidence for a lossless, non-magnetic dielectric
// interface with positive refractive indices; Fresnel equation, dimensionless.
inline double normalIncidenceReflectance(double incidentIndex, double transmittedIndex) {
	NumericalMethods::requirePositiveFinite(incidentIndex,
		"incident refractive index must be positive and finite");
	NumericalMethods::requirePositiveFinite(transmittedIndex,
		"transmitted refractive index must be positive and finite");
	const double ratio = (incidentIndex - transmittedIndex) / (incidentIndex + transmittedIndex);
	return ratio * ratio;
}

// Intensity transmittance through a homogeneous absorber: Beer-Lambert law.
// Absorption coefficient is m^-1 and path length is m; assumes no scattering.
inline double beerLambertTransmittance(double absorptionCoefficientPerMetre,
	double pathLengthMetres) {
	if (!std::isfinite(absorptionCoefficientPerMetre) || absorptionCoefficientPerMetre < 0.0
		|| !std::isfinite(pathLengthMetres) || pathLengthMetres < 0.0) {
		throw std::invalid_argument("absorption coefficient and path length must be finite and non-negative");
	}
	return std::exp(-absorptionCoefficientPerMetre * pathLengthMetres);
}

}

namespace QuantumOptics {
using ComplexAmplitude = std::complex<double>;

// Coherent amplitudes must share field units, frequency, polarization and
// phase reference; amplitude is the complex electric-field phasor.
inline ComplexAmplitude combineCoherentAmplitudes(
	const std::vector<ComplexAmplitude>& amplitudes) {
	ComplexAmplitude sum{};
	for (const auto& amplitude : amplitudes) {
		if (!std::isfinite(amplitude.real()) || !std::isfinite(amplitude.imag())) {
			throw std::invalid_argument("complex field amplitudes must be finite");
		}
		sum += amplitude;
	}
	return sum;
}

}

namespace QuantumProbability {

// Irradiance-like magnitude squared for two partially coherent field amplitudes.
// The complex degree of coherence gamma is dimensionless and must satisfy |gamma|<=1.
inline double twoPathPartiallyCoherentIntensity(
	const QuantumOptics::ComplexAmplitude& first,
	const QuantumOptics::ComplexAmplitude& second,
	const QuantumOptics::ComplexAmplitude& degreeOfCoherence) {
	const auto finite = [](const QuantumOptics::ComplexAmplitude& value) {
		return std::isfinite(value.real()) && std::isfinite(value.imag());
	};
	if (!finite(first) || !finite(second) || !finite(degreeOfCoherence)
		|| std::abs(degreeOfCoherence) > 1.0) {
		throw std::invalid_argument("field amplitudes must be finite and coherence magnitude must not exceed one");
	}
	const double intensity = std::norm(first) + std::norm(second)
		+ 2.0 * std::real(degreeOfCoherence * first * std::conj(second));
	if (intensity < 0.0 && intensity > -1e-12 * (std::norm(first) + std::norm(second))) return 0.0;
	if (!std::isfinite(intensity) || intensity < 0.0) {
		throw std::overflow_error("partially coherent intensity is invalid");
	}
	return intensity;
}

// Idealized broadband-independent photodetection rate (s^-1) for a coherent
// monochromatic field: eta * R(lambda) * irradiance * detector area / (h nu).
// Assumes linear response, one photon per detected event, and supplied spectral
// sensitivity and efficiency in [0,1]; it does not model nonclassical states.
inline double coherentStateDetectionRate(double irradianceWattsPerSquareMetre,
	double detectorAreaSquareMetres, double frequencyHz, double efficiency,
	double spectralSensitivity = 1.0) {
	if (!std::isfinite(irradianceWattsPerSquareMetre) || irradianceWattsPerSquareMetre < 0.0
		|| !std::isfinite(detectorAreaSquareMetres) || detectorAreaSquareMetres < 0.0) {
		throw std::invalid_argument("irradiance and detector area must be finite and non-negative");
	}
	NumericalMethods::requirePositiveFinite(frequencyHz, "frequency must be positive and finite");
	NumericalMethods::requireUnitInterval(efficiency, "efficiency must be in [0,1]");
	NumericalMethods::requireUnitInterval(spectralSensitivity,
		"spectral sensitivity must be in [0,1]");
	const double rate = irradianceWattsPerSquareMetre * detectorAreaSquareMetres
		* efficiency * spectralSensitivity / OpticalPhysics::photonEnergy(frequencyHz);
	if (!std::isfinite(rate)) throw std::overflow_error("detection rate overflowed");
	return rate;
}

// Count distribution for a coherent state integrated over an exposure interval:
// ideal shot-noise-limited counts are Poisson distributed with mean rate * time.
inline std::uint64_t sampleCoherentDetectionCount(double detectionRatePerSecond,
	double exposureSeconds, std::mt19937_64& generator) {
	if (!std::isfinite(detectionRatePerSecond) || detectionRatePerSecond < 0.0
		|| !std::isfinite(exposureSeconds) || exposureSeconds < 0.0) {
		throw std::invalid_argument("rate and exposure must be finite and non-negative");
	}
	const double mean = detectionRatePerSecond * exposureSeconds;
	if (!std::isfinite(mean)) throw std::invalid_argument("expected detection count overflowed");
	std::poisson_distribution<std::uint64_t> distribution(mean);
	return distribution(generator);
}

}

namespace SpectralRadiometry {

// Planck spectral radiance per unit wavelength (W sr^-1 m^-3) for an ideal
// blackbody at temperature kelvin and vacuum wavelength metres. The expression
// is wavelength-domain Planck's law; numerical overflow safely tends to zero.
inline double planckSpectralRadiance(double wavelengthMetres, double temperatureKelvin) {
	NumericalMethods::requirePositiveFinite(wavelengthMetres,
		"wavelength must be positive and finite");
	NumericalMethods::requirePositiveFinite(temperatureKelvin,
		"temperature must be positive and finite");
	constexpr double hc = PhysicalConstants::PlanckConstant * PhysicalConstants::SpeedOfLight;
	constexpr double c1 = 2.0 * PhysicalConstants::PlanckConstant
		* PhysicalConstants::SpeedOfLight * PhysicalConstants::SpeedOfLight;
	const double exponent = hc / (wavelengthMetres * PhysicalConstants::BoltzmannConstant
		* temperatureKelvin);
	if (!std::isfinite(exponent) || exponent > 700.0) return 0.0;
	return c1 / (std::pow(wavelengthMetres, 5.0) * std::expm1(exponent));
}

}

}
