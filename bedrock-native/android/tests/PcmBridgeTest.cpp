// Host test for the pure PCM bridge (SpscBlockRing + BlockAligner).
// No OpenAL, no FMOD. Includes a threaded run that exercises the real SPSC
// ordering. Build with -fsanitize=thread to check the memory ordering.
#include "audio/PcmBridge.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

using spp_bedrock::audio::BlockAligner;
using spp_bedrock::audio::SpscBlockRing;

namespace {

int failures = 0;
int checks = 0;

void check(bool ok, const char *what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

bool near(float a, float b) {
    return std::fabs(a - b) < 1e-6f;
}

void testRingOrderAndFull() {
    constexpr std::size_t kFrames = 4;
    SpscBlockRing ring(kFrames, 2);
    float in[kFrames] = {1, 2, 3, 4};
    float out[kFrames] = {};
    std::uint64_t seq = 99;

    check(!ring.pop(seq, out), "empty ring pops nothing");
    check(ring.push(10, in), "push 1 succeeds");
    in[0] = 5;
    check(ring.push(11, in), "push 2 succeeds");
    in[0] = 6;
    check(!ring.push(12, in), "push 3 fails on a capacity-2 ring");
    check(ring.droppedFull() == 1, "full drop is counted");

    check(ring.pop(seq, out) && seq == 10 && near(out[0], 1.0f), "pop returns the oldest block first");
    check(ring.pop(seq, out) && seq == 11 && near(out[0], 5.0f), "pop returns the next block");
    check(!ring.pop(seq, out), "ring drains to empty");
    check(ring.push(13, in) && ring.pop(seq, out) && seq == 13 && near(out[0], 6.0f),
          "ring wraps and reuses slots");
}

// Deterministic walk-through of the two-block lag. Dry block n carries the value
// n + 10, so dry output is never confused with silence. Output N is block N-2:
// wet if available, otherwise dry N-2.
void testAlignerDeterministic() {
    constexpr std::size_t kFrames = 2;
    SpscBlockRing dryToWorker(kFrames, 16);
    SpscBlockRing wetFromWorker(kFrames, 16);
    BlockAligner aligner(kFrames);
    float out[kFrames] = {};
    auto feed = [&](std::uint64_t n) {
        float d[kFrames] = {static_cast<float>(n) + 10.0f, static_cast<float>(n) + 10.0f};
        aligner.process(n, d, dryToWorker, wetFromWorker, out);
    };
    auto pushWet = [&](std::uint64_t n, float v) {
        float w[kFrames] = {v, v};
        return wetFromWorker.push(n, w);
    };

    feed(0);
    check(near(out[0], 0.0f), "block 0 outputs startup silence");
    feed(1);
    check(near(out[0], 0.0f), "block 1 outputs startup silence");

    feed(2);
    check(near(out[0], 10.0f), "block 2 falls back to dry 0 when no wet 0 is ready");
    check(aligner.counters().dryFallback == 1, "that fallback is counted");

    // Wet 0 arrives after block 2 was already output. It is stale by block 3.
    check(pushWet(0, 0.5f), "stage wet 0");
    feed(3);
    check(near(out[0], 11.0f), "block 3 falls back to dry 1 (wet 0 is stale and dropped)");

    // Wet 1 is stale by block 4, and wet 2 is ready for block 4.
    check(pushWet(1, 1.5f), "stage wet 1");
    check(pushWet(2, 2.5f), "stage wet 2");
    feed(4);
    check(near(out[0], 2.5f), "block 4 outputs wet 2, after dropping stale wet 1");
    check(aligner.counters().staleWetDropped == 2, "stale wet 0 and 1 are counted as dropped");

    // Wet 4 arrives early, while block 5 is being output. It is for a newer block,
    // so it is held. Block 5 falls back to dry 3.
    check(pushWet(4, 4.5f), "stage wet 4 early");
    feed(5);
    check(near(out[0], 13.0f), "wet 4 is held, so block 5 falls back to dry 3");
    check(aligner.counters().wetDeferred == 1, "the held wet is counted as deferred");

    // Block 6 wants wet 4, which was held, so it is used now.
    feed(6);
    check(near(out[0], 4.5f), "block 6 uses the held wet 4");
}

// The worker thread processes every dry block in order, as the renderer requires.
// It returns wet for the block one step behind (lag 1 inside the worker), which
// gives the total lag of kLag. Every sample is tagged so the value identifies the
// block: dry(s) = s, wet(s) = s + 0.5. The worker sometimes runs slow so the ring
// fills and drops blocks, which the worker must handle as a gap (reset).
void testThreadedAlignment() {
    constexpr std::size_t kFrames = 64;
    constexpr std::uint64_t kBlocks = 20000;
    SpscBlockRing dryToWorker(kFrames, 64);
    SpscBlockRing wetFromWorker(kFrames, 64);
    BlockAligner aligner(kFrames);
    std::atomic<bool> inputDone{false};
    std::atomic<std::uint64_t> gaps{0};

    std::thread worker([&] {
        float buf[kFrames];
        float wet[kFrames];
        std::uint64_t s = 0;
        bool have = false;
        std::uint64_t last = 0;
        std::uint64_t popped = 0;
        for (;;) {
            if (dryToWorker.pop(s, buf)) {
                ++popped;
                if (popped % 97 == 0) {
                    // Slow worker: lets the ring fill, so blocks get dropped.
                    for (int i = 0; i < 200; ++i) {
                        std::this_thread::yield();
                    }
                }
                if (have && s != last + 1) {
                    // Gap: the renderer would reset here. Nothing is pushed for the gap.
                    gaps.fetch_add(1, std::memory_order_relaxed);
                    have = false;
                }
                if (have) {
                    for (std::size_t i = 0; i < kFrames; ++i) {
                        wet[i] = static_cast<float>(last) + 0.5f;
                    }
                    // A full wet ring drops the block, as in production. The aligner then
                    // falls back to dry. Blocking here would deadlock once the main thread stops.
                    wetFromWorker.push(last, wet);
                }
                last = s;
                have = true;
            } else if (inputDone.load(std::memory_order_acquire)) {
                break;
            } else {
                std::this_thread::yield();
            }
        }
    });

    std::uint64_t badSamples = 0;
    float dry[kFrames];
    float out[kFrames];
    for (std::uint64_t n = 0; n < kBlocks; ++n) {
        for (std::size_t i = 0; i < kFrames; ++i) {
            dry[i] = static_cast<float>(n);
        }
        aligner.process(n, dry, dryToWorker, wetFromWorker, out);
        if (n < BlockAligner::kLag) {
            continue;
        }
        const float base = static_cast<float>(n - BlockAligner::kLag);
        for (std::size_t i = 0; i < kFrames; ++i) {
            if (!near(out[i], base + 0.5f) && !near(out[i], base)) {
                ++badSamples;
                break;
            }
        }
    }
    inputDone.store(true, std::memory_order_release);
    worker.join();

    const auto &c = aligner.counters();
    std::printf("threaded: wetUsed=%llu dryFallback=%llu staleWet=%llu wetDeferred=%llu ringFullDrops=%llu gaps=%llu badSamples=%llu\n",
                static_cast<unsigned long long>(c.wetUsed),
                static_cast<unsigned long long>(c.dryFallback),
                static_cast<unsigned long long>(c.staleWetDropped),
                static_cast<unsigned long long>(c.wetDeferred),
                static_cast<unsigned long long>(dryToWorker.droppedFull()),
                static_cast<unsigned long long>(gaps.load()),
                static_cast<unsigned long long>(badSamples));
    check(badSamples == 0, "every output sample is exactly dry(N-2) or wet(N-2)");
    check(c.wetUsed + c.dryFallback + c.startupSilence == kBlocks, "every block is accounted for once");
    // How often the wet path or the fallback is used depends on scheduling, so it is
    // reported, not asserted. Deterministic tests cover both paths exactly.
    std::printf("threaded coverage (informational): wet=%llu fallback=%llu\n",
                static_cast<unsigned long long>(c.wetUsed),
                static_cast<unsigned long long>(c.dryFallback));
}

} // namespace

int main() {
    testRingOrderAndFull();
    testAlignerDeterministic();
    testThreadedAlignment();
    std::printf("PCM bridge checks=%d failures=%d\n", checks, failures);
    std::printf("%s\n", failures == 0 ? "ALL PASS" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
