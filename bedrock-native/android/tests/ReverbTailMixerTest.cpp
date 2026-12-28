// Host test for the reverb tail mixer. Pure C++: the worker is simulated by
// pushing wet blocks into the ring by hand. No OpenAL, no FMOD.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "audio/PcmBridge.hpp"
#include "audio/ReverbTailMixer.hpp"

using spp_bedrock::audio::ReverbTailMixer;
using spp_bedrock::audio::SpscBlockRing;

static int g_failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

namespace {

constexpr std::size_t kFrames = 64;
constexpr std::size_t kCh = 2;

std::vector<float> stereoBlock(float left, float right) {
    std::vector<float> b(kFrames * kCh);
    for (std::size_t i = 0; i < kFrames; ++i) {
        b[i * kCh] = left;
        b[i * kCh + 1] = right;
    }
    return b;
}

bool bitEqual(const std::vector<float> &a, const std::vector<float> &b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

// Drain the worker-side ring as the worker would, returning the last block seen.
bool popAll(SpscBlockRing &ring, std::vector<float> &last) {
    std::uint64_t seq = 0;
    bool any = false;
    std::vector<float> tmp(kFrames);
    while (ring.pop(seq, tmp.data())) {
        last = tmp;
        any = true;
    }
    return any;
}

void testDryPassesThroughBitExact() {
    ReverbTailMixer mixer(kFrames, 1.0f);
    SpscBlockRing toWorker(kFrames, 8), fromWorker(kFrames, 8);
    const auto dry = stereoBlock(0.125f, -0.75f);
    std::vector<float> out(kFrames * kCh, 0.0f);
    mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, false, 0.0f);
    CHECK(bitEqual(dry, out));
}

void testWorkerReceivesMonoDownmix() {
    ReverbTailMixer mixer(kFrames, 1.0f);
    SpscBlockRing toWorker(kFrames, 8), fromWorker(kFrames, 8);
    const auto dry = stereoBlock(0.2f, 0.6f);
    std::vector<float> out(kFrames * kCh);
    mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, false, 0.0f);
    std::vector<float> got;
    CHECK(popAll(toWorker, got));
    bool ok = got.size() == kFrames;
    for (float v : got)
        ok = ok && std::fabs(v - 0.4f) < 1e-6f;
    CHECK(ok);
}

void testFreshTailIsAddedToDry() {
    ReverbTailMixer mixer(kFrames, 1.0f); // ramp 1: gain reaches target at once
    SpscBlockRing toWorker(kFrames, 8), fromWorker(kFrames, 8);
    // Worker returns a wet block of 0.1 before the mix call.
    std::vector<float> wet(kFrames, 0.1f);
    CHECK(fromWorker.push(0, wet.data()));
    const auto dry = stereoBlock(0.3f, 0.3f);
    std::vector<float> out(kFrames * kCh);
    mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, false, 1.0f);
    bool ok = true;
    for (std::size_t i = 0; i < out.size(); ++i)
        ok = ok && std::fabs(out[i] - 0.4f) < 1e-6f;
    CHECK(ok);
    CHECK(mixer.counters().tailMixed == 1);
}

void testNoFreshTailLeavesDryUntouched() {
    ReverbTailMixer mixer(kFrames, 1.0f);
    SpscBlockRing toWorker(kFrames, 8), fromWorker(kFrames, 8);
    const auto dry = stereoBlock(0.5f, -0.5f);
    std::vector<float> out(kFrames * kCh);
    mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, false, 1.0f);
    CHECK(bitEqual(dry, out));
    CHECK(mixer.counters().noFreshTail == 1);
}

void testGatedSilencesInputAndTail() {
    ReverbTailMixer mixer(kFrames, 1.0f);
    SpscBlockRing toWorker(kFrames, 8), fromWorker(kFrames, 8);
    std::vector<float> wet(kFrames, 0.2f);
    CHECK(fromWorker.push(0, wet.data()));
    const auto dry = stereoBlock(0.25f, 0.25f);
    std::vector<float> out(kFrames * kCh);
    mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, true, 1.0f);

    // Worker input is silence while gated.
    std::vector<float> got;
    CHECK(popAll(toWorker, got));
    bool silent = got.size() == kFrames;
    for (float v : got)
        silent = silent && v == 0.0f;
    CHECK(silent);
    // Gain is ramped to zero in one block with ramp 1, so the output is dry.
    CHECK(bitEqual(dry, out));
    CHECK(mixer.counters().gatedBlocks == 1);
}

void testGainRampsWithoutJumping() {
    ReverbTailMixer mixer(kFrames, 0.25f);
    SpscBlockRing toWorker(kFrames, 64), fromWorker(kFrames, 64);
    std::vector<float> wet(kFrames, 1.0f);
    const auto dry = stereoBlock(0.0f, 0.0f);
    std::vector<float> out(kFrames * kCh);
    float seen[4] = {0, 0, 0, 0};
    for (int n = 0; n < 4; ++n) {
        CHECK(fromWorker.push(static_cast<std::uint64_t>(n), wet.data()));
        mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, false, 1.0f);
        seen[n] = mixer.gain();
    }
    CHECK(std::fabs(seen[0] - 0.25f) < 1e-6f);
    CHECK(std::fabs(seen[1] - 0.50f) < 1e-6f);
    CHECK(std::fabs(seen[2] - 0.75f) < 1e-6f);
    CHECK(std::fabs(seen[3] - 1.00f) < 1e-6f);
    // Gain stays at the target and does not overshoot.
    CHECK(std::fabs(mixer.gain() - 1.0f) < 1e-6f);
}

void testGatedFadeIsGradual() {
    ReverbTailMixer mixer(kFrames, 0.25f);
    SpscBlockRing toWorker(kFrames, 64), fromWorker(kFrames, 64);
    std::vector<float> wet(kFrames, 1.0f);
    const auto dry = stereoBlock(0.0f, 0.0f);
    std::vector<float> out(kFrames * kCh);
    for (int n = 0; n < 4; ++n) {
        CHECK(fromWorker.push(static_cast<std::uint64_t>(n), wet.data()));
        mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, false, 1.0f);
    }
    CHECK(std::fabs(mixer.gain() - 1.0f) < 1e-6f);
    // Gate on: the gain must drop by at most one ramp step per block.
    float prev = mixer.gain();
    for (int n = 4; n < 8; ++n) {
        CHECK(fromWorker.push(static_cast<std::uint64_t>(n), wet.data()));
        mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, true, 1.0f);
        CHECK(prev - mixer.gain() <= 0.25f + 1e-6f);
        prev = mixer.gain();
    }
    CHECK(mixer.gain() == 0.0f);
}

void testRingFullDropsWithoutBlocking() {
    ReverbTailMixer mixer(kFrames, 1.0f);
    SpscBlockRing toWorker(kFrames, 2), fromWorker(kFrames, 8);
    const auto dry = stereoBlock(0.1f, 0.1f);
    std::vector<float> out(kFrames * kCh);
    // Nothing drains toWorker. Calls must return and count drops.
    for (int n = 0; n < 10; ++n)
        mixer.process(dry.data(), out.data(), kCh, toWorker, fromWorker, false, 0.0f);
    CHECK(toWorker.droppedFull() > 0);
    CHECK(mixer.counters().blocks == 10);
}

} // namespace

int main() {
    testDryPassesThroughBitExact();
    testWorkerReceivesMonoDownmix();
    testFreshTailIsAddedToDry();
    testNoFreshTailLeavesDryUntouched();
    testGatedSilencesInputAndTail();
    testGainRampsWithoutJumping();
    testGatedFadeIsGradual();
    testRingFullDropsWithoutBlocking();
    if (g_failures != 0) {
        std::printf("ReverbTailMixerTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ReverbTailMixerTest: all checks passed\n");
    return 0;
}
