#pragma once

#include "RenderingPhysics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace RendererLibrary::RenderingPhysics::Spacetime {

using Position = std::array<double, 4>;
using FourVector = std::array<double, 4>;
using Tensor = std::array<std::array<double, 4>, 4>;
using MetricDerivatives = std::array<Tensor, 4>;
using ChristoffelSymbols = std::array<std::array<std::array<double, 4>, 4>, 4>;

inline constexpr double Pi = 3.141592653589793238462643383279502884;

inline void requireFinite(double value, const char* message) {
	if (!std::isfinite(value)) throw std::invalid_argument(message);
}

inline Tensor inverseMetric(const Tensor& metric) {
	std::array<std::array<double, 8>, 4> augmented{};
	for (std::size_t row = 0; row < 4; ++row) {
		for (std::size_t column = 0; column < 4; ++column) {
			requireFinite(metric[row][column], "metric components must be finite");
			augmented[row][column] = metric[row][column];
		}
		augmented[row][row + 4] = 1.0;
	}
	for (std::size_t column = 0; column < 4; ++column) {
		std::size_t pivot = column;
		for (std::size_t row = column + 1; row < 4; ++row) {
			if (std::abs(augmented[row][column]) > std::abs(augmented[pivot][column])) {
				pivot = row;
			}
		}
		if (std::abs(augmented[pivot][column]) <= 1.0e-15) {
			throw std::invalid_argument("metric tensor is singular");
		}
		std::swap(augmented[pivot], augmented[column]);
		const double divisor = augmented[column][column];
		for (double& value : augmented[column]) value /= divisor;
		for (std::size_t row = 0; row < 4; ++row) {
			if (row == column) continue;
			const double factor = augmented[row][column];
			for (std::size_t entry = 0; entry < 8; ++entry) {
				augmented[row][entry] -= factor * augmented[column][entry];
			}
		}
	}
	Tensor inverse{};
	for (std::size_t row = 0; row < 4; ++row) {
		for (std::size_t column = 0; column < 4; ++column) {
			inverse[row][column] = augmented[row][column + 4];
		}
	}
	return inverse;
}

class Metric {
public:
	virtual ~Metric() = default;
	virtual Tensor evaluate(const Position& position) const = 0;

	virtual MetricDerivatives derivatives(const Position& position) const {
		MetricDerivatives result{};
		for (std::size_t coordinate = 0; coordinate < 4; ++coordinate) {
			Position lower = position;
			Position upper = position;
			const double step = std::max(1.0e-6, std::abs(position[coordinate]) * 1.0e-6);
			lower[coordinate] -= step;
			upper[coordinate] += step;
			const Tensor lowerMetric = evaluate(lower);
			const Tensor upperMetric = evaluate(upper);
			for (std::size_t row = 0; row < 4; ++row) {
				for (std::size_t column = 0; column < 4; ++column) {
					result[coordinate][row][column] =
						(upperMetric[row][column] - lowerMetric[row][column]) / (2.0 * step);
				}
			}
		}
		return result;
	}
};

class MinkowskiMetric final : public Metric {
public:
	Tensor evaluate(const Position&) const override {
		Tensor metric{};
		metric[0][0] = -1.0;
		metric[1][1] = metric[2][2] = metric[3][3] = 1.0;
		return metric;
	}

	MetricDerivatives derivatives(const Position&) const override { return {}; }
};

class WeakFieldPointMassMetric final : public Metric {
public:
	explicit WeakFieldPointMassMetric(double massKilograms) : mass_(massKilograms) {
		NumericalMethods::requirePositiveFinite(mass_, "mass must be positive and finite");
	}

	Tensor evaluate(const Position& position) const override {
		const double radius = std::hypot(position[1], position[2], position[3]);
		NumericalMethods::requirePositiveFinite(radius, "point-mass metric is undefined at the source");
		const double potential = -PhysicalConstants::GravitationalConstant * mass_ / radius;
		const double correction = 2.0 * potential
			/ (PhysicalConstants::SpeedOfLight * PhysicalConstants::SpeedOfLight);
		if (std::abs(correction) > 0.01) {
			throw std::domain_error("weak-field metric requires |2 Phi/c^2| <= 0.01");
		}
		Tensor metric{};
		metric[0][0] = -(1.0 + correction);
		for (std::size_t axis = 1; axis < 4; ++axis) metric[axis][axis] = 1.0 - correction;
		return metric;
	}

	MetricDerivatives derivatives(const Position& position) const override {
		MetricDerivatives result{};
		const double radius = std::hypot(position[1], position[2], position[3]);
		NumericalMethods::requirePositiveFinite(radius, "point-mass metric is undefined at the source");
		const double factor = -2.0 * PhysicalConstants::GravitationalConstant * mass_
			/ (PhysicalConstants::SpeedOfLight * PhysicalConstants::SpeedOfLight
				* radius * radius * radius);
		for (std::size_t coordinate = 1; coordinate < 4; ++coordinate) {
			const double derivative = factor * position[coordinate];
			for (std::size_t component = 0; component < 4; ++component) {
				result[coordinate][component][component] = derivative;
			}
		}
		return result;
	}

private:
	double mass_;
};

class SchwarzschildMetric final : public Metric {
public:
	explicit SchwarzschildMetric(double massKilograms) : mass_(massKilograms) {
		NumericalMethods::requirePositiveFinite(mass_, "mass must be positive and finite");
	}

	double gravitationalRadiusMetres() const {
		return PhysicalConstants::GravitationalConstant * mass_
			/ (PhysicalConstants::SpeedOfLight * PhysicalConstants::SpeedOfLight);
	}
	double eventHorizonRadiusMetres() const { return 2.0 * gravitationalRadiusMetres(); }
	double photonSphereRadiusMetres() const { return 3.0 * gravitationalRadiusMetres(); }
	double criticalImpactParameterMetres() const { return 3.0 * std::sqrt(3.0) * gravitationalRadiusMetres(); }

	Tensor evaluate(const Position& position) const override {
		const double radius = position[1];
		NumericalMethods::requirePositiveFinite(radius, "Schwarzschild radial coordinate must be positive");
		if (radius <= eventHorizonRadiusMetres()) {
			throw std::domain_error("Schwarzschild coordinates are only supported outside the horizon");
		}
		const double theta = position[2];
		const double f = 1.0 - eventHorizonRadiusMetres() / radius;
		Tensor metric{};
		metric[0][0] = -f;
		metric[1][1] = 1.0 / f;
		metric[2][2] = radius * radius;
		metric[3][3] = radius * radius * std::sin(theta) * std::sin(theta);
		return metric;
	}

	MetricDerivatives derivatives(const Position& position) const override {
		const double radius = position[1];
		NumericalMethods::requirePositiveFinite(radius, "Schwarzschild radial coordinate must be positive");
		if (radius <= eventHorizonRadiusMetres()) {
			throw std::domain_error("Schwarzschild coordinates are only supported outside the horizon");
		}
		const double theta = position[2];
		const double sine = std::sin(theta);
		const double cosine = std::cos(theta);
		const double horizon = eventHorizonRadiusMetres();
		const double f = 1.0 - horizon / radius;
		MetricDerivatives result{};
		result[1][0][0] = -horizon / (radius * radius);
		result[1][1][1] = -horizon / (radius * radius * f * f);
		result[1][2][2] = 2.0 * radius;
		result[1][3][3] = 2.0 * radius * sine * sine;
		result[2][3][3] = 2.0 * radius * radius * sine * cosine;
		return result;
	}

private:
	double mass_;
};

inline ChristoffelSymbols christoffelSymbols(const Metric& metric, const Position& position) {
	const Tensor inverse = inverseMetric(metric.evaluate(position));
	const MetricDerivatives derivative = metric.derivatives(position);
	ChristoffelSymbols result{};
	for (std::size_t upper = 0; upper < 4; ++upper) {
		for (std::size_t first = 0; first < 4; ++first) {
			for (std::size_t second = 0; second < 4; ++second) {
				for (std::size_t contracted = 0; contracted < 4; ++contracted) {
					result[upper][first][second] += 0.5 * inverse[upper][contracted]
						* (derivative[first][contracted][second]
							+ derivative[second][contracted][first]
							- derivative[contracted][first][second]);
				}
			}
		}
	}
	return result;
}

inline double metricInnerProduct(const Tensor& metric, const FourVector& first,
	const FourVector& second) {
	double result = 0.0;
	for (std::size_t row = 0; row < 4; ++row) {
		for (std::size_t column = 0; column < 4; ++column) {
			result += metric[row][column] * first[row] * second[column];
		}
	}
	return result;
}

inline double nullConstraint(const Metric& metric, const Position& position,
	const FourVector& contravariantMomentum) {
	return metricInnerProduct(metric.evaluate(position), contravariantMomentum,
		contravariantMomentum);
}

inline double properTimeSeconds(const Tensor& metric,
	const std::array<double, 4>& coordinateDisplacement) {
	const double intervalSquared = metricInnerProduct(metric, coordinateDisplacement,
		coordinateDisplacement);
	if (!std::isfinite(intervalSquared) || intervalSquared >= 0.0) {
		throw std::domain_error("proper time requires a timelike displacement");
	}
	return std::sqrt(-intervalSquared) / PhysicalConstants::SpeedOfLight;
}

inline double weakFieldPointMassDeflectionRadians(double massKilograms,
	double impactParameterMetres) {
	NumericalMethods::requirePositiveFinite(massKilograms, "mass must be positive and finite");
	NumericalMethods::requirePositiveFinite(impactParameterMetres,
		"impact parameter must be positive and finite");
	const double gravitationalRadius = PhysicalConstants::GravitationalConstant * massKilograms
		/ (PhysicalConstants::SpeedOfLight * PhysicalConstants::SpeedOfLight);
	if (gravitationalRadius / impactParameterMetres > 0.01) {
		throw std::domain_error("weak-field deflection requires r_g / b <= 0.01");
	}
	return 4.0 * gravitationalRadius / impactParameterMetres;
}

}
