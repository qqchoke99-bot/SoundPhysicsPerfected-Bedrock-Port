// Host test for ChannelBridgeSet. A simulated worker stands in for OpenAL.
// Pure C++: no FMOD, no OpenAL.
#include <cmath>
#include <cstdio>
#include <vector>

#include "audio/ChannelBridge.hpp"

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
constexpr std::size_t kN = ChannelBridgeSet::kBlockFrames;

// Distinct constant level per block, so the test can tell which block came out.
float level(int n) { return 0.01f * static_cast<float>(n + 1); }

// Mono input block for step n, interleaved over `channels`.
void makeInput(std::vector<float> &buf, int n, int channels) {
    buf.assign(kN * channels, 0.0f);
    for (std::size_t f = 0; f < kN; ++f)
        for (int c = 0; c < channels; ++c)
            buf[f * channels + c] = level(n);
}

// Worker: drains the dry ring and, unless `drop` says so, returns 0.5x wet tagged
// with the same sequence. The aligner consumes it kLag steps later.
void workerStep(ChannelBridgeSet &set, std::size_t slot, bool drop) {
    std::uint64_t seq = 0;
    std::vector<float> block(kN);
    while (set.dryRing(slot).pop(seq, block.data())) {
        if (drop)
            continue;
        for (auto &v : block)
            v *= 0.5f;
        set.wetRing(slot).push(seq, block.data());
    }
}

// Checks every sample of `out` equals `expected`.
bool allEqual(const std::vector<float> &out, int channels, float expected) {
    for (std::size_t f = 0; f < kN; ++f)
        for (int c = 0; c < channels; ++c)
            if (std::fabs(out[f * channels + c] - expected) > 1e-6f)
                return false;
    return true;
}

} // namespace

int main() {
    ChannelBridgeSet set;
    const std::size_t slot = 3;
    std::vector<float> in, out;

    // 1. Inactive slot: pass-through, bit-exact, not aligned.
    makeInput(in, 0, 1);
    out.assign(kN, 0.0f);
    CHECK(!set.process(slot, in.data(), out.data(), kN, 1));
    CHECK(allEqual(out, 1, level(0)));
    CHECK(set.counters().passThrough == 1);

    // 2. Activate. The first kLag blocks are silent, then the wet block of
    //    step n-2 comes out at step n.
    set.activate(slot);
    CHECK(set.active(slot));
    for (int n = 0; n < 2; ++n) {
        makeInput(in, n, 1);
        out.assign(kN, 1.0f);
        CHECK(!set.process(slot, in.data(), out.data(), kN, 1));
        CHECK(allEqual(out, 1, 0.0f));
        workerStep(set, slot, false);
    }
    for (int n = 2; n < 8; ++n) {
        makeInput(in, n, 1);
        out.assign(kN, 0.0f);
        CHECK(set.process(slot, in.data(), out.data(), kN, 1));
        CHECK(allEqual(out, 1, 0.5f * level(n - 2)));
        workerStep(set, slot, false);
    }
    CHECK(set.counters().startupSilence == 2);

    // 3. Worker stops returning wet: the output falls back to dry from kLag blocks
    //    earlier, and the level is the dry level, not silence.
    for (int n = 8; n < 14; ++n) {
        makeInput(in, n, 1);
        out.assign(kN, 0.0f);
        CHECK(set.process(slot, in.data(), out.data(), kN, 1));
        // Wet for n-2 was dropped by the worker, so the fallback is dry(n-2).
        // Blocks 8 and 9 were already in flight before the drop began.
        if (n >= 10)
            CHECK(allEqual(out, 1, level(n - 2)));
        workerStep(set, slot, true);
    }

    // 4. Deactivate: the slot passes through again.
    set.deactivate(slot);
    CHECK(!set.active(slot));
    makeInput(in, 14, 1);
    out.assign(kN, 0.0f);
    CHECK(!set.process(slot, in.data(), out.data(), kN, 1));
    CHECK(allEqual(out, 1, level(14)));

    // 5. Reactivate: the earlier life's blocks are not replayed. The first kLag
    //    blocks are silent again.
    set.activate(slot);
    workerStep(set, slot, false);
    for (int n = 15; n < 17; ++n) {
        makeInput(in, n, 1);
        out.assign(kN, 1.0f);
        CHECK(!set.process(slot, in.data(), out.data(), kN, 1));
        CHECK(allEqual(out, 1, 0.0f));
        workerStep(set, slot, false);
    }
    makeInput(in, 17, 1);
    out.assign(kN, 0.0f);
    CHECK(set.process(slot, in.data(), out.data(), kN, 1));
    CHECK(allEqual(out, 1, 0.5f * level(15)));
    set.deactivate(slot);

    // 6. Stereo input is downmixed for the worker and written to both outputs.
    const std::size_t stereoSlot = 7;
    set.activate(stereoSlot);
    for (int n = 0; n < 4; ++n) {
        in.assign(kN * 2, 0.0f);
        for (std::size_t f = 0; f < kN; ++f) {
            in[f * 2] = 0.2f;     // left
            in[f * 2 + 1] = 0.4f; // right
        }
        out.assign(kN * 2, 0.0f);
        set.process(stereoSlot, in.data(), out.data(), kN, 2);
        workerStep(set, stereoSlot, false);
    }
    // Startup is silent for kLag blocks, so check the aligned value is the 0.5x
    // mono average at the last step, with both channels equal.
    {
        CHECK(out[0] == out[1]);
        CHECK(std::fabs(out[0] - 0.5f * 0.3f) < 1e-6f); // mono average 0.3, halved by the worker
    }
    set.deactivate(stereoSlot);

    // 7. Unsupported shape: wrong length is copied through and counted.
    makeInput(in, 20, 1);
    out.assign(kN, 0.0f);
    CHECK(!set.process(3, in.data(), out.data(), kN - 1, 1));
    CHECK(set.counters().shapeMismatch == 1);

    // 8. Out-of-range slot is refused without touching memory.
    CHECK(!set.process(999, in.data(), out.data(), kN, 1));
    CHECK(!set.active(999));
    CHECK(set.counters().shapeMismatch == 2);

    if (g_failures != 0) {
        std::printf("ChannelBridgeTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ChannelBridgeTest: all checks passed\n");
    return 0;
}
