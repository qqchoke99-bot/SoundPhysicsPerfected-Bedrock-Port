// Host test for the SPP-owned OpenAL Soft EFX adapter.
//
// Runs against a real libopenal (the null/no-output backend, so no audio hardware
// is needed). Each check reads the value back from OpenAL. It does not trust the
// adapter's own bookkeeping.
#include "audio/OpenAlEfxAdapter.hpp"

#include <cmath>
#include <cstdio>

#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif
#include <AL/efx.h>

#include "spp/runtime/ExternalAudioBridge.hpp"

using spp::acoustics::EaxReverbParameters;
using spp::acoustics::MuffleFilterParameters;
using spp::runtime::AudioSourceHandle;
using spp::runtime::EchoParameters;
using spp::runtime::EfxEffectKind;
using spp::runtime::EfxGraphState;
using spp::runtime::EfxRoute;
using spp::runtime::ExternalAudioBridgeBackend;
using spp::runtime::LowPassParameters;
using spp::runtime::SpatialSourceState;
using spp_bedrock::audio::OpenAlEfxAdapter;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char *what) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

bool near(float a, float b) {
    return std::fabs(a - b) < 1e-5f;
}

float readEffectf(ALuint effect, ALenum prop) {
    ALfloat v = -999.0f;
    alGetEffectf(effect, prop, &v);
    return v;
}

float readFilterf(ALuint filter, ALenum prop) {
    ALfloat v = -999.0f;
    alGetFilterf(filter, prop, &v);
    return v;
}

EaxReverbParameters reverbDefaults() {
    return EaxReverbParameters{};
}

} // namespace

int main() {
    OpenAlEfxAdapter adapter;
    const bool opened = adapter.init("No Output") || adapter.init(nullptr);
    check(opened, "init opens a device with EFX");
    if (!opened) {
        std::printf("RESULT: cannot open an OpenAL device; no checks ran\n");
        return 2;
    }
    check(adapter.ready(), "adapter reports ready");
    check(adapter.hasEaxReverb(), "device supports EAX reverb");
    check(adapter.hasEcho(), "device supports echo");
    check(adapter.hasFilters(), "device supports low-pass filters");
    check(adapter.auxiliarySends() >= 2, "device exposes at least two auxiliary sends");
    std::printf("device sends=%d\n", adapter.auxiliarySends());

    // Bridge table: every callback must be bound, so the SPP backend reports full EFX.
    auto table = adapter.bridge();
    check(table.abiVersion == spp::runtime::ExternalAudioBridgeV1::kAbiVersion, "bridge ABI version");
    ExternalAudioBridgeBackend backend(table);
    check(backend.readyForFullEfx(), "bridge exposes every EFX callback");
    check(backend.readyForSPP(), "bridge exposes every SPP callback");

    const AudioSourceHandle src = 42;
    const AudioSourceHandle other = 43;
    check(!adapter.isValid(src), "unregistered source is invalid");
    check(adapter.registerSource(src), "register source");
    check(adapter.registerSource(src), "re-register returns true without a second source");
    check(adapter.isValid(src), "registered source is valid");
    check(adapter.registerSource(other), "register second source");

    const ALuint srcAl = adapter.sourceForTest(src);
    const ALuint reverbSlot = adapter.reverbSlotForTest();
    const ALuint echoSlot = adapter.echoSlotForTest();

    // Spatial state: gain above the source's AL_MAX_GAIN is clamped and counted.
    SpatialSourceState spatial{};
    spatial.position = {1.5, -2.25, 30.0};
    spatial.gain = 5.0;
    spatial.pitch = 1.25;
    spatial.relative = false;
    const auto clampsBefore = adapter.stats().clampedParams;
    check(adapter.setSpatialState(src, spatial), "setSpatialState accepts valid state");
    ALfloat gainRead = -1.0f, pitchRead = -1.0f;
    alGetSourcef(srcAl, AL_GAIN, &gainRead);
    alGetSourcef(srcAl, AL_PITCH, &pitchRead);
    check(near(gainRead, 1.0f), "gain above AL_MAX_GAIN is clamped to it");
    check(near(pitchRead, 1.25f), "pitch is written as given");
    check(adapter.stats().clampedParams > clampsBefore, "gain clamp is counted");
    ALfloat pos[3] = {0, 0, 0};
    alGetSource3f(srcAl, AL_POSITION, &pos[0], &pos[1], &pos[2]);
    check(near(pos[0], 1.5f) && near(pos[1], -2.25f) && near(pos[2], 30.0f), "position is written as given");

    spatial.pitch = 0.0;
    const auto rejectsBefore = adapter.stats().rejectedCalls;
    check(!adapter.setSpatialState(src, spatial), "non-positive pitch is rejected");
    check(adapter.stats().rejectedCalls > rejectsBefore, "rejected pitch is counted");
    check(!adapter.setSpatialState(999, spatial), "unknown source is rejected");

    // Reverb: SPP values reach the shared EAX effect, and out-of-range values are clamped.
    EaxReverbParameters reverb = reverbDefaults();
    reverb.gain = 0.42f;
    reverb.decayTime = 100.0f; // above AL_EAXREVERB_MAX_DECAY_TIME (20)
    reverb.decayHFRatio = 0.5f;
    reverb.hfReference = 5000.0f;
    reverb.sendFilterGain = 0.6f;
    reverb.sendFilterGainHF = 0.3f;
    const auto updatesBefore = adapter.stats().sharedReverbUpdates;
    check(adapter.applyReverb(src, reverb), "applyReverb accepts parameters");
    const ALuint reverbEffect = [&] {
        ALint eff = 0;
        alGetAuxiliaryEffectSloti(reverbSlot, AL_EFFECTSLOT_EFFECT, &eff);
        return static_cast<ALuint>(eff);
    }();
    check(reverbEffect != 0, "reverb slot holds the EAX effect");
    check(near(readEffectf(reverbEffect, AL_EAXREVERB_GAIN), 0.42f), "EAX gain maps to AL_EAXREVERB_GAIN");
    check(near(readEffectf(reverbEffect, AL_EAXREVERB_DECAY_TIME), 20.0f), "decay time is clamped to OpenAL max");
    check(near(readEffectf(reverbEffect, AL_EAXREVERB_DECAY_HFRATIO), 0.5f), "decayHFRatio maps");
    check(near(readEffectf(reverbEffect, AL_EAXREVERB_HFREFERENCE), 5000.0f), "hfReference maps");
    check(adapter.stats().sharedReverbUpdates > updatesBefore, "reverb update counted");

    // Same parameters again must not reload the shared slot.
    const auto updatesSame = adapter.stats().sharedReverbUpdates;
    check(adapter.applyReverb(other, reverb), "applyReverb for another source with equal parameters");
    check(adapter.stats().sharedReverbUpdates == updatesSame, "equal parameters do not reload the shared slot");

    // Per-source send filter: sendFilterGain / sendFilterGainHF become the send filter gains.
    const ALuint sendFilter = adapter.reverbSendFilterForTest(src);
    check(near(readFilterf(sendFilter, AL_LOWPASS_GAIN), 0.6f), "sendFilterGain maps to the send filter gain");
    check(near(readFilterf(sendFilter, AL_LOWPASS_GAINHF), 0.3f), "sendFilterGainHF maps to the send filter gainHF");

    // Direct muffle and direct low-pass must multiply, not overwrite each other.
    MuffleFilterParameters muffle{0.5f, 0.8f};
    LowPassParameters lowPass{0.5f, 0.25f};
    check(adapter.applyDirectMuffle(src, muffle), "applyDirectMuffle");
    check(adapter.applyLowPass(src, lowPass), "applyLowPass");
    const ALuint direct = adapter.directFilterForTest(src);
    check(near(readFilterf(direct, AL_LOWPASS_GAIN), 0.25f), "direct gain is muffle x low-pass");
    check(near(readFilterf(direct, AL_LOWPASS_GAINHF), 0.2f), "direct gainHF is muffle x low-pass");

    // Routing: reverb on AuxiliarySend0, echo on AuxiliarySend1.
    EfxGraphState graph{};
    graph.eaxReverbEnabled = true;
    graph.reverbSend = {EfxEffectKind::EaxReverb, EfxRoute::AuxiliarySend0, 0.75f, true};
    graph.echoEnabled = true;
    graph.echoSend = {EfxEffectKind::Echo, EfxRoute::AuxiliarySend1, 0.5f, true};
    graph.eaxReverb = reverb;
    graph.echo = EchoParameters{0.18f, 0.22f, 0.4f, 0.55f, 0.0f};
    graph.directLowPass = lowPass; // must match what applyLowPass set
    check(adapter.applyEcho(src, graph.echo), "applyEcho loads the echo payload first");
    check(adapter.setEfxRouting(src, graph), "setEfxRouting with reverb and echo");
    check(adapter.reverbSendIndexForTest(src) == 0, "reverb send recorded on AuxiliarySend0");
    check(adapter.echoSendIndexForTest(src) == 1, "echo send recorded on AuxiliarySend1");
    check(near(readFilterf(sendFilter, AL_LOWPASS_GAIN), 0.6f * 0.75f), "send gain is sendFilterGain x sendGain");
    check(adapter.stats().alErrors == 0, "send and direct-filter sets raised no AL error");
    const ALuint echoEffect = [&] {
        ALint eff = 0;
        alGetAuxiliaryEffectSloti(echoSlot, AL_EFFECTSLOT_EFFECT, &eff);
        return static_cast<ALuint>(eff);
    }();
    check(near(readEffectf(echoEffect, AL_ECHO_DELAY), 0.18f), "echo delay maps");
    check(near(readEffectf(echoEffect, AL_ECHO_FEEDBACK), 0.55f), "echo feedback maps");

    // A Direct route is not a send. It must be rejected and counted, not silently used.
    EfxGraphState direct2 = graph;
    direct2.reverbSend.route = EfxRoute::Direct;
    const auto rejectsDirect = adapter.stats().rejectedCalls;
    check(!adapter.setEfxRouting(src, direct2), "Direct route as a send is rejected");
    check(adapter.stats().rejectedCalls > rejectsDirect, "rejected Direct route is counted");

    // Echo on the same send as reverb is a conflict. It must be rejected.
    EfxGraphState clash = graph;
    clash.echoSend.route = EfxRoute::AuxiliarySend0;
    check(!adapter.setEfxRouting(src, clash), "echo sharing the reverb send index is rejected");

    // Route a LowPass effect as a send. That is not supported and must be rejected.
    EfxGraphState lpSend = graph;
    lpSend.reverbSend.effect = EfxEffectKind::LowPassFilter;
    check(!adapter.setEfxRouting(src, lpSend), "LowPassFilter as a send is rejected");

    // A graph payload that differs from what is applied must be rejected, and the
    // device state must not change. setEfxRouting is not a second writer.
    EfxGraphState mismatch = graph;
    mismatch.echo.delay = 0.05f;
    const float lpBefore = readFilterf(direct, AL_LOWPASS_GAIN);
    const auto echoUpdatesBefore = adapter.stats().sharedEchoUpdates;
    check(!adapter.setEfxRouting(src, mismatch), "mismatched echo payload is rejected");
    check(near(readEffectf(echoEffect, AL_ECHO_DELAY), 0.18f), "rejected echo payload does not change the device");
    check(adapter.stats().sharedEchoUpdates == echoUpdatesBefore, "rejected payload does not reload the echo slot");
    EfxGraphState lpMismatch = graph;
    lpMismatch.directLowPass.gain = 0.9f;
    check(!adapter.setEfxRouting(src, lpMismatch), "mismatched direct low-pass gain is rejected");
    check(near(readFilterf(direct, AL_LOWPASS_GAIN), lpBefore), "rejected low-pass gain does not change the device");

    // Turning reverb off clears its send on the device.
    EfxGraphState echoOnly = graph;
    echoOnly.eaxReverbEnabled = false;
    check(adapter.setEfxRouting(src, echoOnly), "echo-only routing");
    check(adapter.reverbSendIndexForTest(src) == -1, "disabling reverb clears its send record");
    check(adapter.echoSendIndexForTest(src) == 1, "echo send survives a reverb-only change");

    // resetEffects returns the source to a clean state.
    adapter.resetEffects(src);
    check(near(readFilterf(direct, AL_LOWPASS_GAIN), 1.0f), "resetEffects restores direct gain");
    check(near(readFilterf(sendFilter, AL_LOWPASS_GAIN), 1.0f), "resetEffects restores send gain");
    check(adapter.reverbSendIndexForTest(src) == -1, "resetEffects clears the reverb send record");
    check(adapter.echoSendIndexForTest(src) == -1, "resetEffects clears the echo send record");

    // Echo parameters out of range are clamped and counted.
    EchoParameters echoBad{5.0f, 5.0f, 2.0f, 2.0f, 7.0f};
    const auto clampsEcho = adapter.stats().clampedParams;
    check(adapter.applyEcho(src, echoBad), "applyEcho accepts out-of-range values");
    check(near(readEffectf(echoEffect, AL_ECHO_DELAY), AL_ECHO_MAX_DELAY), "echo delay clamps to OpenAL max");
    check(near(readEffectf(echoEffect, AL_ECHO_SPREAD), AL_ECHO_MAX_SPREAD), "echo spread clamps to OpenAL max");
    check(adapter.stats().clampedParams > clampsEcho, "echo clamps are counted");

    // Unknown handles are rejected and counted.
    check(!adapter.applyReverb(999, reverb), "applyReverb rejects unknown source");
    check(!adapter.applyLowPass(999, lowPass), "applyLowPass rejects unknown source");

    // Release frees the source. Its handle becomes invalid.
    adapter.releaseSource(other);
    check(!adapter.isValid(other), "released source is invalid");

    check(adapter.stats().alErrors == 0, "no AL errors recorded");
    std::printf("stats: clamped=%llu al_errors=%llu rejected=%llu reverb_updates=%llu echo_updates=%llu\n",
                static_cast<unsigned long long>(adapter.stats().clampedParams),
                static_cast<unsigned long long>(adapter.stats().alErrors),
                static_cast<unsigned long long>(adapter.stats().rejectedCalls),
                static_cast<unsigned long long>(adapter.stats().sharedReverbUpdates),
                static_cast<unsigned long long>(adapter.stats().sharedEchoUpdates));

    adapter.shutdown();
    check(!adapter.ready(), "shutdown leaves the adapter not ready");

    std::printf("OpenAL EFX adapter checks=%d failures=%d\n", checks, failures);
    std::printf("%s\n", failures == 0 ? "ALL PASS" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
