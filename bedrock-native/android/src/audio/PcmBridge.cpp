#include "audio/PcmBridge.hpp"

#include <algorithm>

#include <cstring>

namespace spp_bedrock::audio {

SpscBlockRing::SpscBlockRing(std::size_t blockFrames, std::size_t capacity)
    : mBlockFrames(blockFrames),
      mSlots(capacity + 1),
      mData((capacity + 1) * blockFrames, 0.0f),
      mSequence(capacity + 1, 0) {}

bool SpscBlockRing::push(std::uint64_t sequence, const float *frames) noexcept {
    const std::size_t tail = mTail.load(std::memory_order_relaxed);
    const std::size_t next = (tail + 1) % mSlots;
    if (next == mHead.load(std::memory_order_acquire)) {
        mDroppedFull.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    std::memcpy(&mData[tail * mBlockFrames], frames, mBlockFrames * sizeof(float));
    mSequence[tail] = sequence;
    mTail.store(next, std::memory_order_release); // publishes the copy above
    return true;
}

bool SpscBlockRing::pop(std::uint64_t &sequence, float *frames) noexcept {
    const std::size_t head = mHead.load(std::memory_order_relaxed);
    if (head == mTail.load(std::memory_order_acquire)) {
        return false;
    }
    std::memcpy(frames, &mData[head * mBlockFrames], mBlockFrames * sizeof(float));
    sequence = mSequence[head];
    mHead.store((head + 1) % mSlots, std::memory_order_release);
    return true;
}

BlockAligner::BlockAligner(std::size_t blockFrames)
    : mBlockFrames(blockFrames),
      mDryHistory(kHistory * blockFrames, 0.0f),
      mPendingWet(blockFrames, 0.0f) {}

void BlockAligner::reset() noexcept {
    std::fill(mDryHistory.begin(), mDryHistory.end(), 0.0f);
    std::fill(mPendingWet.begin(), mPendingWet.end(), 0.0f);
    mHavePending = false;
    mPendingSequence = 0;
}

void BlockAligner::process(std::uint64_t sequence, const float *dryIn, SpscBlockRing &dryToWorker,
                           SpscBlockRing &wetFromWorker, float *out) noexcept {
    // Hand this block to the worker first. A full ring drops it, and the ring counts the drop.
    // The worker sees the gap and resets its renderer, so the drop cannot misalign output.
    dryToWorker.push(sequence, dryIn);

    if (sequence < kLag) {
        std::memset(out, 0, mBlockFrames * sizeof(float));
        ++mCounters.startupSilence;
    } else {
        // Output the block that is kLag behind this one.
        const std::uint64_t want = sequence - kLag;
        bool gotWet = false;
        // Wet blocks are read in order. Older blocks are stale and are dropped.
        // A newer block is held in mPendingWet and is not consumed or discarded.
        for (;;) {
            if (!mHavePending) {
                if (!wetFromWorker.pop(mPendingSequence, mPendingWet.data())) {
                    break;
                }
                mHavePending = true;
            }
            if (mPendingSequence == want) {
                std::memcpy(out, mPendingWet.data(), mBlockFrames * sizeof(float));
                mHavePending = false;
                gotWet = true;
                break;
            }
            if (mPendingSequence < want) {
                ++mCounters.staleWetDropped;
                mHavePending = false;
                continue;
            }
            ++mCounters.wetDeferred;
            break;
        }
        if (gotWet) {
            ++mCounters.wetUsed;
        } else {
            const float *dryOld = &mDryHistory[(want % kHistory) * mBlockFrames];
            std::memcpy(out, dryOld, mBlockFrames * sizeof(float));
            ++mCounters.dryFallback;
        }
    }

    std::memcpy(&mDryHistory[(sequence % kHistory) * mBlockFrames], dryIn, mBlockFrames * sizeof(float));
}

} // namespace spp_bedrock::audio
