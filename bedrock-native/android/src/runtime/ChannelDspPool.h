#pragma once

// Fixed-capacity pool that maps FMOD channel handles to per-channel DSP slots.
// Pure C++: no FMOD, no allocation after construction, so it runs on the host.
//
// Not thread-safe. The owner (FmodDspProbe) holds its channel lock around every
// call. The mixer thread never touches the pool; it only sees the slot index
// the DSP was created with.

#include <cstddef>
#include <cstdint>

namespace spp_bedrock {

template <std::size_t N> class ChannelDspPool {
  public:
    static constexpr int kNone = -1;

    // Slot bound to `key`, or kNone.
    [[nodiscard]] int find(std::uintptr_t key) const noexcept {
        for (std::size_t i = 0; i < N; ++i) {
            if (mUsed[i] && mKeys[i] == key)
                return static_cast<int>(i);
        }
        return kNone;
    }

    // Binds a free slot to `key`. The caller checks find() first, so a key is
    // never bound twice. Returns kNone when the pool is full or key is 0.
    [[nodiscard]] int acquire(std::uintptr_t key) noexcept {
        if (key == 0)
            return kNone;
        for (std::size_t i = 0; i < N; ++i) {
            if (!mUsed[i]) {
                mUsed[i] = true;
                mKeys[i] = key;
                ++mInUse;
                return static_cast<int>(i);
            }
        }
        return kNone;
    }

    // Frees a slot. Ignores out-of-range or already-free slots.
    void release(int slot) noexcept {
        if (slot < 0 || static_cast<std::size_t>(slot) >= N)
            return;
        const auto i = static_cast<std::size_t>(slot);
        if (!mUsed[i])
            return;
        mUsed[i] = false;
        mKeys[i] = 0;
        --mInUse;
    }

    [[nodiscard]] bool used(int slot) const noexcept {
        return slot >= 0 && static_cast<std::size_t>(slot) < N && mUsed[static_cast<std::size_t>(slot)];
    }
    [[nodiscard]] std::size_t inUse() const noexcept { return mInUse; }
    [[nodiscard]] static constexpr std::size_t capacity() noexcept { return N; }

  private:
    bool mUsed[N] = {};
    std::uintptr_t mKeys[N] = {};
    std::size_t mInUse = 0;
};

} // namespace spp_bedrock
