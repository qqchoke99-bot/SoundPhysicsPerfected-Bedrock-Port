// Host test for the FMOD DSP pass-through probe. It runs the mixer callback
// directly on synthetic buffers. The attach path needs libfmod, so it is only
// checked for the no-library case.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "runtime/FmodDspProbe.h"
#include "runtime/FmodTap.h"

// FmodTap.cpp needs the game hook library, which is not on the host. The probe
// only calls this accessor, so a host stub is enough here.
namespace spp_bedrock {
void *FmodTap::libraryHandle() noexcept { return nullptr; }
} // namespace spp_bedrock

namespace fp = spp_bedrock::fmod_dsp_probe;

static int g_failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

static void testPassthroughCopiesExactly() {
    fp::detail::resetCountersForTest();
    constexpr unsigned int frames = 480;
    constexpr int channels = 2;
    std::vector<float> in(frames * channels);
    std::vector<float> out(frames * channels, -7.0f);
    for (std::size_t i = 0; i < in.size(); ++i)
        in[i] = std::sin(0.01f * static_cast<float>(i)) * 0.5f;

    int outChannels = 0;
    const int rc = fp::detail::mixerRead(nullptr, in.data(), out.data(), frames, channels, &outChannels);
    CHECK(rc == 0);
    CHECK(outChannels == channels);
    CHECK(std::memcmp(in.data(), out.data(), in.size() * sizeof(float)) == 0);

    const fp::Stats s = fp::snapshot();
    CHECK(s.readCalls == 1);
    CHECK(s.nonSilentReads == 1);
    CHECK(s.badReads == 0);
    CHECK(s.lastLength == frames);
    CHECK(s.lastInChannels == channels);
    CHECK(s.lastOutChannels == channels);
    CHECK(s.peak > 0.49f && s.peak <= 0.5f + 1e-6f);
}

static void testSilenceIsNotCountedAsGame() {
    fp::detail::resetCountersForTest();
    std::vector<float> in(256, 0.0f);
    std::vector<float> out(256, 1.0f);
    int outChannels = 0;
    CHECK(fp::detail::mixerRead(nullptr, in.data(), out.data(), 256, 1, &outChannels) == 0);
    const fp::Stats s = fp::snapshot();
    CHECK(s.readCalls == 1);
    CHECK(s.nonSilentReads == 0);
    CHECK(s.peak == 0.0f);
    CHECK(out[0] == 0.0f && out[255] == 0.0f);
}

static void testBadArgumentsAreZeroedAndCounted() {
    fp::detail::resetCountersForTest();
    std::vector<float> out(64, 3.0f);
    int outChannels = 0;

    // Null input: output must be zeroed, not left with stale samples.
    CHECK(fp::detail::mixerRead(nullptr, nullptr, out.data(), 64, 1, &outChannels) == 0);
    CHECK(out[0] == 0.0f);

    // Too many channels.
    // FMOD sizes the output buffer as length * inChannels, so size it that way.
    std::vector<float> in(8 * 16, 0.25f);
    std::vector<float> wide(8 * 16, 3.0f);
    CHECK(fp::detail::mixerRead(nullptr, in.data(), wide.data(), 8, 16, &outChannels) == 0);
    CHECK(wide[0] == 0.0f && wide.back() == 0.0f);

    // Frame count over the bound.
    CHECK(fp::detail::mixerRead(nullptr, in.data(), wide.data(), 1u << 20, 1, &outChannels) == 0);

    const fp::Stats s = fp::snapshot();
    CHECK(s.readCalls == 3);
    CHECK(s.badReads == 3);
    CHECK(s.nonSilentReads == 0);
}

static void testNoSystemMeansNoAttach() {
    fp::noteSystem(nullptr);
    CHECK(!fp::tick());
    CHECK(fp::snapshot().state == fp::State::Idle);
    // Disable before any attach: later ticks must not attach until resume().
    fp::shutdown();
    CHECK(fp::snapshot().state == fp::State::Disabled);
    int dummy = 0;
    fp::noteSystem(&dummy);
    CHECK(!fp::tick());
    CHECK(fp::snapshot().state == fp::State::Disabled);
    fp::resume();
    CHECK(fp::snapshot().state == fp::State::Idle);
    fp::noteSystem(nullptr);
}

static void testFailedAttachIsNotRetried() {
    // The host has no libfmod, so the first attempt must fail and stop there.
    int dummy = 0;
    fp::noteSystem(&dummy);
    CHECK(fp::tick());
    CHECK(fp::snapshot().state == fp::State::Failed);
    CHECK(!fp::tick());
    CHECK(fp::snapshot().state == fp::State::Failed);

    const std::string line = fp::statusLine();
    CHECK(line.find("state=failed") != std::string::npos);
    CHECK(line.find("system=1") != std::string::npos);
    CHECK(line.find("reads=") != std::string::npos);
}


// A processor that records how it was called and writes a marker to the output.
struct Recorder {
    int calls = 0;
    bool lastGated = false;
    unsigned int lastLength = 0;
    int lastChannels = 0;
};

static void recordingRun(void *context, const float *in, float *out, unsigned int length, int channels,
                         bool gated) noexcept {
    auto *r = static_cast<Recorder *>(context);
    ++r->calls;
    r->lastGated = gated;
    r->lastLength = length;
    r->lastChannels = channels;
    const std::size_t n = static_cast<std::size_t>(length) * static_cast<std::size_t>(channels);
    for (std::size_t i = 0; i < n; ++i)
        out[i] = in[i] * 2.0f;
}

static void testProcessorDispatchAndUiGate() {
    fp::detail::resetCountersForTest();
    Recorder rec;
    const fp::BlockProcessor processor{&recordingRun, &rec};
    fp::setBlockProcessor(&processor);

    std::vector<float> in(64 * 2, 0.25f), out(64 * 2, 0.0f);
    int outChannels = 0;
    CHECK(fp::detail::mixerRead(nullptr, in.data(), out.data(), 64, 2, &outChannels) == 0);
    CHECK(rec.calls == 1);
    CHECK(rec.lastLength == 64 && rec.lastChannels == 2);
    CHECK(!rec.lastGated);
    CHECK(out[0] == 0.5f && out[127] == 0.5f); // processor output, not a copy
    CHECK(outChannels == 2);

    // A UI sound just played: the next block is reported as gated.
    fp::noteUiSound();
    CHECK(fp::detail::mixerRead(nullptr, in.data(), out.data(), 64, 2, &outChannels) == 0);
    CHECK(rec.calls == 2);
    CHECK(rec.lastGated);

    const fp::Stats s = fp::snapshot();
    CHECK(s.processedReads == 2);
    CHECK(s.gatedReads == 1);

    // Clearing the processor restores pass-through.
    fp::setBlockProcessor(nullptr);
    CHECK(fp::detail::mixerRead(nullptr, in.data(), out.data(), 64, 2, &outChannels) == 0);
    CHECK(rec.calls == 2);
    CHECK(out[0] == 0.25f && out[127] == 0.25f);
    fp::detail::resetCountersForTest();
}

int main() {
    testPassthroughCopiesExactly();
    testSilenceIsNotCountedAsGame();
    testBadArgumentsAreZeroedAndCounted();
    testNoSystemMeansNoAttach();
    testFailedAttachIsNotRetried();
    testProcessorDispatchAndUiGate();
    if (g_failures != 0) {
        std::printf("FmodDspProbeTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("FmodDspProbeTest: all checks passed\n");
    return 0;
}
