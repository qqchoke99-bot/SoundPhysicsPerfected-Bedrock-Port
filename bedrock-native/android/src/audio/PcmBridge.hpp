#pragma once

// Sample-path core between FMOD's mixer thread and an OpenAL worker thread.
// Pure C++: no OpenAL, no FMOD. Everything here is host-testable.
//
// Threading contract:
//   * SpscBlockRing has exactly one producer and one consumer thread.
//   * BlockAligner::process runs on the FMOD mixer thread. It never allocates,
//     blocks, locks, or logs. It only copies fixed-size blocks.
//   * The worker thread pops dry blocks, renders them, and pushes wet blocks.
//
// Latency policy:
//   The output for FMOD block N is the processed block N-kLag, or the dry block
//   N-kLag when the processed block is not ready. Output is never a mix of the
//   two inside one block. Dry and processed audio share the same latency, so
//   the fallback is deterministic and does not shift timing.
//
//   kLag is 2 because the renderer keeps one block queued ahead (see
//   WetRenderer). The worker can return block N-2 while FMOD is on block N.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace spp_bedrock::audio {

class SpscBlockRing {
  public:
    // Allocates all storage here. `capacity` blocks can be held at once.
    SpscBlockRing(std::size_t blockFrames, std::size_t capacity);

    // Producer side. Copies one block. Returns false when the ring is full and
    // counts the drop in droppedFull().
    bool push(std::uint64_t sequence, const float *frames) noexcept;

    // Consumer side. Copies one block into `frames`. Returns false when empty.
    bool pop(std::uint64_t &sequence, float *frames) noexcept;

    [[nodiscard]] std::size_t blockFrames() const noexcept { return mBlockFrames; }
    [[nodiscard]] std::uint64_t droppedFull() const noexcept {
        return mDroppedFull.load(std::memory_order_relaxed);
    }

  private:
    std::size_t mBlockFrames;
    std::size_t mSlots; // capacity + 1: one slot is kept empty to tell full from empty
    std::vector<float> mData;
    std::vector<std::uint64_t> mSequence;
    alignas(64) std::atomic<std::size_t> mHead{0}; // consumer index
    alignas(64) std::atomic<std::size_t> mTail{0}; // producer index
    std::atomic<std::uint64_t> mDroppedFull{0};
};

class BlockAligner {
  public:
    // Must match the worker's latency. See the header comment.
    static constexpr std::uint64_t kLag = 2;

    struct Counters {
        std::uint64_t wetUsed = 0;         // output was the processed block N-kLag
        std::uint64_t dryFallback = 0;     // output was dry block N-kLag
        std::uint64_t startupSilence = 0;  // fewer than kLag blocks have arrived
        std::uint64_t staleWetDropped = 0; // wet arrived for an older block and was discarded
        std::uint64_t wetDeferred = 0;     // wet arrived for a newer block and is held for its turn
    };

    explicit BlockAligner(std::size_t blockFrames);

    // Called once per FMOD mixer block, on the mixer thread. `sequence` is the
    // FMOD block counter and increases by one per call. Writes `dryIn` to
    // `dryToWorker` and fills `out` (blockFrames samples).
    void process(std::uint64_t sequence, const float *dryIn, SpscBlockRing &dryToWorker,
                 SpscBlockRing &wetFromWorker, float *out) noexcept;

    [[nodiscard]] const Counters &counters() const noexcept { return mCounters; }

    // Clears the dry history and any held wet block. Call only when no process()
    // is running (the owner holds the FMOD DSP graph lock). Counters are kept.
    void reset() noexcept;

  private:
    static constexpr std::size_t kHistory = kLag + 1;

    std::size_t mBlockFrames;
    std::vector<float> mDryHistory;     // kHistory blocks, indexed by sequence % kHistory
    std::vector<float> mPendingWet;     // a wet block for a newer output, held until its turn
    bool mHavePending = false;
    std::uint64_t mPendingSequence = 0;
    Counters mCounters{};
};

} // namespace spp_bedrock::audio
