// Host test for the channel wet path glue (runtime/ChannelWetPath). It runs the
// real FMOD DSP probe against FmodDspFakeFmod.so and the real OpenAL worker on
// the null backend. Run with ALSOFT_DRIVERS=null and the fake library path.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <dlfcn.h>
#include <thread>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "runtime/ChannelWetPath.h"
#include "runtime/FmodDspProbe.h"
#include "runtime/FmodTap.h"

namespace {
void *g_fakeLibrary = nullptr;
}

namespace spp_bedrock {
void *FmodTap::libraryHandle() noexcept { return g_fakeLibrary; }
} // namespace spp_bedrock

namespace fp = spp_bedrock::fmod_dsp_probe;
namespace wp = spp_bedrock::wetpath;

static int g_failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

namespace {
constexpr unsigned int kFrames = 512;
using MixChannelFn = int (*)(void *, float *, float *, unsigned int, int);

double rms(const std::vector<float> &v, std::size_t from) {
    double sum = 0.0;
    std::size_t n = 0;
    for (std::size_t i = from; i < v.size(); ++i, ++n)
        sum += static_cast<double>(v[i]) * static_cast<double>(v[i]);
    return n == 0 ? 0.0 : std::sqrt(sum / static_cast<double>(n));
}
} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::printf("usage: %s /path/to/FmodDspFakeFmod.so\n", argv[0]);
        return 2;
    }
    g_fakeLibrary = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (g_fakeLibrary == nullptr) {
        std::printf("dlopen failed: %s\n", dlerror());
        return 2;
    }
    const auto mixChannel = reinterpret_cast<MixChannelFn>(dlsym(g_fakeLibrary, "FAKE_MixChannel"));
    const auto systemHandle = reinterpret_cast<void *(*)()>(dlsym(g_fakeLibrary, "FAKE_SystemHandle"));
    CHECK(mixChannel != nullptr && systemHandle != nullptr);
    if (g_failures != 0)
        return 1;

    fp::noteSystem(systemHandle());
    fp::setChannelTapEnabled(true);

    // Before the wet path starts, a channel is a plain pass-through.
    const void *const chPre = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x6000));
    CHECK(fp::attachChannel(const_cast<void *>(chPre)) >= 0);
    std::vector<float> in(kFrames * 2), out(kFrames * 2, 0.0f);
    for (std::size_t i = 0; i < in.size(); ++i)
        in[i] = 0.4f * std::sin(0.03f * static_cast<float>(i));
    CHECK(mixChannel(const_cast<void *>(chPre), in.data(), out.data(), kFrames, 2) == 0);
    CHECK(std::memcmp(in.data(), out.data(), in.size() * sizeof(float)) == 0);
    fp::detachChannel(const_cast<void *>(chPre), false);

    // Start: worker and hooks. A second start is a no-op.
    CHECK(wp::start(48000));
    CHECK(wp::running());
    CHECK(wp::start(48000));

    // A channel attached after start is routed through the bridge and worker.
    const void *const chWet = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x6010));
    const int slot = fp::attachChannel(const_cast<void *>(chWet));
    CHECK(slot >= 0);
    CHECK(fp::slotOfChannel(const_cast<void *>(chWet)) == slot);

    // Warm-up covers the bridge's startup silence and the worker's first renders.
    // After that, the output is the aligned wet block or the dry fallback, so it is not silent.
    std::vector<float> block(kFrames * 2), wetOut(kFrames * 2, 0.0f);
    std::vector<float> tail;
    for (int b = 0; b < 80; ++b) {
        for (std::size_t i = 0; i < block.size(); ++i)
            block[i] = 0.4f * std::sin(0.03f * static_cast<float>(b * 1024 + static_cast<int>(i)));
        CHECK(mixChannel(const_cast<void *>(chWet), block.data(), wetOut.data(), kFrames, 2) == 0);
        if (b >= 20)
            tail.insert(tail.end(), wetOut.begin(), wetOut.end());
        // Pace the feed like the game's audio thread (~10 ms per block), so the
        // worker thread gets time to render between blocks.
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(rms(tail, 0) > 0.05);
    const std::string status = wp::statusLine();
    CHECK(status.find("running=1") != std::string::npos);
    unsigned long long ticks = 0;
    CHECK(std::sscanf(status.c_str(), "FMOD wet path: running=%*d ticks=%llu", &ticks) == 1);
    CHECK(ticks > 20); // the worker thread really ran during the feed
    // While running, the adapter reports EFX capabilities (null backend has EFX).
    CHECK(status.find("eaxReverb=1 echo=1 filters=1") != std::string::npos);

    // Per-frame source EFX: a channel with a slot is applied, an unknown one is skipped.
    const void *const chUnknown = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x9999));
    wp::applyFrame(std::nullopt, {{const_cast<void *>(chWet), 0.5f}, {const_cast<void *>(chUnknown), 1.0f}});
    spp::acoustics::EaxReverbParameters reverb{};
    reverb.gain = 0.3f;
    reverb.reflectionsGain = 0.5f;
    reverb.lateReverbGain = 1.0f;
    reverb.sendFilterGain = 1.0f;
    reverb.sendFilterGainHF = 1.0f;
    const auto framesOf = [](const std::string &line) {
        unsigned long long value = 0;
        const char *at = std::strstr(line.c_str(), " frames=");
        if (at == nullptr || std::sscanf(at, " frames=%llu", &value) != 1)
            return ~0ULL;
        return value;
    };
    const unsigned long long framesBefore = framesOf(wp::statusLine());
    wp::applyFrame(reverb, {{const_cast<void *>(chWet), 1.0f}});
    const std::string afterReverb = wp::statusLine();
    CHECK(framesOf(afterReverb) == framesBefore + 1);
    CHECK(afterReverb.find(" withReverb=") != std::string::npos);
    // Out-of-range and NaN muffle values are clamped, not passed to OpenAL.
    wp::applyFrame(std::nullopt, {{const_cast<void *>(chWet), 7.0f}});
    wp::applyFrame(std::nullopt, {{const_cast<void *>(chWet), std::nanf("")}});
    CHECK(mixChannel(const_cast<void *>(chWet), block.data(), wetOut.data(), kFrames, 2) == 0);

    // Detach releases the slot and the bridge. The channel is gone from the mixer.
    fp::detachChannel(const_cast<void *>(chWet), false);
    CHECK(fp::slotOfChannel(const_cast<void *>(chWet)) == -1);

    // Stop: hooks come off, so a channel attached afterwards is a pass-through again.
    wp::stop();
    CHECK(!wp::running());
    const void *const chAfter = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x6020));
    CHECK(fp::attachChannel(const_cast<void *>(chAfter)) >= 0);
    std::vector<float> afterIn(kFrames * 2), afterOut(kFrames * 2, 0.0f);
    for (std::size_t i = 0; i < afterIn.size(); ++i)
        afterIn[i] = 0.2f * std::cos(0.05f * static_cast<float>(i));
    CHECK(mixChannel(const_cast<void *>(chAfter), afterIn.data(), afterOut.data(), kFrames, 2) == 0);
    CHECK(std::memcmp(afterIn.data(), afterOut.data(), afterIn.size() * sizeof(float)) == 0);
    fp::detachChannel(const_cast<void *>(chAfter), false);
    wp::applyFrame(std::nullopt, {{const_cast<void *>(chAfter), 1.0f}}); // no-op when stopped

    // Restart after stop works, and stop is idempotent.
    CHECK(wp::start(48000));
    CHECK(wp::running());
    wp::stop();
    wp::stop();
    CHECK(!wp::running());

    if (g_failures != 0) {
        std::printf("ChannelWetPathTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ChannelWetPathTest: all checks passed\n%s\n", wp::statusLine().c_str());
    return 0;
}
