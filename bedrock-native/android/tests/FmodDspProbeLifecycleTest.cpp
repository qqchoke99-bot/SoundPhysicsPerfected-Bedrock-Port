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

    if (g_failures != 0) {
        std::printf("FmodDspProbeLifecycleTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("FmodDspProbeLifecycleTest: all checks passed\n%s\n", fp::statusLine().c_str());
    return 0;
}
