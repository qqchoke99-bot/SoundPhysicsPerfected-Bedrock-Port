#pragma once

#include "spp/acoustics/RoomReverb.hpp"
#include <cstdint>

namespace spp::runtime {

// The EFX surface implemented here is intentionally the complete effect set
// actually used by the supplied SPP source plus the extra EFX effect used by
// SPZR's reusable audio bridge: EAX Reverb, Echo, and Low-pass filters.
// This is not a claim that every optional OpenAL EFX extension is implemented.
enum class EfxEffectKind : std::uint8_t {
    EaxReverb = 0,
    Echo = 1,
    LowPassFilter = 2
};

enum class EfxRoute : std::uint8_t {
    Direct = 0,
    AuxiliarySend0 = 1,
    AuxiliarySend1 = 2,
    AuxiliarySend2 = 3,
    AuxiliarySend3 = 4,
    AuxiliarySend4 = 5,
    AuxiliarySend5 = 6
};

struct EchoParameters {
    float delay = 0.1f;
    float lrDelay = 0.1f;
    float damping = 0.5f;
    float feedback = 0.5f;
    float spread = -1.0f;
};

struct LowPassParameters {
    float gain = 1.0f;
    float gainHF = 1.0f;
};

struct EfxSendState {
    EfxEffectKind effect = EfxEffectKind::EaxReverb;
    EfxRoute route = EfxRoute::AuxiliarySend0;
    float sendGain = 1.0f;
    bool enabled = true;
};

struct EfxGraphState {
    bool eaxReverbEnabled = true;
    bool echoEnabled = false;
    bool directLowPassEnabled = true;
    acoustics::EaxReverbParameters eaxReverb{};
    EchoParameters echo{};
    LowPassParameters directLowPass{};
    EfxSendState reverbSend{};
    EfxSendState echoSend{EfxEffectKind::Echo, EfxRoute::AuxiliarySend1, 1.0f, false};
};

struct EfxCapabilities {
    bool eaxReverb = false;
    bool echo = false;
    bool lowPass = false;
    bool auxiliarySends = false;
    bool perSourceRouting = false;
};

} // namespace spp::runtime
