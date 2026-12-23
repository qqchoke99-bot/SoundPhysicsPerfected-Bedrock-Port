#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace spp_bedrock {

// One live FMOD 3D channel observed through the game's own audio calls.
struct FmodChannelInfo {
    void *channel = nullptr;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    bool hasPosition = false;
    std::string soundName;
    float baseVolume = 1.0f;
    float basePitch = 1.0f;
    float lastSetVolume = -1.0f;
    float lastSetPitch = -1.0f;
};

// Observes FMOD source creation and 3D placement by hooking the exported
// FMOD C++ wrappers in libfmod.so (playSound / set3DAttributes /
// set3DListenerAttributes). These are exported symbols, so no game signatures
// are needed and the tap survives game updates as long as FMOD's ABI holds.
//
// Detours call the original first and never drop a call. All detour work is
// bounded bookkeeping; no logging, allocation-heavy work, or world access
// happens inside them beyond a short mutex-protected registry update.
class FmodTap {
  public:
    // Resolves libfmod.so and installs the three detours. Returns false (and
    // leaves the mod inactive) when the library or a required symbol is
    // missing. Safe to call once; a second call is a no-op success.
    static bool install();
    static void uninstall() noexcept;
    [[nodiscard]] static bool installed() noexcept;
    // Handle of the resolved libfmod.so, or nullptr before install(). Used by the
    // EFX-only DSP probe to resolve FMOD's C API.
    [[nodiscard]] static void *libraryHandle() noexcept;

    // Copy of the currently tracked channels (game thread only).
    static std::vector<FmodChannelInfo> snapshot();

    // Applies SPP-computed gain/pitch to one channel. Fail-open: missing
    // symbols or a dead channel are silently skipped.
    static void applyGainPitch(void *channel, float gain, float pitch) noexcept;

    // Drops finished channels (isPlaying == false) and caps the registry.
    static void reapFinished();

    [[nodiscard]] static std::uint64_t playSoundCalls() noexcept;
    [[nodiscard]] static std::uint64_t positionedSources() noexcept;
    // Explicit 3D world channels seen (eligible for SPP).
    [[nodiscard]] static std::uint64_t world3DCalls() noexcept;
    // 2D, menu/UI, or unknown-mode channels seen (never processed).
    [[nodiscard]] static std::uint64_t excludedCalls() noexcept;

  public:
    static void noteChannel(void *channel, const char *soundName) noexcept;
    static void excludeChannel(void *channel) noexcept;
    static void notePosition(void *channel, float x, float y, float z, float vx, float vy, float vz,
                             bool hasVelocity) noexcept;

  private:
};

} // namespace spp_bedrock
