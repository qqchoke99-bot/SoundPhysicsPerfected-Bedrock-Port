#include "audio/ChannelWetWorker.hpp"

#include <chrono>

namespace spp_bedrock::audio {

namespace {
constexpr auto kTickPeriod = std::chrono::milliseconds(1);
} // namespace

ChannelWetWorker::~ChannelWetWorker() { stop(); }

bool ChannelWetWorker::start(int sampleRate, bool spawnThread) noexcept {
    if (mRunning.load(std::memory_order_acquire))
        return true;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (!mRenderer.init(sampleRate, ChannelBridgeSet::kBlockFrames))
            return false;
    }
    mStop.store(false, std::memory_order_release);
    if (spawnThread) {
        try {
            mThread = std::thread([this] { run(); });
        } catch (...) {
            stop();
            return false;
        }
    }
    mRunning.store(true, std::memory_order_release);
    return true;
}

void ChannelWetWorker::stop() noexcept {
    mStop.store(true, std::memory_order_release);
    if (mThread.joinable())
        mThread.join();
    mRunning.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mMutex);
    for (std::size_t slot = 0; slot < ChannelBridgeSet::kSlots; ++slot) {
        if (mRegistered[slot]) {
            mRenderer.releaseSource(handleFor(slot));
            mRegistered[slot] = false;
        }
    }
    mRenderer.shutdown(); // no-op when never initialised
}

bool ChannelWetWorker::registerSlot(std::size_t slot) noexcept {
    if (slot >= ChannelBridgeSet::kSlots)
        return false;
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mRenderer.ready())
        return false;
    if (mRegistered[slot])
        return true;
    if (!mRenderer.registerSource(handleFor(slot)))
        return false;
    mRegistered[slot] = true;
    return true;
}

void ChannelWetWorker::unregisterSlot(std::size_t slot) noexcept {
    if (slot >= ChannelBridgeSet::kSlots)
        return;
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mRegistered[slot])
        return;
    mRenderer.releaseSource(handleFor(slot));
    mRegistered[slot] = false;
}

void ChannelWetWorker::tick() noexcept {
    std::lock_guard<std::mutex> lock(mMutex);
    mTicks.fetch_add(1, std::memory_order_relaxed);
    if (!mRenderer.ready())
        return;
    mPlayingCount = 0;
    for (std::size_t slot = 0; slot < ChannelBridgeSet::kSlots; ++slot) {
        if (!mRegistered[slot] || !mBridge.active(slot))
            continue;
        // Pause what has already rendered this tick, so this source is the only one mixed.
        for (std::size_t i = 0; i < mPlayingCount; ++i)
            mRenderer.pauseSource(mPlaying[i]);
        mPlayingCount = 0;
        const auto handle = handleFor(slot);
        if (mRenderer.pump(handle, mBridge.dryRing(slot), mBridge.wetRing(slot)) > 0)
            mPlaying[mPlayingCount++] = handle;
    }
    // Leave nothing playing between ticks. Queues stay intact.
    for (std::size_t i = 0; i < mPlayingCount; ++i)
        mRenderer.pauseSource(mPlaying[i]);
    mPlayingCount = 0;
}

void ChannelWetWorker::configure(const std::function<void(OpenAlEfxAdapter &)> &fn) {
    std::lock_guard<std::mutex> lock(mMutex);
    fn(mRenderer.adapter());
}

std::uint64_t ChannelWetWorker::renderFailures() const noexcept {
    std::lock_guard<std::mutex> lock(mMutex);
    return mRenderer.renderFailures();
}

std::uint64_t ChannelWetWorker::gapResets() const noexcept {
    std::lock_guard<std::mutex> lock(mMutex);
    return mRenderer.gapResets();
}

void ChannelWetWorker::run() noexcept {
    while (!mStop.load(std::memory_order_acquire)) {
        tick();
        std::this_thread::sleep_for(kTickPeriod);
    }
}

} // namespace spp_bedrock::audio
