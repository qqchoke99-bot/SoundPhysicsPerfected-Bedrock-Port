// Host-only fake of the FMOD C calls used by the DSP probe. It keeps a single
// master chain and runs the DSP read callback in FAKE_Mix. It checks the probe's
// lifecycle and FMOD call order on the host. It does NOT prove FMOD's ABI.
// Built as a shared object by the lifecycle test.
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

struct FakeDsp {
    unsigned char desc[512]; // copy of the description the probe passed
    int released;
};

FakeDsp *g_chain[8];
int g_chainCount = 0;
int g_failCreate = 0;
int g_locks = 0;
int g_unlocks = 0;
int g_createCallbacks = 0;
int g_releaseCallbacks = 0;
int g_group = 0; // opaque master group handle
int g_system = 0; // opaque system handle

// Offsets as the probe defines them (see FmodDspProbe.cpp).
constexpr std::size_t kOffCreate = 48, kOffRelease = 56, kOffReset = 64, kOffRead = 72;
using CreateCb = int (*)(void *);
using ReadCb = int (*)(void *, float *, float *, unsigned int, int, int *);

template <typename T> T cb(const unsigned char *desc, std::size_t off) {
    T out;
    std::memcpy(&out, desc + off, sizeof out);
    return out;
}

} // namespace

extern "C" {

int FMOD_System_GetVersion(void *, unsigned int *version, unsigned int *build) {
    if (version)
        *version = 0x00020217u;
    if (build)
        *build = 0;
    return 0;
}

int FMOD_System_LockDSP(void *) {
    ++g_locks;
    return 0;
}

int FMOD_System_UnlockDSP(void *) {
    ++g_unlocks;
    return 0;
}

int FMOD_System_CreateDSP(void *, const unsigned char *desc, void **outDsp) {
    if (g_failCreate)
        return 31; // arbitrary non-zero FMOD_RESULT
    auto *dsp = new FakeDsp{};
    std::memcpy(dsp->desc, desc, sizeof dsp->desc);
    if (auto create = cb<CreateCb>(dsp->desc, kOffCreate))
        if (create(nullptr) == 0)
            ++g_createCallbacks;
    *outDsp = dsp;
    return 0;
}

int FMOD_System_GetMasterChannelGroup(void *, void **outGroup) {
    *outGroup = &g_group;
    return 0;
}

int FMOD_ChannelGroup_GetNumDSPs(void *, int *count) {
    *count = g_chainCount;
    return 0;
}

int FMOD_ChannelGroup_GetDSP(void *, int index, void **outDsp) {
    if (index < 0 || index >= g_chainCount)
        return 22;
    *outDsp = g_chain[index];
    return 0;
}

int FMOD_ChannelGroup_AddDSP(void *, int index, void *dspHandle) {
    if (g_chainCount >= 8 || index < 0 || index > g_chainCount)
        return 22;
    auto *dsp = static_cast<FakeDsp *>(dspHandle);
    for (int i = g_chainCount; i > index; --i)
        g_chain[i] = g_chain[i - 1];
    g_chain[index] = dsp;
    ++g_chainCount;
    return 0;
}

int FMOD_ChannelGroup_RemoveDSP(void *, void *dspHandle) {
    for (int i = 0; i < g_chainCount; ++i) {
        if (g_chain[i] == dspHandle) {
            for (int j = i; j + 1 < g_chainCount; ++j)
                g_chain[j] = g_chain[j + 1];
            --g_chainCount;
            return 0;
        }
    }
    return 22;
}

int FMOD_DSP_Release(void *dspHandle) {
    auto *dsp = static_cast<FakeDsp *>(dspHandle);
    if (auto release = cb<CreateCb>(dsp->desc, kOffRelease)) {
        if (release(nullptr) == 0)
            ++g_releaseCallbacks;
    }
    delete dsp;
    return 0;
}

// Test controls.
void FAKE_SetFailCreate(int value) { g_failCreate = value; }
int FAKE_ChainCount() { return g_chainCount; }
int FAKE_Locks() { return g_locks; }
int FAKE_Unlocks() { return g_unlocks; }
int FAKE_CreateCallbacks() { return g_createCallbacks; }
int FAKE_ReleaseCallbacks() { return g_releaseCallbacks; }
void *FAKE_SystemHandle() { return &g_system; }

// Runs the chain once over `in`, as FMOD's mixer would. Returns the output
// channel count of the last DSP, or -1 on error.
int FAKE_Mix(float *in, float *out, unsigned int length, int channels) {
    float *src = in;
    float *dst = out;
    int ch = channels;
    for (int i = 0; i < g_chainCount; ++i) {
        auto read = cb<ReadCb>(g_chain[i]->desc, kOffRead);
        if (read == nullptr)
            return -1;
        int outCh = 0;
        if (read(nullptr, src, dst, length, ch, &outCh) != 0)
            return -1;
        ch = outCh;
        src = dst;
    }
    if (g_chainCount == 0 && out != in)
        std::memcpy(out, in, static_cast<std::size_t>(length) * channels * sizeof(float));
    return ch;
}

} // extern "C"
