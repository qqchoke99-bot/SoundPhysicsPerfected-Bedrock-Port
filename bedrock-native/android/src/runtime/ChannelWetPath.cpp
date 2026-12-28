#include "runtime/ChannelWetPath.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

#include "audio/ChannelBridge.hpp"
#include "audio/ChannelWetWorker.hpp"
#include "audio/OpenAlEfxAdapter.hpp"
#include "runtime/FmodDspProbe.h"

namespace spp_bedrock::wetpath {
namespace {

using audio::ChannelBridgeSet;
using audio::ChannelWetWorker;

// Process-lifetime objects, deliberately never destroyed. An FMOD callback that
// is still running during stop() then never touches freed memory.
ChannelBridgeSet &bridge() {
    static auto *instance = new ChannelBridgeSet();
    return *instance;
}

ChannelWetWorker &worker() {
    static auto *instance = new ChannelWetWorker(bridge());
    return *instance;
}

std::mutex g_controlMutex; // start() and stop() only
std::atomic<bool> g_running{false};

// Per-trace accounting, for the status line.
std::atomic<std::uint64_t> g_frames{0};         // applyFrame calls while running
std::atomic<std::uint64_t> g_framesWithReverb{0};
std::atomic<std::uint64_t> g_sourceTargets{0};  // channel sources given EFX parameters

// Runs with the FMOD DSP lock held, before addDSP. The bridge slot is live before
// the DSP can reach the mixer, and the worker renders it from the next tick.
void onAttached(void *, int slot) noexcept {
    const auto index = static_cast<std::size_t>(slot);
    bridge().activate(index);
    worker().registerSlot(index);
}

// Runs with the DSP lock held, before removeDSP. The worker releases the source
// first, then the bridge slot goes dark.
void onDetached(void *, int slot) noexcept {
    const auto index = static_cast<std::size_t>(slot);
    worker().unregisterSlot(index);
    bridge().deactivate(index);
}

// Mixer thread. Lock-free. Writes `out` as the aligned wet block or dry fallback.
void runWet(void *, int slot, const float *in, float *out, unsigned int length, int channels) noexcept {
    bridge().process(static_cast<std::size_t>(slot), in, out, length, channels);
}

const fmod_dsp_probe::ChannelLifecycle kLifecycle{&onAttached, &onDetached, nullptr};
const fmod_dsp_probe::ChannelWetHook kWetHook{&runWet, nullptr};

float clampUnit(float value) noexcept {
    if (!(value >= 0.0f)) // also catches NaN
        return 0.0f;
    return std::min(value, 1.0f);
}

} // namespace

bool start(int sampleRate) noexcept {
    std::lock_guard<std::mutex> lock(g_controlMutex);
    if (g_running.load(std::memory_order_acquire))
        return true;
    // The worker must be ready before the hooks go live, so registration succeeds.
    if (!worker().start(sampleRate, true))
        return false;
    fmod_dsp_probe::setChannelLifecycle(&kLifecycle);
    fmod_dsp_probe::setChannelWetHook(&kWetHook);
    g_running.store(true, std::memory_order_release);
    return true;
}

void stop() noexcept {
    std::lock_guard<std::mutex> lock(g_controlMutex);
    if (!g_running.load(std::memory_order_acquire))
        return;
    // Hooks come off first, so no new bridge work starts, then the worker stops.
    fmod_dsp_probe::setChannelWetHook(nullptr);
    fmod_dsp_probe::setChannelLifecycle(nullptr);
    g_running.store(false, std::memory_order_release);
    worker().stop();
}

bool running() noexcept { return g_running.load(std::memory_order_acquire); }

void applyFrame(const std::optional<spp::acoustics::EaxReverbParameters> &reverb,
                const std::vector<std::pair<void *, float>> &muffles) noexcept {
    if (!running() || muffles.empty())
        return;
    g_frames.fetch_add(1, std::memory_order_relaxed);
    if (reverb.has_value())
        g_framesWithReverb.fetch_add(1, std::memory_order_relaxed);

    struct Target {
        std::size_t slot;
        float muffle; // permeation factor in [0, 1], 1 = clear
    };
    std::vector<Target> targets;
    targets.reserve(muffles.size());
    for (const auto &[channel, muffle] : muffles) {
        const int slot = fmod_dsp_probe::slotOfChannel(channel);
        if (slot >= 0)
            targets.push_back({static_cast<std::size_t>(slot), clampUnit(muffle)});
    }
    if (targets.empty())
        return;
    g_sourceTargets.fetch_add(targets.size(), std::memory_order_relaxed);

    worker().configure([&](audio::OpenAlEfxAdapter &adapter) {
        for (const auto &target : targets) {
            const auto handle = ChannelWetWorker::handleFor(target.slot);
            if (reverb.has_value())
                adapter.applyReverb(handle, *reverb);
            // PlaybackSolution.muffle is a permeation factor (1 = clear). directMuffleFilter
            // takes a strength (1 = fully muffled), so pass 1 - permeation.
            const auto filter = spp::acoustics::directMuffleFilter(1.0 - static_cast<double>(target.muffle));
            adapter.applyDirectMuffle(handle, filter);
        }
    });
}

std::string statusLine() {
    const auto counters = bridge().counters();
    // The adapter's capabilities and reload counters are read under the worker lock.
    bool eaxReverb = false, echo = false, filters = false;
    std::uint64_t reverbUpdates = 0, alErrors = 0, rejected = 0;
    worker().configure([&](audio::OpenAlEfxAdapter &adapter) {
        eaxReverb = adapter.hasEaxReverb();
        echo = adapter.hasEcho();
        filters = adapter.hasFilters();
        reverbUpdates = adapter.stats().sharedReverbUpdates;
        alErrors = adapter.stats().alErrors;
        rejected = adapter.stats().rejectedCalls;
    });
    char buffer[640];
    std::snprintf(buffer, sizeof buffer,
                  "FMOD wet path: running=%d ticks=%llu renderFail=%llu gapResets=%llu blocks=%llu aligned=%llu "
                  "startupSilence=%llu passThrough=%llu shapeMismatch=%llu | frames=%llu withReverb=%llu "
                  "targets=%llu reverbUpdates=%llu alErrors=%llu rejected=%llu | eaxReverb=%d echo=%d filters=%d",
                  running() ? 1 : 0, static_cast<unsigned long long>(worker().ticks()),
                  static_cast<unsigned long long>(worker().renderFailures()),
                  static_cast<unsigned long long>(worker().gapResets()),
                  static_cast<unsigned long long>(counters.blocks),
                  static_cast<unsigned long long>(counters.aligned),
                  static_cast<unsigned long long>(counters.startupSilence),
                  static_cast<unsigned long long>(counters.passThrough),
                  static_cast<unsigned long long>(counters.shapeMismatch),
                  static_cast<unsigned long long>(g_frames.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_framesWithReverb.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_sourceTargets.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(reverbUpdates), static_cast<unsigned long long>(alErrors),
                  static_cast<unsigned long long>(rejected), eaxReverb ? 1 : 0, echo ? 1 : 0, filters ? 1 : 0);
    return buffer;
}

} // namespace spp_bedrock::wetpath
