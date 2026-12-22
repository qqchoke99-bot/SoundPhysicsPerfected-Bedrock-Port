// Host lifecycle test for the FMOD DSP probe, run against FmodDspFakeFmod.so.
// Checks attach, mixer pass-through, detach, re-attach, and the failure path.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

#include "runtime/FmodDspProbe.h"
#include "runtime/FmodTap.h"

namespace {
void *g_fakeLibrary = nullptr;
}

namespace spp_bedrock {
void *FmodTap::libraryHandle() noexcept { return g_fakeLibrary; }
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

struct FakeControls {
    void (*setFailCreate)(int);
    int (*chainCount)();
    int (*locks)();
    int (*unlocks)();
    int (*createCallbacks)();
    int (*releaseCallbacks)();
    void *(*systemHandle)();
    int (*mix)(float *, float *, unsigned int, int);
    void (*setFailChannelAdd)(int);
    int (*channelChainCount)();
    int (*channelAdds)();
    int (*channelRemoves)();
    int (*mixChannel)(void *, float *, float *, unsigned int, int);
};

static FakeControls loadFake(void *lib) {
    FakeControls f{};
    f.setFailCreate = reinterpret_cast<void (*)(int)>(dlsym(lib, "FAKE_SetFailCreate"));
    f.chainCount = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_ChainCount"));
    f.locks = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_Locks"));
    f.unlocks = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_Unlocks"));
    f.createCallbacks = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_CreateCallbacks"));
    f.releaseCallbacks = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_ReleaseCallbacks"));
    f.systemHandle = reinterpret_cast<void *(*)()>(dlsym(lib, "FAKE_SystemHandle"));
    f.mix = reinterpret_cast<int (*)(float *, float *, unsigned int, int)>(dlsym(lib, "FAKE_Mix"));
    f.setFailChannelAdd = reinterpret_cast<void (*)(int)>(dlsym(lib, "FAKE_SetFailChannelAdd"));
    f.channelChainCount = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_ChannelChainCount"));
    f.channelAdds = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_ChannelAdds"));
    f.channelRemoves = reinterpret_cast<int (*)()>(dlsym(lib, "FAKE_ChannelRemoves"));
    f.mixChannel = reinterpret_cast<int (*)(void *, float *, float *, unsigned int, int)>(
        dlsym(lib, "FAKE_MixChannel"));
    return f;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        std::printf("usage: %s <path to FmodDspFakeFmod.so>\n", argv[0]);
        return 2;
    }
    g_fakeLibrary = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (g_fakeLibrary == nullptr) {
        std::printf("dlopen failed: %s\n", dlerror());
        return 2;
    }
    const FakeControls fake = loadFake(g_fakeLibrary);
    CHECK(fake.mix && fake.chainCount && fake.systemHandle && fake.setFailCreate);
    if (g_failures != 0)
        return 1;

    // 1. Attach on first tick after a system is seen.
    fp::noteSystem(fake.systemHandle());
    CHECK(fp::tick());
    fp::Stats s = fp::snapshot();
    CHECK(s.state == fp::State::Attached);
    CHECK(fake.chainCount() == 1);
    CHECK(fake.createCallbacks() == 1);
    CHECK(s.membershipBefore == 0 && s.membershipAfter == 1);
    CHECK(s.createRc == 0 && s.addRc == 0 && s.groupRc == 0);
    CHECK(fake.locks() == fake.unlocks());
    CHECK(!fp::tick()); // attached: no second attach

    // 2. The mixer path passes game audio through unchanged and counts it.
    const unsigned int frames = 480;
    std::vector<float> in(frames * 2), out(frames * 2, 0.0f);
    for (std::size_t i = 0; i < in.size(); ++i)
        in[i] = 0.3f * std::sin(0.02f * static_cast<float>(i));
    CHECK(fake.mix(in.data(), out.data(), frames, 2) == 2);
    CHECK(std::memcmp(in.data(), out.data(), in.size() * sizeof(float)) == 0);
    s = fp::snapshot();
    CHECK(s.readCalls == 1 && s.nonSilentReads == 1 && s.badReads == 0);
    CHECK(s.lastLength == frames && s.lastInChannels == 2 && s.lastOutChannels == 2);

    // 3. Shutdown removes and releases; the chain is empty and no tick re-attaches.
    fp::shutdown();
    s = fp::snapshot();
    CHECK(s.state == fp::State::Disabled);
    CHECK(fake.chainCount() == 0);
    CHECK(fake.releaseCallbacks() == 1);
    CHECK(fake.locks() == fake.unlocks());
    CHECK(!fp::tick());
    CHECK(fake.chainCount() == 0);

    // 4. Resume re-attaches once, not twice.
    fp::resume();
    CHECK(fp::tick());
    CHECK(fake.chainCount() == 1);
    CHECK(fp::snapshot().state == fp::State::Attached);
    fp::shutdown();
    CHECK(fake.chainCount() == 0);

    // 5. A failed create is reported, leaves nothing in the chain, and is not retried.
    fake.setFailCreate(1);
    fp::resume();
    CHECK(fp::tick());
    s = fp::snapshot();
    CHECK(s.state == fp::State::Failed);
    CHECK(s.createRc == 31);
    CHECK(fake.chainCount() == 0);
    CHECK(!fp::tick());
    fake.setFailCreate(0);

    // 6. Per-channel DSPs. Off by default; on, each channel gets one pooled DSP.
    fp::shutdown(); // leaves the master chain empty and the channel tap off
    CHECK(fake.chainCount() == 0);
    CHECK(fp::attachChannel(reinterpret_cast<void *>(0x1000)) == -1); // disabled
    CHECK(fp::channelSnapshot().attached == 0);

    // Channel attach needs only the FMOD system and the channel API, not the master chain.
    fp::setChannelTapEnabled(true);

    void *const ch1 = reinterpret_cast<void *>(0x1000);
    void *const ch2 = reinterpret_cast<void *>(0x1010);
    const int slot1 = fp::attachChannel(ch1);
    CHECK(slot1 >= 0);
    fp::ChannelStats cs = fp::channelSnapshot();
    CHECK(cs.poolReady && !cs.poolFailed);
    CHECK(cs.createCallbacks == fp::kChannelSlots); // every pooled DSP was created once
    CHECK(cs.inUse == 1 && cs.attached == 1);
    CHECK(fake.channelChainCount() == 1 && fake.channelAdds() == 1);

    // Same channel again: same slot, no second DSP on the channel.
    CHECK(fp::attachChannel(ch1) == slot1);
    CHECK(fake.channelChainCount() == 1);
    CHECK(fp::channelSnapshot().alreadyBound == 1);

    const int slot2 = fp::attachChannel(ch2);
    CHECK(slot2 >= 0 && slot2 != slot1);

    // Routing: the DSP finds its slot through plugindata, and audio passes through.
    std::vector<float> chIn(frames * 2), chOut(frames * 2, 0.0f);
    for (std::size_t i = 0; i < chIn.size(); ++i)
        chIn[i] = 0.2f * std::sin(0.03f * static_cast<float>(i));
    CHECK(fake.mixChannel(ch1, chIn.data(), chOut.data(), frames, 2) == 0);
    CHECK(std::memcmp(chIn.data(), chOut.data(), chIn.size() * sizeof(float)) == 0);
    cs = fp::channelSnapshot();
    CHECK(cs.reads == 1 && cs.nonSilentReads == 1 && cs.unroutedReads == 0 && cs.badReads == 0);

    // Detach frees the slot; the next channel reuses it.
    fp::detachChannel(ch1, true);
    cs = fp::channelSnapshot();
    CHECK(cs.detached == 1 && cs.inUse == 1);
    CHECK(fake.channelChainCount() == 1 && fake.channelRemoves() == 1);
    CHECK(fp::attachChannel(reinterpret_cast<void *>(0x1020)) == slot1);

    // A failed channel add frees the slot and is counted; nothing is left bound.
    fake.setFailChannelAdd(1);
    CHECK(fp::attachChannel(reinterpret_cast<void *>(0x1030)) == -1);
    fake.setFailChannelAdd(0);
    cs = fp::channelSnapshot();
    CHECK(cs.attachFailed == 1 && cs.inUse == 2);

    // Exhaust the pool: 2 bound, fill the rest, then one more is refused and counted.
    int filled = 0;
    for (int i = 0; i < static_cast<int>(fp::kChannelSlots); ++i) {
        const void *const ch = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x2000 + i * 16));
        if (fp::attachChannel(const_cast<void *>(ch)) >= 0)
            ++filled;
    }
    CHECK(filled == static_cast<int>(fp::kChannelSlots) - 2);
    CHECK(fp::channelSnapshot().inUse == fp::kChannelSlots);
    const std::uint64_t noSlotBefore = fp::channelSnapshot().noSlot;
    CHECK(fp::attachChannel(reinterpret_cast<void *>(0x9000)) == -1);
    CHECK(fp::channelSnapshot().noSlot == noSlotBefore + 1);

    // Shutdown turns the channel tap off, so no new attaches happen.
    fp::shutdown();
    CHECK(fp::channelSnapshot().enabled == false);
    CHECK(fp::attachChannel(reinterpret_cast<void *>(0x9010)) == -1);

    if (g_failures != 0) {
        std::printf("FmodDspProbeLifecycleTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("FmodDspProbeLifecycleTest: all checks passed\n%s\n%s\n", fp::statusLine().c_str(),
                fp::channelStatusLine().c_str());
    return 0;
}
