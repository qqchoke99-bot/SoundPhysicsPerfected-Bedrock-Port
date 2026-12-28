#pragma once

// SPP-owned OpenAL Soft EFX adapter.
//
// This file implements SPP core's ExternalAudioBridgeV1 table (ABI v2) using
// only the public OpenAL / ALC / EFX API. It contains no SPZR code and no
// FMOD headers. SPP core never includes this file.
//
// Scope of this milestone: EFX objects, parameter mapping, auxiliary sends,
// and per-source direct/send filters. It does NOT yet move Minecraft's FMOD
// channel PCM into OpenAL sources. Without that transport, nothing audible
// changes on device, and the adapter is only verified by host tests.
//
// Threading: every method must be called from one control thread (the game
// thread). Nothing here may run in an audio/mixer callback.
//
// Parameter policy (no silent loss):
//   * A value outside the OpenAL range is clamped to that range and counted in
//     stats().clampedParams. A non-finite value counts the same way and is
//     replaced with the range minimum.
//   * A request the device or this mapping cannot honour (for example an effect
//     the device lacks, a Direct route used as a send, or more routes than the
//     device has sends) returns false and is counted in stats().rejectedCalls.
//   * EAX properties that SPP has no control for are NOT set (see
//     kUnmappedEaxProperties below). They stay at the OpenAL default.
//
// Shared versus per-source state:
//   * EAX reverb and echo are one shared effect slot each, because OpenAL
//     effect slots are global. applyReverb/applyEcho therefore update the
//     shared slot. Each parameter change is counted in sharedReverbUpdates /
//     sharedEchoUpdates. If several sources ask for different parameter sets in
//     the same frame, the last one wins. That is a real limit of this mapping.
//   * Direct muffle and direct low-pass are stored per source and multiplied
//     into one AL_DIRECT_FILTER, so neither overwrites the other.
//   * Send gain (SPP sendFilterGain/sendFilterGainHF plus EfxSendState.sendGain)
//     is applied per source through the send filter.

#include <cstdint>
#include <unordered_map>

#include <AL/al.h>
#include <AL/alc.h>

#include "spp/runtime/ExternalAudioBridge.hpp"

namespace spp_bedrock::audio {

// EAX properties that have no SPP control and are therefore left at OpenAL's
// default. Listed so the gap is explicit, not hidden.
inline constexpr const char *kUnmappedEaxProperties[] = {
    "AL_EAXREVERB_REFLECTIONS_PAN",
    "AL_EAXREVERB_LATE_REVERB_PAN",
    "AL_EAXREVERB_DECAY_HFLIMIT",
};

struct OpenAlEfxStats {
    std::uint64_t clampedParams = 0;      // values clamped to an OpenAL range
    std::uint64_t alErrors = 0;           // AL errors seen after our calls
    std::uint64_t rejectedCalls = 0;      // unsupported or invalid requests
    std::uint64_t sharedReverbUpdates = 0; // shared reverb slot reloads
    std::uint64_t sharedEchoUpdates = 0;   // shared echo slot reloads
};

class OpenAlEfxAdapter {
  public:
    OpenAlEfxAdapter() = default;
    ~OpenAlEfxAdapter();
    OpenAlEfxAdapter(const OpenAlEfxAdapter &) = delete;
    OpenAlEfxAdapter &operator=(const OpenAlEfxAdapter &) = delete;

    // Opens `deviceName` (nullptr = default), creates a context, and probes EFX.
    // Returns false and leaves nothing open on failure. alcMakeContextCurrent is
    // process-wide: this context becomes the current OpenAL context for every
    // thread that has not set its own. Do not call init while other code in the
    // process uses OpenAL.
    bool init(const char *deviceName) noexcept;
    // Opens an ALC_SOFT_loopback device that renders into memory. Used by the
    // wet renderer, which pulls rendered PCM instead of playing it.
    bool initLoopback(int sampleRate, ALCenum channels, ALCenum sampleType) noexcept;
    void shutdown() noexcept;
    [[nodiscard]] bool ready() const noexcept { return mContext != nullptr; }

    [[nodiscard]] bool hasEaxReverb() const noexcept { return mHasEaxReverb; }
    [[nodiscard]] bool hasEcho() const noexcept { return mHasEcho; }
    [[nodiscard]] bool hasFilters() const noexcept { return mHasFilters; }
    // Auxiliary sends per source reported by the device. Do not assume six.
    [[nodiscard]] int auxiliarySends() const noexcept { return mAuxSends; }

    // Creates the OpenAL source and its filters for an SPP handle.
    bool registerSource(spp::runtime::AudioSourceHandle handle) noexcept;
    void releaseSource(spp::runtime::AudioSourceHandle handle) noexcept;

    // SPP ExternalAudioBridgeV1 operations. Each returns false for an unknown
    // source or an unsupported request, and counts it.
    bool isValid(spp::runtime::AudioSourceHandle source) const noexcept;
    bool setSpatialState(spp::runtime::AudioSourceHandle source,
                         const spp::runtime::SpatialSourceState &state) noexcept;
    bool applyDirectMuffle(spp::runtime::AudioSourceHandle source,
                           const spp::acoustics::MuffleFilterParameters &parameters) noexcept;
    bool applyReverb(spp::runtime::AudioSourceHandle source,
                     const spp::acoustics::EaxReverbParameters &parameters) noexcept;
    void resetEffects(spp::runtime::AudioSourceHandle source) noexcept;
    bool applyEcho(spp::runtime::AudioSourceHandle source,
                   const spp::runtime::EchoParameters &parameters) noexcept;
    bool applyLowPass(spp::runtime::AudioSourceHandle source,
                      const spp::runtime::LowPassParameters &parameters) noexcept;
    bool setEfxRouting(spp::runtime::AudioSourceHandle source,
                       const spp::runtime::EfxGraphState &state) noexcept;

    // The table to pass to SPP core. `context` points at this adapter, which
    // must outlive the table.
    [[nodiscard]] spp::runtime::ExternalAudioBridgeV1 bridge() noexcept;

    [[nodiscard]] const OpenAlEfxStats &stats() const noexcept { return mStats; }

    // Read-back accessors for host tests.
    [[nodiscard]] ALuint sourceOf(spp::runtime::AudioSourceHandle handle) const noexcept;
    [[nodiscard]] ALCdevice *device() const noexcept { return mDevice; }
    [[nodiscard]] ALuint directFilterForTest(spp::runtime::AudioSourceHandle handle) const noexcept;
    [[nodiscard]] ALuint reverbSendFilterForTest(spp::runtime::AudioSourceHandle handle) const noexcept;
    // OpenAL Soft cannot query AL_AUXILIARY_SEND_FILTER or AL_DIRECT_FILTER
    // (alGetSource* returns AL_INVALID_ENUM). Send routing is therefore checked
    // through the adapter's record of what it set, plus the absence of AL errors.
    [[nodiscard]] int reverbSendIndexForTest(spp::runtime::AudioSourceHandle handle) const noexcept;
    [[nodiscard]] int echoSendIndexForTest(spp::runtime::AudioSourceHandle handle) const noexcept;
    [[nodiscard]] ALuint reverbSlotForTest() const noexcept { return mReverbSlot; }
    [[nodiscard]] ALuint echoSlotForTest() const noexcept { return mEchoSlot; }

  private:
    bool finishInit() noexcept;

    struct SourceRecord {
        ALuint source = 0;
        ALuint directFilter = 0;
        ALuint reverbSendFilter = 0;
        ALuint echoSendFilter = 0;

        // Requested SPP state, combined into the filter objects on every change.
        float muffleGain = 1.0f, muffleGainHF = 1.0f;     // applyDirectMuffle
        float lowPassGain = 1.0f, lowPassGainHF = 1.0f;   // applyLowPass
        bool directLowPassEnabled = true;                  // EfxGraphState
        float reverbSendGain = 1.0f, reverbSendGainHF = 1.0f; // applyReverb sendFilter*
        float reverbRouteGain = 1.0f, echoRouteGain = 1.0f;   // EfxSendState.sendGain

        int reverbSendIndex = -1; // -1 = not routed
        int echoSendIndex = -1;
    };

    SourceRecord *find(spp::runtime::AudioSourceHandle handle) noexcept;
    const SourceRecord *find(spp::runtime::AudioSourceHandle handle) const noexcept;
    ALuint makeLowPassFilter() noexcept;
    void updateDirectFilter(SourceRecord &record) noexcept;
    void updateReverbSendFilter(SourceRecord &record) noexcept;
    void updateEchoSendFilter(SourceRecord &record) noexcept;
    void clearSend(SourceRecord &record, int sendIndex) noexcept;
    void checkAl() noexcept;
    float clampParam(float value, float lo, float hi) noexcept;
    int sendIndexFor(spp::runtime::EfxRoute route) const noexcept;

    bool loadReverbParameters(const spp::acoustics::EaxReverbParameters &p) noexcept;
    bool loadEchoParameters(const spp::runtime::EchoParameters &p) noexcept;

    ALCdevice *mDevice = nullptr;
    ALCcontext *mContext = nullptr;
    bool mHasEaxReverb = false;
    bool mHasEcho = false;
    bool mHasFilters = false;
    int mAuxSends = 0;

    ALuint mReverbEffect = 0;
    ALuint mReverbSlot = 0;
    ALuint mEchoEffect = 0;
    ALuint mEchoSlot = 0;

    spp::acoustics::EaxReverbParameters mLastReverb{};
    bool mReverbLoaded = false;
    spp::runtime::EchoParameters mLastEcho{};
    bool mEchoLoaded = false;

    std::unordered_map<spp::runtime::AudioSourceHandle, SourceRecord> mSources;
    OpenAlEfxStats mStats{};
};

} // namespace spp_bedrock::audio
