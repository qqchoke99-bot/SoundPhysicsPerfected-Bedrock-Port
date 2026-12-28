#include "audio/WetRenderer.hpp"

// alext.h declares the ALC_SOFT_loopback entry points only under AL_ALEXT_PROTOTYPES.
#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif
#include <AL/alext.h>

namespace spp_bedrock::audio {

WetRenderer::~WetRenderer() {
    shutdown();
}

bool WetRenderer::init(int sampleRate, std::size_t blockFrames) noexcept {
    if (mReady) {
        return true;
    }
    if (sampleRate <= 0 || blockFrames == 0) {
        return false;
    }
    if (!mAdapter.initLoopback(sampleRate, ALC_MONO_SOFT, ALC_FLOAT_SOFT)) {
        return false;
    }
    // Float32 buffers need AL_EXT_FLOAT32. Without it, fail rather than convert.
    if (alIsExtensionPresent("AL_EXT_FLOAT32") != AL_TRUE) {
        mAdapter.shutdown();
        return false;
    }
    mFormat = alGetEnumValue("AL_FORMAT_MONO_FLOAT32");
    if (mFormat == 0) {
        mAdapter.shutdown();
        return false;
    }
    mSampleRate = sampleRate;
    mBlockFrames = blockFrames;
    mReady = true;
    return true;
}

void WetRenderer::shutdown() noexcept {
    if (!mReady) {
        return;
    }
    for (const auto &entry : mSources) {
        const ALuint source = mAdapter.sourceOf(entry.first);
        if (source != 0) {
            unqueueAll(source);
        }
        alDeleteBuffers(2, entry.second.buf);
        mAdapter.releaseSource(entry.first);
    }
    mSources.clear();
    mAdapter.shutdown();
    mReady = false;
}

bool WetRenderer::registerSource(spp::runtime::AudioSourceHandle handle) noexcept {
    if (!mReady) {
        return false;
    }
    if (mSources.find(handle) != mSources.end()) {
        return true;
    }
    if (!mAdapter.registerSource(handle)) {
        return false;
    }
    SourceState state;
    // Allocate every buffer here, not on the worker's hot path.
    try {
        state.silence.assign(mBlockFrames, 0.0f);
        state.dryScratch.assign(mBlockFrames, 0.0f);
        state.wetScratch.assign(mBlockFrames, 0.0f);
        mSources.emplace(handle, std::move(state));
    } catch (...) {
        mAdapter.releaseSource(handle);
        return false;
    }
    SourceState &stored = mSources.find(handle)->second;
    alGenBuffers(2, stored.buf);
    if (alGetError() != AL_NO_ERROR || stored.buf[0] == 0 || stored.buf[1] == 0) {
        if (stored.buf[0] != 0 || stored.buf[1] != 0) {
            alDeleteBuffers(2, stored.buf);
        }
        mSources.erase(handle);
        mAdapter.releaseSource(handle);
        return false;
    }
    return true;
}

void WetRenderer::releaseSource(spp::runtime::AudioSourceHandle handle) noexcept {
    const auto it = mSources.find(handle);
    if (it == mSources.end()) {
        return;
    }
    const ALuint source = mAdapter.sourceOf(handle);
    if (source != 0) {
        unqueueAll(source);
    }
    alDeleteBuffers(2, it->second.buf);
    mSources.erase(it);
    mAdapter.releaseSource(handle);
}

void WetRenderer::unqueueAll(ALuint source) noexcept {
    alSourceStop(source);
    ALint queued = 0;
    alGetSourcei(source, AL_BUFFERS_QUEUED, &queued);
    while (queued-- > 0) {
        ALuint done = 0;
        alSourceUnqueueBuffers(source, 1, &done);
    }
    alGetError(); // clear flags from the cleanup itself
}

void WetRenderer::pauseSource(spp::runtime::AudioSourceHandle handle) noexcept {
    const ALuint source = mAdapter.sourceOf(handle);
    if (source != 0) {
        alSourcePause(source);
        alGetError(); // pausing a stopped source is harmless; clear any flag
    }
}

void WetRenderer::resetSource(spp::runtime::AudioSourceHandle handle) noexcept {
    const auto it = mSources.find(handle);
    if (it == mSources.end()) {
        return;
    }
    const ALuint source = mAdapter.sourceOf(handle);
    if (source != 0) {
        unqueueAll(source);
    }
    it->second.primed = false;
    it->second.haveLast = false;
    it->second.next = 0;
}

bool WetRenderer::queueBlock(SourceState &state, ALuint source, const float *frames) noexcept {
    const ALuint buffer = state.buf[state.next];
    state.next ^= 1;
    alBufferData(buffer, mFormat, frames, static_cast<ALsizei>(mBlockFrames * sizeof(float)),
                 static_cast<ALsizei>(mSampleRate));
    alSourceQueueBuffers(source, 1, &buffer);
    return alGetError() == AL_NO_ERROR;
}

bool WetRenderer::renderBlock(spp::runtime::AudioSourceHandle handle, const float *dry, float *wet,
                              bool &wetValid) noexcept {
    wetValid = false;
    const auto it = mSources.find(handle);
    const ALuint source = mAdapter.sourceOf(handle);
    if (!mReady || it == mSources.end() || source == 0 || dry == nullptr || wet == nullptr) {
        ++mRenderFailures;
        return false;
    }
    SourceState &state = it->second;

    // Return buffers the source has finished with.
    ALint processed = 0;
    alGetSourcei(source, AL_BUFFERS_PROCESSED, &processed);
    while (processed-- > 0) {
        ALuint done = 0;
        alSourceUnqueueBuffers(source, 1, &done);
    }
    // Steady state: exactly one lead block is queued. Anything else means the
    // source has drifted from the model, so reset rather than guess.
    ALint queued = 0;
    alGetSourcei(source, AL_BUFFERS_QUEUED, &queued);
    const ALint expected = state.primed ? 1 : 0;
    if (queued != expected || alGetError() != AL_NO_ERROR) {
        ++mRenderFailures;
        resetSource(handle);
        return false;
    }

    const bool wasPrimed = state.primed;
    if (!wasPrimed) {
        if (!queueBlock(state, source, state.silence.data())) {
            ++mRenderFailures;
            resetSource(handle);
            return false;
        }
    }
    if (!queueBlock(state, source, dry)) {
        ++mRenderFailures;
        resetSource(handle);
        return false;
    }
    state.primed = true;

    ALint sourceState = 0;
    alGetSourcei(source, AL_SOURCE_STATE, &sourceState);
    if (sourceState != AL_PLAYING) {
        alSourcePlay(source);
    }

    // Renders exactly one block. The head of the queue is the previous block
    // (or the priming silence), so the output belongs to that block.
    ALCcontext *context = alcGetCurrentContext();
    ALCdevice *device = alcGetContextsDevice(context);
    alcRenderSamplesSOFT(device, wet, static_cast<ALCsizei>(mBlockFrames));
    if (alGetError() != AL_NO_ERROR) {
        ++mRenderFailures;
        resetSource(handle);
        return false;
    }
    wetValid = wasPrimed;
    return true;
}

std::size_t WetRenderer::pump(spp::runtime::AudioSourceHandle handle, SpscBlockRing &dryIn,
                              SpscBlockRing &wetOut) noexcept {
    const auto it = mSources.find(handle);
    if (!mReady || it == mSources.end()) {
        return 0;
    }
    SourceState &state = it->second;
    std::size_t processed = 0;
    std::uint64_t seq = 0;
    while (dryIn.pop(seq, state.dryScratch.data())) {
        ++processed;
        if (state.haveLast && seq != state.last + 1) {
            // A dry block was dropped upstream. The lead is now misaligned, so reset.
            resetSource(handle);
            ++mGapResets;
        }
        const std::uint64_t previous = state.last;
        bool wetValid = false;
        if (!renderBlock(handle, state.dryScratch.data(), state.wetScratch.data(), wetValid)) {
            continue; // renderBlock has already reset the source
        }
        if (wetValid) {
            // The rendered output belongs to the block submitted before this one.
            wetOut.push(previous, state.wetScratch.data());
        }
        state.last = seq;
        state.haveLast = true;
    }
    return processed;
}

} // namespace spp_bedrock::audio
