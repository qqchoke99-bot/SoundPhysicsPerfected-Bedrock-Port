#pragma once

// Exact, collision-free packing of a block coordinate into 64 bits, used as the
// per-frame solidity cache key. x and z are limited to +/-2^25 (Bedrock's world
// limit is about +/-30M); y must lie in [-64, 320). Out-of-range coordinates
// are not cached.

#include <cstdint>

namespace spp_bedrock::blockkey {

inline constexpr std::int32_t kHalfRangeXZ = 1 << 25;
inline constexpr std::int32_t kMinY = -64;
inline constexpr std::int32_t kMaxYExclusive = 320;

// Returns false when the coordinate cannot be packed exactly.
inline bool pack(std::int32_t x, std::int32_t y, std::int32_t z, std::uint64_t &key) noexcept {
    if (x < -kHalfRangeXZ || x >= kHalfRangeXZ || z < -kHalfRangeXZ || z >= kHalfRangeXZ)
        return false;
    if (y < kMinY || y >= kMaxYExclusive)
        return false;
    const auto ux = static_cast<std::uint64_t>(static_cast<std::int64_t>(x) + kHalfRangeXZ); // 26 bits
    const auto uz = static_cast<std::uint64_t>(static_cast<std::int64_t>(z) + kHalfRangeXZ); // 26 bits
    const auto uy = static_cast<std::uint64_t>(static_cast<std::int64_t>(y) - kMinY);        // 9 bits
    key = (ux << 35) | (uz << 9) | uy;
    return true;
}

} // namespace spp_bedrock::blockkey
