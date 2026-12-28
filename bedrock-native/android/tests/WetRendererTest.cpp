// Host test for the OpenAL loopback wet renderer. Uses OpenAL Soft's
// ALC_SOFT_loopback device, so no audio hardware is needed. Each check measures
// the rendered samples, not just the adapter's bookkeeping.
#include "audio/PcmBridge.hpp"
#include "audio/WetRenderer.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

using spp::acoustics::EaxReverbParameters;
using spp::runtime::AudioSourceHandle;
using spp::runtime::EfxEffectKind;
using spp::runtime::EfxGraphState;
using spp::runtime::EfxRoute;
using spp::runtime::LowPassParameters;
using spp_bedrock::audio::BlockAligner;
using spp_bedrock::audio::SpscBlockRing;
using spp_bedrock::audio::WetRenderer;

namespace {

constexpr int kRate = 48000;
constexpr std::size_t kBlock = 480;
constexpr double kPi = 3.14159265358979323846;
const AudioSourceHandle kSource = 7;

int failures = 0;
int checks = 0;

void check(bool ok, const char *what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

double rms(const std::vector<float> &x) {
    double sum = 0.0;
    for (float v : x) {
        sum += static_cast<double>(v) * v;
    }
    return std::sqrt(sum / static_cast<double>(x.size()));
}

// Submits `blocks` blocks of a sine at `freq` (or silence when amplitude is 0)
// and returns the last rendered block. The source's effect state carries across
// blocks. The output lags the input by one block, so callers take the last one.
std::vector<float> run(WetRenderer &r, double freq, float amplitude, int blocks, std::uint64_t &phase) {
    std::vector<float> dry(kBlock), wet(kBlock);
    for (int b = 0; b < blocks; ++b) {
        for (std::size_t i = 0; i < kBlock; ++i) {
            dry[i] = amplitude == 0.0f ? 0.0f
                                       : amplitude * static_cast<float>(std::sin(2.0 * kPi * freq * static_cast<double>(phase++) / kRate));
        }
        bool valid = false;
        if (!r.renderBlock(kSource, dry.data(), wet.data(), valid)) {
            std::printf("renderBlock failed at block %d\n", b);
            failures++;
            break;
        }
    }
    return wet;
}

// DC block whose value identifies its sequence number.
float dcValue(std::uint64_t seq) {
    return 0.1f + static_cast<float>(seq) * 0.001f;
}

// The struct's defaults leave the late and early reflection gains at 0, which
// makes the reverb silent. The tail test needs audible late reverb, so set them.
EaxReverbParameters tailReverb() {
    EaxReverbParameters p{};
    p.density = 1.0f;
    p.diffusion = 1.0f;
    p.gain = 0.5f;
    p.reflectionsGain = 0.5f;
    p.lateReverbGain = 2.0f;
    p.decayTime = 2.0f;
    p.decayHFRatio = 0.8f;
    p.sendFilterGain = 1.0f;
    p.sendFilterGainHF = 1.0f;
    return p;
}

void testEffectsOnRenderedOutput(WetRenderer &renderer) {
    std::uint64_t phase = 0;

    // Pass-through: direct gains at 1 keep the level of a 1 kHz tone.
    renderer.adapter().applyLowPass(kSource, LowPassParameters{1.0f, 1.0f});
    run(renderer, 1000.0, 0.5f, 4, phase);
    const double dryRms = 0.5 / std::sqrt(2.0);
    const double passRms = rms(run(renderer, 1000.0, 0.5f, 4, phase));
    std::printf("pass-through rms=%.4f (dry %.4f)\n", passRms, dryRms);
    check(passRms > dryRms * 0.9 && passRms < dryRms * 1.1, "pass-through keeps level (not silent, not amplified)");

    // High-frequency attenuation: the direct low-pass removes most of 8 kHz.
    renderer.adapter().applyLowPass(kSource, LowPassParameters{1.0f, 0.05f});
    run(renderer, 8000.0, 0.5f, 4, phase);
    const double hfRms = rms(run(renderer, 8000.0, 0.5f, 4, phase));
    std::printf("lowpass gainHF=0.05 at 8 kHz rms=%.4f\n", hfRms);
    check(hfRms < dryRms * 0.5, "direct low-pass attenuates high frequencies on the rendered output");

    // Gain 0 silences the direct path.
    renderer.adapter().applyLowPass(kSource, LowPassParameters{0.0f, 0.0f});
    const double silentRms = rms(run(renderer, 1000.0, 0.5f, 4, phase));
    check(silentRms < 1e-6, "direct gain 0 silences the output");

    // Reverb tail: direct path silent, reverb routed. After the input stops, the
    // tail must come from the effect. Without the route, the tail must be zero.
    const EaxReverbParameters reverb = tailReverb();
    check(renderer.adapter().applyReverb(kSource, reverb), "applyReverb for the tail test");
    EfxGraphState route{};
    route.eaxReverbEnabled = true;
    route.reverbSend = {EfxEffectKind::EaxReverb, EfxRoute::AuxiliarySend0, 1.0f, true};
    route.echoEnabled = false;
    route.eaxReverb = reverb;
    route.directLowPass = LowPassParameters{0.0f, 0.0f};
    check(renderer.adapter().setEfxRouting(kSource, route), "route reverb to the source");
    check(renderer.adapter().reverbSendIndexForTest(kSource) == 0, "reverb send index is recorded");

    run(renderer, 1000.0, 0.5f, 10, phase);
    const double tailRms = rms(run(renderer, 1000.0, 0.0f, 10, phase));
    std::printf("reverb tail rms after burst=%.6f\n", tailRms);
    check(tailRms > 1e-4, "reverb produces a tail after the input stops");

    // Control. The reverb decays over about 2 s, so first drain the routed tail
    // (about 4 s of silence). Then a burst with the route off must leave no tail.
    route.reverbSend.enabled = false;
    check(renderer.adapter().setEfxRouting(kSource, route), "unroute reverb");
    const double drainRms = rms(run(renderer, 1000.0, 0.0f, 400, phase));
    std::printf("drain of routed tail rms after ~4 s=%.9f\n", drainRms);
    run(renderer, 1000.0, 0.5f, 10, phase);
    const double noTailRms = rms(run(renderer, 1000.0, 0.0f, 10, phase));
    std::printf("tail after burst without reverb route rms=%.9f\n", noTailRms);
    check(noTailRms < 1e-6, "no tail without the reverb route (the tail comes from the effect)");

    // Restore pass-through for the alignment tests below.
    route.reverbSend.enabled = false;
    renderer.adapter().setEfxRouting(kSource, route);
    renderer.adapter().applyLowPass(kSource, LowPassParameters{1.0f, 1.0f});
    renderer.adapter().applyReverb(kSource, reverb); // unchanged values; keeps the slot loaded
}

// Each wet block must equal the DC value of the block it belongs to. This catches
// off-by-one tagging, which a level check cannot see.
void testPumpAlignment(WetRenderer &renderer) {
    renderer.resetSource(kSource);
    SpscBlockRing dryIn(kBlock, 256);
    SpscBlockRing wetOut(kBlock, 256);
    constexpr std::uint64_t kCount = 200;
    std::vector<float> dry(kBlock);
    for (std::uint64_t s = 0; s < kCount; ++s) {
        for (auto &v : dry) {
            v = dcValue(s);
        }
        dryIn.push(s, dry.data());
    }
    const std::size_t processed = renderer.pump(kSource, dryIn, wetOut);
    check(processed == kCount, "pump processes every submitted block");

    std::vector<float> wet(kBlock);
    std::uint64_t seq = 0;
    std::uint64_t expectSeq = 0;
    std::uint64_t mismatches = 0;
    std::uint64_t count = 0;
    while (wetOut.pop(seq, wet.data())) {
        if (seq != expectSeq) {
            ++mismatches;
        }
        expectSeq = seq + 1;
        // Skip the first block: the source's early fade-in is not the DC value.
        if (seq > 0) {
            const float want = dcValue(seq);
            // The wet block for seq should match dc(seq), not a neighbour's value.
            if (std::fabs(wet[kBlock / 2] - want) > 2e-4f) {
                ++mismatches;
            }
        }
        ++count;
    }
    std::printf("pump: wet blocks=%llu mismatches=%llu\n",
                static_cast<unsigned long long>(count), static_cast<unsigned long long>(mismatches));
    check(count == kCount - 1, "pump returns one wet block per block after priming");
    check(mismatches == 0, "each wet block carries the value of the block it belongs to");
}

void testGapReset(WetRenderer &renderer) {
    renderer.resetSource(kSource);
    const std::uint64_t resetsBefore = renderer.gapResets();
    SpscBlockRing dryIn(kBlock, 64);
    SpscBlockRing wetOut(kBlock, 64);
    std::vector<float> dry(kBlock);
    auto submit = [&](std::uint64_t s) {
        for (auto &v : dry) {
            v = dcValue(s);
        }
        dryIn.push(s, dry.data());
    };
    for (std::uint64_t s = 0; s <= 9; ++s) {
        submit(s);
    }
    submit(11); // block 10 was dropped upstream
    for (std::uint64_t s = 12; s <= 20; ++s) {
        submit(s);
    }
    renderer.pump(kSource, dryIn, wetOut);
    check(renderer.gapResets() == resetsBefore + 1, "a sequence gap resets the source once");

    std::vector<float> wet(kBlock);
    std::uint64_t seq = 0;
    std::uint64_t got = 0;
    std::uint64_t bad = 0;
    while (wetOut.pop(seq, wet.data())) {
        ++got;
        if (std::fabs(wet[kBlock / 2] - dcValue(seq)) > 2e-4f && seq != 0 && seq != 11) {
            ++bad;
        }
    }
    // Expected tags: 0..8 from blocks 1..9, then 11..19 from blocks 12..20.
    check(got == 18, "wet blocks: 9 before the gap and 9 after it");
    check(bad == 0, "wet blocks after the gap still carry the right values");
}

// End to end: FMOD-side aligner, the worker pump, and the OpenAL loopback
// together. Output N must be the DC value of block N-2 (wet, since the worker
// has returned it in time when pumped synchronously).
void testEndToEnd(WetRenderer &renderer) {
    renderer.resetSource(kSource);
    constexpr std::size_t kFrames = kBlock;
    SpscBlockRing dryToWorker(kFrames, 16);
    SpscBlockRing wetFromWorker(kFrames, 16);
    BlockAligner aligner(kFrames);
    std::vector<float> dry(kFrames), out(kFrames);
    std::uint64_t badSamples = 0;
    constexpr std::uint64_t kCount = 200;
    for (std::uint64_t n = 0; n < kCount; ++n) {
        for (auto &v : dry) {
            v = dcValue(n);
        }
        aligner.process(n, dry.data(), dryToWorker, wetFromWorker, out.data());
        renderer.pump(kSource, dryToWorker, wetFromWorker);
        if (n < BlockAligner::kLag) {
            continue;
        }
        // Wet tags are exact, so each output must match DC(N-2) within float noise.
        const float want = dcValue(n - BlockAligner::kLag);
        if (std::fabs(out[kFrames / 2] - want) > 2e-4f) {
            ++badSamples;
        }
    }
    const auto &c = aligner.counters();
    std::printf("end-to-end: wetUsed=%llu dryFallback=%llu badSamples=%llu\n",
                static_cast<unsigned long long>(c.wetUsed),
                static_cast<unsigned long long>(c.dryFallback),
                static_cast<unsigned long long>(badSamples));
    check(badSamples == 0, "end to end: every output is the wet of block N-2");
    check(c.wetUsed == kCount - BlockAligner::kLag, "end to end: wet used for every output after startup");
    check(c.dryFallback == 0, "end to end: no fallback when the worker keeps up");
}

} // namespace

int main() {
    WetRenderer renderer;
    if (!renderer.init(kRate, kBlock)) {
        std::printf("cannot open ALC_SOFT_loopback with mono float32; no checks ran\n");
        return 2;
    }
    check(renderer.ready(), "renderer is ready after init");
    check(renderer.registerSource(kSource), "register source");

    testEffectsOnRenderedOutput(renderer);
    testPumpAlignment(renderer);
    testGapReset(renderer);
    testEndToEnd(renderer);

    check(renderer.renderFailures() == 0, "no render failures");
    check(renderer.adapter().stats().alErrors == 0, "no AL errors");

    renderer.releaseSource(kSource);
    renderer.shutdown();
    check(!renderer.ready(), "shutdown leaves the renderer not ready");

    std::printf("WET renderer checks=%d failures=%d\n", checks, failures);
    std::printf("%s\n", failures == 0 ? "ALL PASS" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
