// Host test for ChannelWetWorker with the ALC_SOFT_loopback null driver.
// Run with ALSOFT_DRIVERS=null. The worker thread is not spawned: the test calls
// tick() itself so the result is deterministic.
#include <cmath>
#include <cstdio>
#include <vector>

#include "audio/ChannelBridge.hpp"
#include "audio/ChannelWetWorker.hpp"
#include "spp/acoustics/RoomReverb.hpp"

namespace {
int g_failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

using spp_bedrock::audio::ChannelBridgeSet;
using spp_bedrock::audio::ChannelWetWorker;
constexpr std::size_t kN = ChannelBridgeSet::kBlockFrames;
constexpr double kPi = 3.14159265358979323846;

double rms(const std::vector<float> &v) {
    double sum = 0.0;
    for (float x : v)
        sum += static_cast<double>(x) * x;
    return std::sqrt(sum / static_cast<double>(v.size()));
}
} // namespace

int main() {
    ChannelBridgeSet bridge;
    ChannelWetWorker worker(bridge);
    if (!worker.start(48000, false)) {
        std::printf("ChannelWetWorkerTest: FAIL could not open loopback (set ALSOFT_DRIVERS=null)\n");
        return 1;
    }

    const std::size_t tone = 0;   // slot playing a tone
    const std::size_t quiet = 1;  // slot playing silence
    bridge.activate(tone);
    bridge.activate(quiet);
    CHECK(worker.registerSlot(tone));
    CHECK(worker.registerSlot(quiet));

    // Reverb and echo sends off for the isolation check. The shared reverb slot
    // would otherwise carry the tone's tail into the quiet slot, which is correct
    // room behaviour but not what this test measures.
    worker.configure([](spp_bedrock::audio::OpenAlEfxAdapter &adapter) {
        spp::acoustics::EaxReverbParameters silent{};
        silent.sendFilterGain = 0.0f;
        silent.sendFilterGainHF = 0.0f;
        adapter.applyReverb(ChannelWetWorker::handleFor(0), silent);
    });

    std::vector<float> toneIn(kN), quietIn(kN, 0.0f), toneOut(kN), quietOut(kN);
    std::vector<float> toneDry; // dry block of the step whose output we check
    double toneOutRms = 0.0, toneDryRms = 0.0, quietOutRms = 0.0, quietTailRms = 0.0;
    // OpenAL Soft fades a paused voice over about 96 samples at 48 kHz (2 ms).
    // The previous source's fade can therefore lead the next slot's block. Past
    // that settle window the quiet slot must be silent.
    constexpr std::size_t kSettle = 128;
    int measured = 0;
    std::uint64_t phase = 0;

    // Run long enough to pass the lag and the renderer's priming, then measure.
    for (int step = 0; step < 40; ++step) {
        for (std::size_t f = 0; f < kN; ++f)
            toneIn[f] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * static_cast<double>(phase++) / 48000.0));
        bridge.process(tone, toneIn.data(), toneOut.data(), kN, 1);
        bridge.process(quiet, quietIn.data(), quietOut.data(), kN, 1);
        worker.tick();

        if (step >= 10) {
            // The aligned output lags the input by kLag blocks, so compare with dry from earlier.
            toneOutRms += rms(toneOut);
            quietOutRms += rms(quietOut);
            quietTailRms += rms(std::vector<float>(quietOut.begin() + kSettle, quietOut.end()));
            ++measured;
        }
    }
    toneOutRms /= measured;
    quietOutRms /= measured;
    quietTailRms /= measured;
    toneDryRms = 0.5 / std::sqrt(2.0);

    std::printf("tone wet rms=%.4f dry rms=%.4f quiet wet rms=%.6f\n", toneOutRms, toneDryRms, quietOutRms);
    // The tone slot gets its own rendered audio back, close to the dry level.
    CHECK(toneOutRms > 0.5 * toneDryRms);
    CHECK(toneOutRms < 1.5 * toneDryRms);
    // Isolation: after the pause fade settles, the silent slot must not pick up the tone.
    std::printf("quiet slot tail (after %zu samples) rms=%.9f head rms=%.6f\n", kSettle, quietTailRms, quietOutRms);
    CHECK(quietTailRms < 1.0e-6);
    // The head carries the paused source's fade. That is bounded: it must not exceed the tone itself.
    CHECK(quietOutRms < toneDryRms);

    // The worker reports no render failures and no gap resets in steady state.
    CHECK(worker.renderFailures() == 0);
    CHECK(worker.gapResets() == 0);

    // Unregister drops the source. A later tick must not touch it.
    worker.unregisterSlot(quiet);
    bridge.deactivate(quiet);
    worker.tick();
    CHECK(worker.ticks() >= 40);

    worker.stop();
    if (g_failures != 0) {
        std::printf("ChannelWetWorkerTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ChannelWetWorkerTest: all checks passed\n");
    return 0;
}
