#pragma once

#include <atomic>
#include <cstddef>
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

    // Per-stage counters for onFrame. Each count is the number of times the
    // frame reached that stage, so a stalled stage is visible in logcat.
    enum class Stage : std::size_t {
        ConfigOff,
        NoPlayer,
        NoEye,
        NoRegion,
        NoWorld,
        NoEmitters,
        Traced,
        EmitterNoPosition,
        EmitterBlacklisted,
        EmitterOutOfRange,
        EmitterNonFinite,
        PlayerNoGetter,
        PlayerCallThrew,
        PlayerNull,
        PlayerSameAsClient,
        PlayerUnreadable,
        Count,
    };
    [[nodiscard]] static std::uint64_t stageCount(Stage stage) noexcept;
    // Wall time of the last and the slowest trace-and-apply pass, in microseconds.
    [[nodiscard]] static std::uint64_t lastTraceMicros() noexcept;
    [[nodiscard]] static std::uint64_t maxTraceMicros() noexcept;

  public:
    static std::uint64_t onFrame(void *clientInstance) noexcept;

  private:
};

} // namespace spp_bedrock
