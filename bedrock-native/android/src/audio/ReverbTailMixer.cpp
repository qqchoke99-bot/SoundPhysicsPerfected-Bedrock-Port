#include "audio/ReverbTailMixer.hpp"

#include <algorithm>
#include <cstring>

namespace spp_bedrock::audio {

ReverbTailMixer::ReverbTailMixer(std::size_t blockFrames, float rampPerBlock)
    : mBlockFrames(blockFrames), mRamp(rampPerBlock > 0.0f ? rampPerBlock : 1.0f), mMono(blockFrames, 0.0f),
      mWet(blockFrames, 0.0f) {}

void ReverbTailMixer::process(const float *dryIn, float *out, std::size_t channels, SpscBlockRing &dryToWorker,
                              SpscBlockRing &wetFromWorker, bool gated, float targetGain) noexcept {
    mBlocks.fetch_add(1, std::memory_order_relaxed);
    const std::size_t samples = mBlockFrames * channels;

    // 1. Worker input: mono downmix of the dry block, or silence while gated.
    //    Silence keeps the worker's state flowing so the tail decays.
    if (gated) {
        std::fill(mMono.begin(), mMono.end(), 0.0f);
        mGatedBlocks.fetch_add(1, std::memory_order_relaxed);
    } else {
        const float scale = 1.0f / static_cast<float>(channels);
        for (std::size_t i = 0; i < mBlockFrames; ++i) {
            float sum = 0.0f;
            for (std::size_t c = 0; c < channels; ++c)
                sum += dryIn[i * channels + c];
            mMono[i] = sum * scale;
        }
    }
    dryToWorker.push(mSequence, mMono.data()); // non-blocking; a full ring is counted by the ring

    // 2. Dry passes through untouched.
    std::memcpy(out, dryIn, samples * sizeof(float));

    // 3. Keep only the newest wet block. Older ones are dropped.
    bool fresh = false;
    std::uint64_t wetSequence = 0;
    while (wetFromWorker.pop(wetSequence, mWet.data()))
        fresh = true;

    // 4. Move the gain toward the target without jumping.
    const float target = gated ? 0.0f : targetGain;
    if (mGain < target)
        mGain = std::min(target, mGain + mRamp);
    else if (mGain > target)
        mGain = std::max(target, mGain - mRamp);

    // 5. Add the tail. Only when a fresh block arrived.
    if (fresh && mGain > 0.0f) {
        for (std::size_t i = 0; i < mBlockFrames; ++i) {
            const float wet = mWet[i] * mGain;
            for (std::size_t c = 0; c < channels; ++c)
                out[i * channels + c] += wet;
        }
        mTailMixed.fetch_add(1, std::memory_order_relaxed);
    } else {
        mNoFreshTail.fetch_add(1, std::memory_order_relaxed);
    }

    ++mSequence;
}

ReverbTailMixer::Counters ReverbTailMixer::counters() const noexcept {
    Counters c;
    c.blocks = mBlocks.load(std::memory_order_relaxed);
    c.tailMixed = mTailMixed.load(std::memory_order_relaxed);
    c.noFreshTail = mNoFreshTail.load(std::memory_order_relaxed);
    c.gatedBlocks = mGatedBlocks.load(std::memory_order_relaxed);
    return c;
}

} // namespace spp_bedrock::audio
