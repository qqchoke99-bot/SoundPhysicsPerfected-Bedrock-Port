#pragma once

// Adds a reverb tail to FMOD's dry master block. Pure C++: no OpenAL, no FMOD.
//
// Model:
//   out = dry + gain * wet
//   * The dry block passes through at zero latency. It is never delayed or replaced.
//   * The worker receives the mono downmix of the dry block, or silence while
//     gated. Its reverb output comes back as `wet`.
//   * `wet` is the newest reverb block that has arrived. When none is fresh,
//     nothing is added. Dry audio is therefore never affected by a late worker.
//   * Predelay equals the worker's latency (about one to two blocks).
//   * `gain` moves toward the target by at most `rampPerBlock` per block, so a
//     change in target fades instead of clicking.
//
// Threading: process() runs on FMOD's mixer thread. It never allocates, locks,
// or logs. The counters are atomic so another thread can read them.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "audio/PcmBridge.hpp"

namespace spp_bedrock::audio {

class ReverbTailMixer {
  public:
    struct Counters {
        std::uint64_t blocks = 0;
        std::uint64_t tailMixed = 0;   // blocks that received a fresh wet block
        std::uint64_t noFreshTail = 0; // blocks with no fresh wet block (dry only)
        std::uint64_t gatedBlocks = 0; // blocks whose input to the worker was silenced
    };

    // `blockFrames` is fixed for the life of the mixer. `rampPerBlock` is the
    // largest gain change per block, in (0, 1].
    ReverbTailMixer(std::size_t blockFrames, float rampPerBlock);

    // Mixer thread. `dryIn` and `out` hold `blockFrames * channels` interleaved
    // floats. `targetGain` is the wet gain when not gated. `gated` silences the
    // worker input and fades the tail to zero.
    void process(const float *dryIn, float *out, std::size_t channels, SpscBlockRing &dryToWorker,
                 SpscBlockRing &wetFromWorker, bool gated, float targetGain) noexcept;

    [[nodiscard]] float gain() const noexcept { return mGain; }
    [[nodiscard]] Counters counters() const noexcept;

  private:
    std::size_t mBlockFrames;
    float mRamp;
    float mGain = 0.0f;
    std::uint64_t mSequence = 0;
    std::vector<float> mMono;
    std::vector<float> mWet;
    std::atomic<std::uint64_t> mBlocks{0};
    std::atomic<std::uint64_t> mTailMixed{0};
    std::atomic<std::uint64_t> mNoFreshTail{0};
    std::atomic<std::uint64_t> mGatedBlocks{0};
};

} // namespace spp_bedrock::audio
