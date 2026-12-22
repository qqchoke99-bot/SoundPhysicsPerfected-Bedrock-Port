#include "audio/OpenAlEfxAdapter.hpp"

#include <array>
#include <cmath>
#include <cstddef>

// efx.h declares its entry points only under AL_ALEXT_PROTOTYPES. Without it
// the EFX calls below do not compile.
#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif
#include <AL/efx.h>
#ifndef ALC_ALEXT_PROTOTYPES
#define ALC_ALEXT_PROTOTYPES
#endif
#include <AL/alext.h>

namespace spp_bedrock::audio {
namespace {

using spp::acoustics::EaxReverbParameters;
using spp::acoustics::MuffleFilterParameters;
using spp::runtime::AudioSourceHandle;
using spp::runtime::EchoParameters;
using spp::runtime::EfxEffectKind;
using spp::runtime::EfxGraphState;
using spp::runtime::EfxRoute;
using spp::runtime::ExternalAudioBridgeV1;
using spp::runtime::LowPassParameters;
using spp::runtime::SpatialSourceState;

struct ParamEntry {
    ALenum prop;
    float value;
    float lo;
    float hi;
};

// Each EAX property SPP controls, with the OpenAL range for it. Order is fixed
// so two parameter sets can be compared entry by entry.
std::array<ParamEntry, 20> reverbEntries(const EaxReverbParameters &p) {
    return {{
        {AL_EAXREVERB_DENSITY, p.density, AL_EAXREVERB_MIN_DENSITY, AL_EAXREVERB_MAX_DENSITY},
        {AL_EAXREVERB_DIFFUSION, p.diffusion, AL_EAXREVERB_MIN_DIFFUSION, AL_EAXREVERB_MAX_DIFFUSION},
        {AL_EAXREVERB_GAIN, p.gain, AL_EAXREVERB_MIN_GAIN, AL_EAXREVERB_MAX_GAIN},
        {AL_EAXREVERB_GAINHF, p.gainHF, AL_EAXREVERB_MIN_GAINHF, AL_EAXREVERB_MAX_GAINHF},
        {AL_EAXREVERB_GAINLF, p.gainLF, AL_EAXREVERB_MIN_GAINLF, AL_EAXREVERB_MAX_GAINLF},
        {AL_EAXREVERB_DECAY_TIME, p.decayTime, AL_EAXREVERB_MIN_DECAY_TIME, AL_EAXREVERB_MAX_DECAY_TIME},
        {AL_EAXREVERB_DECAY_HFRATIO, p.decayHFRatio, AL_EAXREVERB_MIN_DECAY_HFRATIO, AL_EAXREVERB_MAX_DECAY_HFRATIO},
        {AL_EAXREVERB_DECAY_LFRATIO, p.decayLFRatio, AL_EAXREVERB_MIN_DECAY_LFRATIO, AL_EAXREVERB_MAX_DECAY_LFRATIO},
        {AL_EAXREVERB_REFLECTIONS_GAIN, p.reflectionsGain, AL_EAXREVERB_MIN_REFLECTIONS_GAIN, AL_EAXREVERB_MAX_REFLECTIONS_GAIN},
        {AL_EAXREVERB_REFLECTIONS_DELAY, p.reflectionsDelay, AL_EAXREVERB_MIN_REFLECTIONS_DELAY, AL_EAXREVERB_MAX_REFLECTIONS_DELAY},
        {AL_EAXREVERB_LATE_REVERB_GAIN, p.lateReverbGain, AL_EAXREVERB_MIN_LATE_REVERB_GAIN, AL_EAXREVERB_MAX_LATE_REVERB_GAIN},
        {AL_EAXREVERB_LATE_REVERB_DELAY, p.lateReverbDelay, AL_EAXREVERB_MIN_LATE_REVERB_DELAY, AL_EAXREVERB_MAX_LATE_REVERB_DELAY},
        {AL_EAXREVERB_AIR_ABSORPTION_GAINHF, p.airAbsorptionGainHF, AL_EAXREVERB_MIN_AIR_ABSORPTION_GAINHF, AL_EAXREVERB_MAX_AIR_ABSORPTION_GAINHF},
        {AL_EAXREVERB_ROOM_ROLLOFF_FACTOR, p.roomRolloff, AL_EAXREVERB_MIN_ROOM_ROLLOFF_FACTOR, AL_EAXREVERB_MAX_ROOM_ROLLOFF_FACTOR},
        {AL_EAXREVERB_ECHO_TIME, p.echoTime, AL_EAXREVERB_MIN_ECHO_TIME, AL_EAXREVERB_MAX_ECHO_TIME},
        {AL_EAXREVERB_ECHO_DEPTH, p.echoDepth, AL_EAXREVERB_MIN_ECHO_DEPTH, AL_EAXREVERB_MAX_ECHO_DEPTH},
        {AL_EAXREVERB_MODULATION_TIME, p.modulationTime, AL_EAXREVERB_MIN_MODULATION_TIME, AL_EAXREVERB_MAX_MODULATION_TIME},
        {AL_EAXREVERB_MODULATION_DEPTH, p.modulationDepth, AL_EAXREVERB_MIN_MODULATION_DEPTH, AL_EAXREVERB_MAX_MODULATION_DEPTH},
        {AL_EAXREVERB_HFREFERENCE, p.hfReference, AL_EAXREVERB_MIN_HFREFERENCE, AL_EAXREVERB_MAX_HFREFERENCE},
        {AL_EAXREVERB_LFREFERENCE, p.lfReference, AL_EAXREVERB_MIN_LFREFERENCE, AL_EAXREVERB_MAX_LFREFERENCE},
    }};
}

std::array<ParamEntry, 5> echoEntries(const EchoParameters &p) {
    return {{
        {AL_ECHO_DELAY, p.delay, AL_ECHO_MIN_DELAY, AL_ECHO_MAX_DELAY},
        {AL_ECHO_LRDELAY, p.lrDelay, AL_ECHO_MIN_LRDELAY, AL_ECHO_MAX_LRDELAY},
        {AL_ECHO_DAMPING, p.damping, AL_ECHO_MIN_DAMPING, AL_ECHO_MAX_DAMPING},
        {AL_ECHO_FEEDBACK, p.feedback, AL_ECHO_MIN_FEEDBACK, AL_ECHO_MAX_FEEDBACK},
        {AL_ECHO_SPREAD, p.spread, AL_ECHO_MIN_SPREAD, AL_ECHO_MAX_SPREAD},
    }};
}

template <std::size_t N>
bool sameValues(const std::array<ParamEntry, N> &a, const std::array<ParamEntry, N> &b) {
    for (std::size_t i = 0; i < N; ++i) {
        if (a[i].value != b[i].value) {
            return false;
        }
    }
    return true;
}

OpenAlEfxAdapter &self(void *context) noexcept {
    return *static_cast<OpenAlEfxAdapter *>(context);
}

} // namespace

OpenAlEfxAdapter::~OpenAlEfxAdapter() {
    shutdown();
}

ALuint OpenAlEfxAdapter::makeLowPassFilter() noexcept {
    ALuint filter = 0;
    alGenFilters(1, &filter);
    if (alGetError() != AL_NO_ERROR || filter == 0) {
        ++mStats.alErrors;
        return 0;
    }
    alFilteri(filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
    if (alGetError() != AL_NO_ERROR) {
        ++mStats.alErrors;
        alDeleteFilters(1, &filter);
        return 0;
    }
    alFilterf(filter, AL_LOWPASS_GAIN, AL_LOWPASS_DEFAULT_GAIN);
    alFilterf(filter, AL_LOWPASS_GAINHF, AL_LOWPASS_DEFAULT_GAINHF);
    return filter;
}

void OpenAlEfxAdapter::checkAl() noexcept {
    for (ALenum err = alGetError(); err != AL_NO_ERROR; err = alGetError()) {
        ++mStats.alErrors;
    }
}

float OpenAlEfxAdapter::clampParam(float value, float lo, float hi) noexcept {
    if (!std::isfinite(value)) {
        ++mStats.clampedParams;
        return lo;
    }
    if (value < lo) {
        ++mStats.clampedParams;
        return lo;
    }
    if (value > hi) {
        ++mStats.clampedParams;
        return hi;
    }
    return value;
}

int OpenAlEfxAdapter::sendIndexFor(EfxRoute route) const noexcept {
    const int v = static_cast<int>(route);
    if (v <= 0 || v > 6) {
        return -1; // Direct is not a send; out-of-range values are rejected.
    }
    return v - 1;
}

bool OpenAlEfxAdapter::init(const char *deviceName) noexcept {
    if (mContext != nullptr) {
        return true;
    }
    mDevice = alcOpenDevice(deviceName);
    if (mDevice == nullptr) {
        return false;
    }
    mContext = alcCreateContext(mDevice, nullptr);
    return finishInit();
}

bool OpenAlEfxAdapter::initLoopback(int sampleRate, ALCenum channels, ALCenum sampleType) noexcept {
    if (mContext != nullptr) {
        return true;
    }
    if (alcIsExtensionPresent(nullptr, "ALC_SOFT_loopback") != ALC_TRUE) {
        return false;
    }
    mDevice = alcLoopbackOpenDeviceSOFT(nullptr);
    if (mDevice == nullptr) {
        return false;
    }
    const ALCint attribs[] = {
        ALC_FORMAT_CHANNELS_SOFT, static_cast<ALCint>(channels),
        ALC_FORMAT_TYPE_SOFT, static_cast<ALCint>(sampleType),
        ALC_FREQUENCY, static_cast<ALCint>(sampleRate),
        0,
    };
    mContext = alcCreateContext(mDevice, attribs);
    return finishInit();
}

bool OpenAlEfxAdapter::finishInit() noexcept {
    if (mContext == nullptr || alcMakeContextCurrent(mContext) != ALC_TRUE) {
        shutdown();
        return false;
    }

    // EFX is optional. Without it, or without auxiliary sends, this adapter
    // cannot do anything useful, so init fails cleanly.
    mAuxSends = 0;
    if (alcIsExtensionPresent(mDevice, "ALC_EXT_EFX") == ALC_TRUE) {
        alcGetIntegerv(mDevice, ALC_MAX_AUXILIARY_SENDS, 1, &mAuxSends);
    }
    if (mAuxSends <= 0) {
        shutdown();
        return false;
    }

    // Probe each effect by creating it. Some devices expose EFX without every
    // effect type, so the probe result is the only trustworthy answer.
    alGetError();
    ALuint probe = 0;
    alGenEffects(1, &probe);
    if (alGetError() == AL_NO_ERROR && probe != 0) {
        alEffecti(probe, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
        mHasEaxReverb = alGetError() == AL_NO_ERROR;
        alEffecti(probe, AL_EFFECT_TYPE, AL_EFFECT_ECHO);
        mHasEcho = alGetError() == AL_NO_ERROR;
        alDeleteEffects(1, &probe);
    }
    alGetError();
    if (!mHasEaxReverb) {
        shutdown();
        return false;
    }

    ALuint filterProbe = makeLowPassFilter();
    mHasFilters = filterProbe != 0;
    if (filterProbe != 0) {
        alDeleteFilters(1, &filterProbe);
    }
    if (!mHasFilters) {
        shutdown();
        return false;
    }

    // One shared reverb slot and one shared echo slot. Auxiliary send
    // auto-gain is off: SPP sets the send gain explicitly, so OpenAL must not add
    // its own distance-based send gain on top.
    alGenAuxiliaryEffectSlots(1, &mReverbSlot);
    alGenAuxiliaryEffectSlots(1, &mEchoSlot);
    checkAl();
    if (mReverbSlot == 0 || mEchoSlot == 0) {
        shutdown();
        return false;
    }
    alAuxiliaryEffectSloti(mReverbSlot, AL_EFFECTSLOT_AUXILIARY_SEND_AUTO, AL_FALSE);
    alAuxiliaryEffectSloti(mEchoSlot, AL_EFFECTSLOT_AUXILIARY_SEND_AUTO, AL_FALSE);

    alGenEffects(1, &mReverbEffect);
    alEffecti(mReverbEffect, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
    alGenEffects(1, &mEchoEffect);
    alEffecti(mEchoEffect, AL_EFFECT_TYPE, AL_EFFECT_ECHO);
    checkAl();
    if (mReverbEffect == 0 || mEchoEffect == 0) {
        shutdown();
        return false;
    }
    alAuxiliaryEffectSloti(mReverbSlot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(mReverbEffect));
    alAuxiliaryEffectSloti(mEchoSlot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(mEchoEffect));
    checkAl();
    return true;
}

void OpenAlEfxAdapter::shutdown() noexcept {
    if (mContext == nullptr && mDevice == nullptr) {
        return;
    }
    if (mContext != nullptr) {
        alcMakeContextCurrent(mContext);
        for (auto &[handle, record] : mSources) {
            (void)handle;
            if (record.source != 0) {
                alSourceStop(record.source);
                alDeleteSources(1, &record.source);
            }
            if (record.directFilter != 0) {
                alDeleteFilters(1, &record.directFilter);
            }
            if (record.reverbSendFilter != 0) {
                alDeleteFilters(1, &record.reverbSendFilter);
            }
            if (record.echoSendFilter != 0) {
                alDeleteFilters(1, &record.echoSendFilter);
            }
        }
        mSources.clear();
        if (mReverbSlot != 0) {
            alDeleteAuxiliaryEffectSlots(1, &mReverbSlot);
        }
        if (mEchoSlot != 0) {
            alDeleteAuxiliaryEffectSlots(1, &mEchoSlot);
        }
        if (mReverbEffect != 0) {
            alDeleteEffects(1, &mReverbEffect);
        }
        if (mEchoEffect != 0) {
            alDeleteEffects(1, &mEchoEffect);
        }
        alcMakeContextCurrent(nullptr);
        alcDestroyContext(mContext);
    }
    if (mDevice != nullptr) {
        alcCloseDevice(mDevice);
    }
    mContext = nullptr;
    mDevice = nullptr;
    mHasEaxReverb = false;
    mHasEcho = false;
    mHasFilters = false;
    mAuxSends = 0;
    mReverbEffect = mReverbSlot = mEchoEffect = mEchoSlot = 0;
    mReverbLoaded = false;
    mEchoLoaded = false;
}

OpenAlEfxAdapter::SourceRecord *OpenAlEfxAdapter::find(AudioSourceHandle handle) noexcept {
    const auto it = mSources.find(handle);
    return it == mSources.end() ? nullptr : &it->second;
}

const OpenAlEfxAdapter::SourceRecord *OpenAlEfxAdapter::find(AudioSourceHandle handle) const noexcept {
    const auto it = mSources.find(handle);
    return it == mSources.end() ? nullptr : &it->second;
}

bool OpenAlEfxAdapter::registerSource(AudioSourceHandle handle) noexcept {
    if (!ready()) {
        ++mStats.rejectedCalls;
        return false;
    }
    if (mSources.find(handle) != mSources.end()) {
        return true;
    }
    SourceRecord record;
    alGenSources(1, &record.source);
    checkAl();
    if (record.source == 0) {
        ++mStats.rejectedCalls;
        return false;
    }
    record.directFilter = makeLowPassFilter();
    record.reverbSendFilter = makeLowPassFilter();
    record.echoSendFilter = makeLowPassFilter();
    if (record.directFilter == 0 || record.reverbSendFilter == 0 || record.echoSendFilter == 0) {
        alDeleteSources(1, &record.source);
        if (record.directFilter != 0) alDeleteFilters(1, &record.directFilter);
        if (record.reverbSendFilter != 0) alDeleteFilters(1, &record.reverbSendFilter);
        if (record.echoSendFilter != 0) alDeleteFilters(1, &record.echoSendFilter);
        ++mStats.rejectedCalls;
        return false;
    }
    try {
        const auto inserted = mSources.emplace(handle, record);
        updateDirectFilter(inserted.first->second);
        return true;
    } catch (...) {
        alDeleteSources(1, &record.source);
        alDeleteFilters(1, &record.directFilter);
        alDeleteFilters(1, &record.reverbSendFilter);
        alDeleteFilters(1, &record.echoSendFilter);
        ++mStats.rejectedCalls;
        return false;
    }
}

void OpenAlEfxAdapter::releaseSource(AudioSourceHandle handle) noexcept {
    const auto it = mSources.find(handle);
    if (it == mSources.end()) {
        return;
    }
    SourceRecord &record = it->second;
    alSourceStop(record.source);
    clearSend(record, record.reverbSendIndex);
    clearSend(record, record.echoSendIndex);
    alDeleteSources(1, &record.source);
    alDeleteFilters(1, &record.directFilter);
    alDeleteFilters(1, &record.reverbSendFilter);
    alDeleteFilters(1, &record.echoSendFilter);
    checkAl();
    mSources.erase(it);
}

void OpenAlEfxAdapter::clearSend(SourceRecord &record, int sendIndex) noexcept {
    if (sendIndex < 0) {
        return;
    }
    alSource3i(record.source, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, sendIndex, AL_FILTER_NULL);
    checkAl();
}

void OpenAlEfxAdapter::updateDirectFilter(SourceRecord &record) noexcept {
    // Direct muffle and direct low-pass are both stored and multiplied here, so
    // neither overwrites the other. Both inputs are already clamped to [0, 1].
    const float lpGain = record.directLowPassEnabled ? record.lowPassGain : 1.0f;
    const float lpGainHF = record.directLowPassEnabled ? record.lowPassGainHF : 1.0f;
    alFilterf(record.directFilter, AL_LOWPASS_GAIN, record.muffleGain * lpGain);
    alFilterf(record.directFilter, AL_LOWPASS_GAINHF, record.muffleGainHF * lpGainHF);
    alSourcei(record.source, AL_DIRECT_FILTER, static_cast<ALint>(record.directFilter));
    checkAl();
}

void OpenAlEfxAdapter::updateReverbSendFilter(SourceRecord &record) noexcept {
    // Inputs are clamped to [0, 1] when they are stored, so the product stays in range.
    alFilterf(record.reverbSendFilter, AL_LOWPASS_GAIN, record.reverbSendGain * record.reverbRouteGain);
    alFilterf(record.reverbSendFilter, AL_LOWPASS_GAINHF, record.reverbSendGainHF);
    checkAl();
}

void OpenAlEfxAdapter::updateEchoSendFilter(SourceRecord &record) noexcept {
    alFilterf(record.echoSendFilter, AL_LOWPASS_GAIN, record.echoRouteGain);
    alFilterf(record.echoSendFilter, AL_LOWPASS_GAINHF, AL_LOWPASS_DEFAULT_GAINHF);
    checkAl();
}

bool OpenAlEfxAdapter::loadReverbParameters(const EaxReverbParameters &p) noexcept {
    if (mReverbEffect == 0) {
        return false;
    }
    const auto entries = reverbEntries(p);
    if (mReverbLoaded && sameValues(entries, reverbEntries(mLastReverb))) {
        return true;
    }
    for (const ParamEntry &e : entries) {
        alEffectf(mReverbEffect, e.prop, clampParam(e.value, e.lo, e.hi));
    }
    // Re-attach the effect so the slot picks up the new parameters.
    alAuxiliaryEffectSloti(mReverbSlot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(mReverbEffect));
    checkAl();
    mLastReverb = p;
    mReverbLoaded = true;
    ++mStats.sharedReverbUpdates;
    return true;
}

bool OpenAlEfxAdapter::loadEchoParameters(const EchoParameters &p) noexcept {
    if (mEchoEffect == 0) {
        return false;
    }
    const auto entries = echoEntries(p);
    if (mEchoLoaded && sameValues(entries, echoEntries(mLastEcho))) {
        return true;
    }
    for (const ParamEntry &e : entries) {
        alEffectf(mEchoEffect, e.prop, clampParam(e.value, e.lo, e.hi));
    }
    alAuxiliaryEffectSloti(mEchoSlot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(mEchoEffect));
    checkAl();
    mLastEcho = p;
    mEchoLoaded = true;
    ++mStats.sharedEchoUpdates;
    return true;
}

bool OpenAlEfxAdapter::isValid(AudioSourceHandle source) const noexcept {
    return mSources.find(source) != mSources.end();
}

bool OpenAlEfxAdapter::setSpatialState(AudioSourceHandle source, const SpatialSourceState &state) noexcept {
    SourceRecord *record = find(source);
    if (record == nullptr) {
        ++mStats.rejectedCalls;
        return false;
    }
    if (!std::isfinite(state.position.x) || !std::isfinite(state.position.y) ||
        !std::isfinite(state.position.z) || !(state.pitch > 0.0) || !std::isfinite(state.pitch)) {
        ++mStats.rejectedCalls;
        return false;
    }
    ALfloat maxGain = 1.0f;
    alGetSourcef(record->source, AL_MAX_GAIN, &maxGain);
    alSource3f(record->source, AL_POSITION, static_cast<ALfloat>(state.position.x),
               static_cast<ALfloat>(state.position.y), static_cast<ALfloat>(state.position.z));
    alSourcef(record->source, AL_GAIN, clampParam(static_cast<float>(state.gain), 0.0f, maxGain));
    alSourcef(record->source, AL_PITCH, static_cast<ALfloat>(state.pitch));
    alSourcei(record->source, AL_SOURCE_RELATIVE, state.relative ? AL_TRUE : AL_FALSE);
    checkAl();
    return true;
}

bool OpenAlEfxAdapter::applyDirectMuffle(AudioSourceHandle source, const MuffleFilterParameters &parameters) noexcept {
    SourceRecord *record = find(source);
    if (record == nullptr) {
        ++mStats.rejectedCalls;
        return false;
    }
    record->muffleGain = clampParam(parameters.gain, AL_LOWPASS_MIN_GAIN, AL_LOWPASS_MAX_GAIN);
    record->muffleGainHF = clampParam(parameters.gainHF, AL_LOWPASS_MIN_GAINHF, AL_LOWPASS_MAX_GAINHF);
    updateDirectFilter(*record);
    return true;
}

bool OpenAlEfxAdapter::applyReverb(AudioSourceHandle source, const EaxReverbParameters &parameters) noexcept {
    SourceRecord *record = find(source);
    if (record == nullptr || !mHasEaxReverb) {
        ++mStats.rejectedCalls;
        return false;
    }
    const bool ok = loadReverbParameters(parameters);
    // SPP sendFilterGain / sendFilterGainHF are EAX send-filter values. They
    // belong to this source's send, not to the shared reverb effect.
    record->reverbSendGain = clampParam(parameters.sendFilterGain, AL_LOWPASS_MIN_GAIN, AL_LOWPASS_MAX_GAIN);
    record->reverbSendGainHF = clampParam(parameters.sendFilterGainHF, AL_LOWPASS_MIN_GAINHF, AL_LOWPASS_MAX_GAINHF);
    updateReverbSendFilter(*record);
    return ok;
}

void OpenAlEfxAdapter::resetEffects(AudioSourceHandle source) noexcept {
    SourceRecord *record = find(source);
    if (record == nullptr) {
        ++mStats.rejectedCalls;
        return;
    }
    clearSend(*record, record->reverbSendIndex);
    clearSend(*record, record->echoSendIndex);
    record->reverbSendIndex = -1;
    record->echoSendIndex = -1;
    record->muffleGain = record->muffleGainHF = 1.0f;
    record->lowPassGain = record->lowPassGainHF = 1.0f;
    record->directLowPassEnabled = true;
    record->reverbSendGain = record->reverbSendGainHF = 1.0f;
    record->reverbRouteGain = record->echoRouteGain = 1.0f;
    updateDirectFilter(*record);
    updateReverbSendFilter(*record);
    updateEchoSendFilter(*record);
}

bool OpenAlEfxAdapter::applyEcho(AudioSourceHandle source, const EchoParameters &parameters) noexcept {
    if (find(source) == nullptr || !mHasEcho) {
        ++mStats.rejectedCalls;
        return false;
    }
    return loadEchoParameters(parameters);
}

bool OpenAlEfxAdapter::applyLowPass(AudioSourceHandle source, const LowPassParameters &parameters) noexcept {
    SourceRecord *record = find(source);
    if (record == nullptr) {
        ++mStats.rejectedCalls;
        return false;
    }
    record->lowPassGain = clampParam(parameters.gain, AL_LOWPASS_MIN_GAIN, AL_LOWPASS_MAX_GAIN);
    record->lowPassGainHF = clampParam(parameters.gainHF, AL_LOWPASS_MIN_GAINHF, AL_LOWPASS_MAX_GAINHF);
    updateDirectFilter(*record);
    return true;
}

bool OpenAlEfxAdapter::setEfxRouting(AudioSourceHandle source, const EfxGraphState &state) noexcept {
    SourceRecord *record = find(source);
    if (record == nullptr) {
        ++mStats.rejectedCalls;
        return false;
    }
    bool ok = true;
    int reverbIdx = -1;
    int echoIdx = -1;

    if (state.eaxReverbEnabled && state.reverbSend.enabled) {
        const int idx = sendIndexFor(state.reverbSend.route);
        if (state.reverbSend.effect != EfxEffectKind::EaxReverb || !mHasEaxReverb || idx < 0 || idx >= mAuxSends) {
            ++mStats.rejectedCalls;
            ok = false;
        } else {
            reverbIdx = idx;
        }
    }
    if (state.echoEnabled && state.echoSend.enabled) {
        const int idx = sendIndexFor(state.echoSend.route);
        if (state.echoSend.effect != EfxEffectKind::Echo || !mHasEcho || idx < 0 || idx >= mAuxSends || idx == reverbIdx) {
            ++mStats.rejectedCalls;
            ok = false;
        } else {
            echoIdx = idx;
        }
    }

    // Clear every old send before setting new ones. A new send index may equal
    // an old one that is being moved away from.
    clearSend(*record, record->reverbSendIndex);
    clearSend(*record, record->echoSendIndex);
    record->reverbSendIndex = -1;
    record->echoSendIndex = -1;
    if (reverbIdx >= 0) {
        alSource3i(record->source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(mReverbSlot), reverbIdx,
                   static_cast<ALint>(record->reverbSendFilter));
        record->reverbSendIndex = reverbIdx;
    }
    if (echoIdx >= 0) {
        alSource3i(record->source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(mEchoSlot), echoIdx,
                   static_cast<ALint>(record->echoSendFilter));
        record->echoSendIndex = echoIdx;
    }
    checkAl();

    record->reverbRouteGain = clampParam(state.reverbSend.sendGain, 0.0f, 1.0f);
    record->echoRouteGain = clampParam(state.echoSend.sendGain, 0.0f, 1.0f);
    record->directLowPassEnabled = state.directLowPassEnabled;
    updateDirectFilter(*record);
    updateReverbSendFilter(*record);
    updateEchoSendFilter(*record);

    // Single-writer rule: effect values and the direct low-pass gains are written
    // only by applyReverb / applyEcho / applyLowPass. setEfxRouting never writes
    // them. If the graph carries a payload that differs from what the adapter
    // applies, the request cannot be honoured, so it is rejected and counted
    // instead of silently overwriting the shared effect.
    if (state.eaxReverbEnabled && mHasEaxReverb &&
        !sameValues(reverbEntries(state.eaxReverb), reverbEntries(mReverbLoaded ? mLastReverb : EaxReverbParameters{}))) {
        ++mStats.rejectedCalls;
        ok = false;
    }
    if (state.echoEnabled && mHasEcho &&
        !sameValues(echoEntries(state.echo), echoEntries(mEchoLoaded ? mLastEcho : EchoParameters{}))) {
        ++mStats.rejectedCalls;
        ok = false;
    }
    if (state.directLowPass.gain != record->lowPassGain || state.directLowPass.gainHF != record->lowPassGainHF) {
        ++mStats.rejectedCalls;
        ok = false;
    }
    return ok;
}

ExternalAudioBridgeV1 OpenAlEfxAdapter::bridge() noexcept {
    ExternalAudioBridgeV1 table{};
    table.abiVersion = ExternalAudioBridgeV1::kAbiVersion;
    table.context = this;
    table.isValid = [](void *c, AudioSourceHandle s) noexcept -> bool { return self(c).isValid(s); };
    table.setSpatialState = [](void *c, AudioSourceHandle s, const SpatialSourceState &st) noexcept -> bool {
        return self(c).setSpatialState(s, st);
    };
    table.applyDirectMuffle = [](void *c, AudioSourceHandle s, const MuffleFilterParameters &p) noexcept -> bool {
        return self(c).applyDirectMuffle(s, p);
    };
    table.applyReverb = [](void *c, AudioSourceHandle s, const EaxReverbParameters &p) noexcept -> bool {
        return self(c).applyReverb(s, p);
    };
    table.resetEffects = [](void *c, AudioSourceHandle s) noexcept { self(c).resetEffects(s); };
    table.applyEcho = [](void *c, AudioSourceHandle s, const EchoParameters &p) noexcept -> bool {
        return self(c).applyEcho(s, p);
    };
    table.applyLowPass = [](void *c, AudioSourceHandle s, const LowPassParameters &p) noexcept -> bool {
        return self(c).applyLowPass(s, p);
    };
    table.setEfxRouting = [](void *c, AudioSourceHandle s, const EfxGraphState &st) noexcept -> bool {
        return self(c).setEfxRouting(s, st);
    };
    return table;
}

ALuint OpenAlEfxAdapter::sourceOf(AudioSourceHandle handle) const noexcept {
    const SourceRecord *record = find(handle);
    return record == nullptr ? 0 : record->source;
}

ALuint OpenAlEfxAdapter::directFilterForTest(AudioSourceHandle handle) const noexcept {
    const SourceRecord *record = find(handle);
    return record == nullptr ? 0 : record->directFilter;
}

ALuint OpenAlEfxAdapter::reverbSendFilterForTest(AudioSourceHandle handle) const noexcept {
    const SourceRecord *record = find(handle);
    return record == nullptr ? 0 : record->reverbSendFilter;
}

int OpenAlEfxAdapter::reverbSendIndexForTest(AudioSourceHandle handle) const noexcept {
    const SourceRecord *record = find(handle);
    return record == nullptr ? -1 : record->reverbSendIndex;
}

int OpenAlEfxAdapter::echoSendIndexForTest(AudioSourceHandle handle) const noexcept {
    const SourceRecord *record = find(handle);
    return record == nullptr ? -1 : record->echoSendIndex;
}

} // namespace spp_bedrock::audio
