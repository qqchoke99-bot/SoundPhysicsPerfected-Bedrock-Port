#pragma once

// AArch64 Top-Byte-Ignore: Android Bedrock returns pointers with tag bits in
// the top byte (Scudo / MTE / HWASan style). A raw tagged address fails range
// checks against /proc/self/maps even though the memory is valid. Strip the tag
// for our own range checks and reads. Pointers handed back to game code stay
// tagged, which the hardware accepts.

#include <cstdint>

namespace spp_bedrock::tag {

inline constexpr std::uintptr_t kUntagMask = 0x00FFFFFFFFFFFFFFULL;

inline std::uintptr_t untagAddress(std::uintptr_t raw) noexcept {
#if defined(__aarch64__)
    return raw & kUntagMask;
#else
    return raw;
#endif
}

inline const void *untagPointer(const void *ptr) noexcept {
    return reinterpret_cast<const void *>(untagAddress(reinterpret_cast<std::uintptr_t>(ptr)));
}

} // namespace spp_bedrock::tag
