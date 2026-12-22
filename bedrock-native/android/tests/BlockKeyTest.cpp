// Host test: block cache keys are exact and collision-free.
#include "runtime/BlockKey.hpp"

#include <cstdint>
#include <cstdio>
#include <unordered_set>

using namespace spp_bedrock::blockkey;

int main() {
    int fails = 0;
    std::unordered_set<std::uint64_t> seen;
    std::uint64_t key = 0;
    int packed = 0;
    // Dense grid around the origin plus the extremes of the world range.
    for (std::int32_t x = -40; x <= 40; ++x)
        for (std::int32_t z = -40; z <= 40; ++z)
            for (std::int32_t y = kMinY; y < kMaxYExclusive; ++y)
                if (pack(x, y, z, key)) {
                    ++packed;
                    if (!seen.insert(key).second) ++fails;
                }
    const std::int32_t extremes[] = {-kHalfRangeXZ, kHalfRangeXZ - 1, 30000000, -30000000};
    for (auto x : extremes)
        for (auto z : extremes)
            for (auto y : {kMinY, kMaxYExclusive - 1}) {
                if (!pack(x, y, z, key)) { ++fails; continue; }
                ++packed;
                if (!seen.insert(key).second) ++fails;
            }
    if (pack(kHalfRangeXZ, 0, 0, key)) { ++fails; std::printf("FAIL: out-of-range x packed\n"); }
    if (pack(0, kMaxYExclusive, 0, key)) { ++fails; std::printf("FAIL: out-of-range y packed\n"); }
    if (pack(0, kMinY - 1, 0, key)) { ++fails; std::printf("FAIL: out-of-range y packed\n"); }
    std::printf("packed=%d unique=%zu fails=%d\n", packed, seen.size(), fails);
    std::printf("%s\n", fails == 0 ? "ALL PASS" : "FAILED");
    return fails != 0;
}
