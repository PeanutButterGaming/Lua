#pragma once

#include <cstdint>
#include <stdexcept>

namespace RendererLibrary::Morton3D {

inline constexpr int CoordinateBits = 21;
inline constexpr std::int64_t CoordinateBias = std::int64_t{1} << (CoordinateBits - 1);
inline constexpr std::int64_t MinimumCoordinate = -CoordinateBias;
inline constexpr std::int64_t MaximumCoordinate = CoordinateBias - 1;

inline std::uint64_t spread(std::uint32_t value) noexcept {
	std::uint64_t bits = value & 0x1fffffU;
	bits = (bits | (bits << 32)) & 0x1f00000000ffffULL;
	bits = (bits | (bits << 16)) & 0x1f0000ff0000ffULL;
	bits = (bits | (bits << 8)) & 0x100f00f00f00f00fULL;
	bits = (bits | (bits << 4)) & 0x10c30c30c30c30c3ULL;
	bits = (bits | (bits << 2)) & 0x1249249249249249ULL;
	return bits;
}

inline std::uint32_t compact(std::uint64_t bits) noexcept {
	bits &= 0x1249249249249249ULL;
	bits = (bits ^ (bits >> 2)) & 0x10c30c30c30c30c3ULL;
	bits = (bits ^ (bits >> 4)) & 0x100f00f00f00f00fULL;
	bits = (bits ^ (bits >> 8)) & 0x1f0000ff0000ffULL;
	bits = (bits ^ (bits >> 16)) & 0x1f00000000ffffULL;
	bits = (bits ^ (bits >> 32)) & 0x1fffffULL;
	return static_cast<std::uint32_t>(bits);
}

inline bool tryEncode(std::int64_t x, std::int64_t y, std::int64_t z,
	std::uint64_t& code) noexcept {
	if (x < MinimumCoordinate || x > MaximumCoordinate
		|| y < MinimumCoordinate || y > MaximumCoordinate
		|| z < MinimumCoordinate || z > MaximumCoordinate) {
		return false;
	}
	const auto ux = static_cast<std::uint32_t>(x + CoordinateBias);
	const auto uy = static_cast<std::uint32_t>(y + CoordinateBias);
	const auto uz = static_cast<std::uint32_t>(z + CoordinateBias);
	code = spread(ux) | (spread(uy) << 1) | (spread(uz) << 2);
	return true;
}

inline std::uint64_t encode(std::int64_t x, std::int64_t y, std::int64_t z) {
	std::uint64_t code = 0;
	if (!tryEncode(x, y, z, code)) {
		throw std::out_of_range("Morton coordinate exceeds signed 21-bit range");
	}
	return code;
}

inline void decode(std::uint64_t code, std::int64_t& x, std::int64_t& y,
	std::int64_t& z) noexcept {
	x = static_cast<std::int64_t>(compact(code)) - CoordinateBias;
	y = static_cast<std::int64_t>(compact(code >> 1)) - CoordinateBias;
	z = static_cast<std::int64_t>(compact(code >> 2)) - CoordinateBias;
}

}
