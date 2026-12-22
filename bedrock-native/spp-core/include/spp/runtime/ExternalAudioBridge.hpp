#pragma once

#include "spp/runtime/AudioBackend.hpp"
#include "spp/runtime/EfxGraph.hpp"

namespace spp::runtime {

// C++ ABI-neutral callback table for an external audio implementation.
// SPP owns the acoustic model and calls this narrow boundary. A platform layer
// may bind it to the selectively reused SPZR FMOD/OpenAL bridge without making
// SPZR's acoustic types or controller part of SPP's core.
struct ExternalAudioBridgeV1 {
    static constexpr std::uint32_t kAbiVersion = 2;
    std::uint32_t abiVersion = kAbiVersion;
    void* context = nullptr;

    bool (*isValid)(void*, AudioSourceHandle) noexcept = nullptr;
    bool (*setSpatialState)(void*, AudioSourceHandle,
                            const SpatialSourceState&) noexcept = nullptr;
    bool (*applyDirectMuffle)(void*, AudioSourceHandle,
                              const acoustics::MuffleFilterParameters&) noexcept = nullptr;
    bool (*applyReverb)(void*, AudioSourceHandle,
                        const acoustics::EaxReverbParameters&) noexcept = nullptr;
    void (*resetEffects)(void*, AudioSourceHandle) noexcept = nullptr;
    bool (*applyEcho)(void*, AudioSourceHandle, const EchoParameters&) noexcept = nullptr;
    bool (*applyLowPass)(void*, AudioSourceHandle, const LowPassParameters&) noexcept = nullptr;
    bool (*setEfxRouting)(void*, AudioSourceHandle, const EfxGraphState&) noexcept = nullptr;
};

struct ExternalAudioBridgeCapabilities {
    bool valid = false;
    bool spatialState = false;
    bool directMuffle = false;
    bool reverb = false;
    bool reset = false;
    bool echo = false;
    bool lowPass = false;
    bool efxRouting = false;
};

// Adapter intentionally contains no FMOD/OpenAL headers. This keeps the SPP
// engine portable and lets the Android integration supply the bridge at runtime.
class ExternalAudioBridgeBackend final : public AudioBackend {
public:
    explicit ExternalAudioBridgeBackend(ExternalAudioBridgeV1 bridge) noexcept;

    bool isValid(AudioSourceHandle source) const override;
    bool setSpatialState(AudioSourceHandle source,
                         const SpatialSourceState& state) override;
    bool applyDirectMuffle(AudioSourceHandle source,
                           const acoustics::MuffleFilterParameters& parameters) override;
    bool applyReverb(AudioSourceHandle source,
                     const acoustics::EaxReverbParameters& parameters) override;
    void resetEffects(AudioSourceHandle source) override;
    bool applyEcho(AudioSourceHandle source, const EchoParameters& parameters);
    bool applyLowPass(AudioSourceHandle source, const LowPassParameters& parameters);
    bool setEfxRouting(AudioSourceHandle source, const EfxGraphState& state);

    ExternalAudioBridgeCapabilities capabilities() const noexcept;
    bool readyForSPP() const noexcept;
    bool readyForFullEfx() const noexcept;

private:
    ExternalAudioBridgeV1 bridge_{};
};

} // namespace spp::runtime
