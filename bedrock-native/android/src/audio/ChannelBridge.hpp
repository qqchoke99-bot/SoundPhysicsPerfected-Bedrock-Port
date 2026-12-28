#pragma once

// Per-channel bridge between an FMOD channel DSP and the OpenAL wet worker.
// Pure C++: no FMOD, no OpenAL. Host-testable.
//
// openal_full design (chosen by the user): for a 3D world channel the DSP output
// is the OpenAL-rendered block for that channel, aligned to the FMOD block
// counter. FMOD's own dry signal for that channel is muted by this path. When the
// rendered block is not ready, the output falls back to the dry block from kLag
// blocks earlier. The aligner in PcmBridge.hpp implements that choice.
//
// Threading:
//   * activate()/deactivate() run on the game thread while the FMOD DSP graph is
//     locked (FMOD_System_LockDSP), so the mixer cannot be inside process().
//   * process() runs on FMOD's mixer thread. It never allocates, locks, or logs.
//   * dryRing()/wetRing() are the worker-side endpoints of the per-slot SPSC rings.
//
// Channel layout: the worker renders mono. Input is downmixed to mono. Output is
// the rendered mono block written to every output channel. Stereo 3D voices would
// lose their panning in this path. Device evidence is needed for that case.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "audio/PcmBridge.hpp"

namespace spp_bedrock::audio {

class ChannelBridgeSet {
  public:
    static constexpr std::size_t kSlots = 32;
    static constexpr std::size_t kBlockFrames = 512;
    static constexpr std::size_t kRingBlocks = 8;
    static constexpr int kMaxChannels = 8;

    struct Counters {
        std::uint64_t blocks = 0;        // process() calls on active slots
        std::uint64_t aligned = 0;       // output came from the aligner (wet or dry fallback)
        std::uint64_t startupSilence = 0;// first kLag blocks of an activation
        std::uint64_t passThrough = 0;   // inactive slot or unsupported shape: input copied to output
        std::uint64_t shapeMismatch = 0; // length or channel count not supported
    };

    ChannelBridgeSet();

    // Game thread, with the FMOD DSP graph locked.
    void activate(std::size_t slot) noexcept;
    void deactivate(std::size_t slot) noexcept;
    [[nodiscard]] bool active(std::size_t slot) const noexcept;

    // Mixer thread. `in` and `out` are interleaved, `length * channels` floats.
    // Returns true when the output is the aligned block for this slot.
    bool process(std::size_t slot, const float *in, float *out, unsigned int length, int channels) noexcept;

    // Worker thread: SPSC endpoints for one slot.
    [[nodiscard]] SpscBlockRing &dryRing(std::size_t slot) noexcept;
    [[nodiscard]] SpscBlockRing &wetRing(std::size_t slot) noexcept;

    [[nodiscard]] Counters counters() const noexcept;

  private:
    struct Slot {
        std::atomic<bool> active{false};
        std::uint64_t sequence = 0;        // global per-slot block counter; never reset
        std::uint64_t blocksSinceActive = 0;
        BlockAligner aligner{kBlockFrames};
        SpscBlockRing dry{kBlockFrames, kRingBlocks};
        SpscBlockRing wet{kBlockFrames, kRingBlocks};
        std::vector<float> mono;
        std::vector<float> alignedMono;
    };

    std::vector<std::unique_ptr<Slot>> mSlots;
    std::atomic<std::uint64_t> mBlocks{0};
    std::atomic<std::uint64_t> mAligned{0};
    std::atomic<std::uint64_t> mStartupSilence{0};
    std::atomic<std::uint64_t> mPassThrough{0};
    std::atomic<std::uint64_t> mShapeMismatch{0};
};

} // namespace spp_bedrock::audio
