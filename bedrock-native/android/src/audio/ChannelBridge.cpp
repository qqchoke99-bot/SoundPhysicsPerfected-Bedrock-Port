#include "audio/ChannelBridge.hpp"

#include <cstring>

namespace spp_bedrock::audio {

ChannelBridgeSet::ChannelBridgeSet() {
    mSlots.reserve(kSlots);
    for (std::size_t i = 0; i < kSlots; ++i) {
        auto slot = std::make_unique<Slot>();
        slot->mono.assign(kBlockFrames, 0.0f);
        slot->alignedMono.assign(kBlockFrames, 0.0f);
        mSlots.push_back(std::move(slot));
    }
}

void ChannelBridgeSet::activate(std::size_t slot) noexcept {
    if (slot >= kSlots)
        return;
    Slot &s = *mSlots[slot];
    // The DSP graph is locked, so the mixer is not inside process(). Clear the
    // aligner so this activation starts from silence and dry history.
    s.aligner.reset();
    s.blocksSinceActive = 0;
    s.active.store(true, std::memory_order_release);
}

void ChannelBridgeSet::deactivate(std::size_t slot) noexcept {
    if (slot >= kSlots)
        return;
    mSlots[slot]->active.store(false, std::memory_order_release);
}

bool ChannelBridgeSet::active(std::size_t slot) const noexcept {
    return slot < kSlots && mSlots[slot]->active.load(std::memory_order_acquire);
}

bool ChannelBridgeSet::process(std::size_t slot, const float *in, float *out, unsigned int length,
                               int channels) noexcept {
    mBlocks.fetch_add(1, std::memory_order_relaxed);
    const bool shapeOk = in != nullptr && out != nullptr && slot < kSlots && length == kBlockFrames &&
                         channels >= 1 && channels <= kMaxChannels;
    if (!shapeOk) {
        if (slot < kSlots && in != nullptr && out != nullptr && length <= kBlockFrames && channels >= 1 &&
            channels <= kMaxChannels) {
            // Plain copy keeps the dry signal for this block.
            std::memcpy(out, in, static_cast<std::size_t>(length) * channels * sizeof(float));
        }
        mShapeMismatch.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    Slot &s = *mSlots[slot];
    if (!s.active.load(std::memory_order_acquire)) {
        std::memcpy(out, in, static_cast<std::size_t>(length) * channels * sizeof(float));
        mPassThrough.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    // Mono downmix. Average the channels when there are several.
    const auto ch = static_cast<std::size_t>(channels);
    if (ch == 1) {
        std::memcpy(s.mono.data(), in, kBlockFrames * sizeof(float));
    } else {
        const float scale = 1.0f / static_cast<float>(ch);
        for (std::size_t f = 0; f < kBlockFrames; ++f) {
            float sum = 0.0f;
            for (std::size_t c = 0; c < ch; ++c)
                sum += in[f * ch + c];
            s.mono[f] = sum * scale;
        }
    }

    // Aligner pushes the dry block to the worker and returns the aligned block.
    // The sequence is global per slot, so a stale block from an earlier activation
    // is dropped by the aligner rather than played.
    s.aligner.process(s.sequence, s.mono.data(), s.dry, s.wet, s.alignedMono.data());
    ++s.sequence;

    const bool silent = s.blocksSinceActive < BlockAligner::kLag;
    ++s.blocksSinceActive;
    if (silent) {
        std::memset(s.alignedMono.data(), 0, kBlockFrames * sizeof(float));
        mStartupSilence.fetch_add(1, std::memory_order_relaxed);
    } else {
        mAligned.fetch_add(1, std::memory_order_relaxed);
    }

    for (std::size_t f = 0; f < kBlockFrames; ++f) {
        const float v = s.alignedMono[f];
        for (std::size_t c = 0; c < ch; ++c)
            out[f * ch + c] = v;
    }
    return !silent;
}

SpscBlockRing &ChannelBridgeSet::dryRing(std::size_t slot) noexcept { return mSlots[slot]->dry; }

SpscBlockRing &ChannelBridgeSet::wetRing(std::size_t slot) noexcept { return mSlots[slot]->wet; }

ChannelBridgeSet::Counters ChannelBridgeSet::counters() const noexcept {
    Counters c;
    c.blocks = mBlocks.load(std::memory_order_relaxed);
    c.aligned = mAligned.load(std::memory_order_relaxed);
    c.startupSilence = mStartupSilence.load(std::memory_order_relaxed);
    c.passThrough = mPassThrough.load(std::memory_order_relaxed);
    c.shapeMismatch = mShapeMismatch.load(std::memory_order_relaxed);
    return c;
}

} // namespace spp_bedrock::audio
