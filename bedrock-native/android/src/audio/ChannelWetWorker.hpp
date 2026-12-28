#pragma once

// Worker that renders each registered 3D channel through the OpenAL EFX chain.
//
// Each tick:
//   For each registered slot:
//     a. pause every source rendered so far in this tick. A paused source keeps
//        its queued lead block and is not mixed into the loopback output.
//     b. pump() renders the queued dry blocks. Only this source plays, so its wet
//        output is isolated. The block goes back to the slot's wet ring.
//   At the end of the tick, every source that played is paused again.
//
// Threading: tick() and the register calls hold mMutex. The FMOD mixer thread
// never takes it. It only touches ChannelBridgeSet's rings. The loopback context
// is process-wide (see OpenAlEfxAdapter::init), so the worker thread needs no
// alcMakeContextCurrent of its own.

#include <array>
#include <functional>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>

#include "audio/ChannelBridge.hpp"
#include "audio/OpenAlEfxAdapter.hpp"
#include "audio/WetRenderer.hpp"

namespace spp_bedrock::audio {

class ChannelWetWorker {
  public:
    explicit ChannelWetWorker(ChannelBridgeSet &bridge) noexcept : mBridge(bridge) {}
    ~ChannelWetWorker();
    ChannelWetWorker(const ChannelWetWorker &) = delete;
    ChannelWetWorker &operator=(const ChannelWetWorker &) = delete;

    // Opens the loopback renderer. With spawnThread, also starts the worker thread.
    // Tests pass false and call tick() themselves. Returns false if the loopback
    // device or AL_EXT_FLOAT32 is missing.
    bool start(int sampleRate, bool spawnThread = true) noexcept;
    // Stops and joins the thread, then releases every registered source.
    void stop() noexcept;
    [[nodiscard]] bool running() const noexcept { return mRunning.load(std::memory_order_acquire); }

    // Game thread. A slot must be registered after ChannelBridgeSet::activate()
    // and unregistered before deactivate().
    bool registerSlot(std::size_t slot) noexcept;
    void unregisterSlot(std::size_t slot) noexcept;

    // Runs `fn` on the renderer's adapter under the worker lock. For effect and
    // send configuration from the game thread. Never call it from the mixer thread.
    void configure(const std::function<void(OpenAlEfxAdapter &)> &fn);

    // One pass. Exposed so host tests can run it without the thread.
    void tick() noexcept;

    [[nodiscard]] std::uint64_t ticks() const noexcept { return mTicks.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t renderFailures() const noexcept;
    [[nodiscard]] std::uint64_t gapResets() const noexcept;

    // Source handle for a slot. Exposed for tests.
    [[nodiscard]] static spp::runtime::AudioSourceHandle handleFor(std::size_t slot) noexcept {
        return static_cast<spp::runtime::AudioSourceHandle>(slot + 1);
    }

  private:
    void run() noexcept;

    ChannelBridgeSet &mBridge;
    WetRenderer mRenderer;
    mutable std::mutex mMutex;
    std::array<bool, ChannelBridgeSet::kSlots> mRegistered{};
    std::array<spp::runtime::AudioSourceHandle, ChannelBridgeSet::kSlots> mPlaying{};
    std::size_t mPlayingCount = 0;
    std::thread mThread;
    std::atomic<bool> mStop{false};
    std::atomic<bool> mRunning{false};
    std::atomic<std::uint64_t> mTicks{0};
};

} // namespace spp_bedrock::audio
