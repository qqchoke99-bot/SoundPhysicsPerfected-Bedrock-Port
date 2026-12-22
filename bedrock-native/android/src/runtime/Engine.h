#pragma once

#include <atomic>
#include <cstdint>

#include "mod/Config.h"

namespace spp_bedrock {

// Hooks ClientInstance::update(bool, bool) (primary vtable slot 24) and runs
// the SPP listener-origin trace on the game thread at a throttled cadence.
// The detour always calls the original first and returns its result
// untouched; every failure path is a no-op (fail open to vanilla audio).
class Engine {
  public:
    // Resolves the update entry (RTTI vtable slot 24, cross-checked against
    // the byte signature and the exact-build RVA gate) and installs the hook.
    // Returns false when the target cannot be proven — nothing is hooked.
    static bool install();
    static void uninstall() noexcept;
    [[nodiscard]] static bool installed() noexcept;

    static void setConfig(const ModConfig &config);
    static void setActive(bool active) noexcept;

    [[nodiscard]] static std::uint64_t frameCount() noexcept;
    [[nodiscard]] static std::uint64_t traceCount() noexcept;

  public:
    static std::uint64_t onFrame(void *clientInstance) noexcept;

  private:
};

} // namespace spp_bedrock
