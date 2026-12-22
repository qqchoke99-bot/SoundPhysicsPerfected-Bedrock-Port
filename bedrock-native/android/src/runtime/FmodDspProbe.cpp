#include "runtime/FmodDspProbe.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>

#include <dlfcn.h>

#include "runtime/FmodTap.h"

namespace spp_bedrock::fmod_dsp_probe {
namespace {

// ---- FMOD C ABI (declared locally; no SDK headers in this repo) ----

using FmodResult = std::int32_t;
using FmodSystem = void;
using FmodDsp = void;
using FmodChannelGroup = void;

// FMOD_PLUGIN_SDK_VERSION as reported by SPZR's header mirror (110). Not verified
// for 26.62. If it is wrong, FMOD rejects the description with a version error
// and the probe reports that code. It does not crash.
constexpr unsigned int kPluginSdkVersion = 110;
constexpr std::size_t kMaxChannels = 8;
constexpr std::size_t kMaxFrames = 8192;
// Upper bound for zeroing an unusable output buffer. Larger than kMaxChannels so
// a surprising channel count still gets silence rather than stale samples.
constexpr std::size_t kMaxZeroChannels = 32;
constexpr float kSilenceThreshold = 1.0e-5f;

using DspCreateCb = FmodResult (*)(void *state);
using DspReleaseCb = FmodResult (*)(void *state);
using DspResetCb = FmodResult (*)(void *state);
using DspReadCb = FmodResult (*)(void *state, float *in, float *out, unsigned int length, int inChannels,
                                 int *outChannels);

// Layout of FMOD_DSP_DESCRIPTION for the fields used here. The struct is padded
// to 512 bytes and zero-filled, so unused callbacks read as null. Offsets from
// SPZR's check: read 72, paramdesc 104, userdata 184, size 216.
struct FmodDspDescription {
    unsigned int pluginsdkversion; // 0
    char name[32];                 // 4
    unsigned int version;          // 36
    int numinputbuffers;           // 40
    int numoutputbuffers;          // 44
    DspCreateCb create;            // 48
    DspReleaseCb release;          // 56
    DspResetCb reset;              // 64
    DspReadCb read;                // 72
    void *process;                 // 80 (unused: read is used)
    void *setposition;             // 88
    int numparameters;             // 96
    void *paramdesc;               // 104
    unsigned char mid[184 - 112];  // 112..183: parameter setters/getters, shouldiprocess
    void *userdata;                // 184
    unsigned char tail[512 - 192]; // 192..511: register/deregister and later fields
};
static_assert(offsetof(FmodDspDescription, read) == 72, "FMOD_DSP_DESCRIPTION.read offset");
static_assert(offsetof(FmodDspDescription, paramdesc) == 104, "FMOD_DSP_DESCRIPTION.paramdesc offset");
static_assert(offsetof(FmodDspDescription, userdata) == 184, "FMOD_DSP_DESCRIPTION.userdata offset");
static_assert(sizeof(FmodDspDescription) == 512, "padded FMOD_DSP_DESCRIPTION size");

using SystemCreateDspFn = FmodResult (*)(FmodSystem *, const FmodDspDescription *, FmodDsp **);
using SystemLockDspFn = FmodResult (*)(FmodSystem *);
using SystemGetMasterFn = FmodResult (*)(FmodSystem *, FmodChannelGroup **);
using SystemGetVersionFn = FmodResult (*)(FmodSystem *, unsigned int *, unsigned int *);
using GroupAddDspFn = FmodResult (*)(FmodChannelGroup *, int, FmodDsp *);
using GroupRemoveDspFn = FmodResult (*)(FmodChannelGroup *, FmodDsp *);
using GroupNumDspsFn = FmodResult (*)(FmodChannelGroup *, int *);
using GroupGetDspFn = FmodResult (*)(FmodChannelGroup *, int, FmodDsp **);
using DspReleaseFn = FmodResult (*)(FmodDsp *);

struct Api {
    SystemCreateDspFn createDsp = nullptr;
    SystemLockDspFn lockDsp = nullptr;
    SystemLockDspFn unlockDsp = nullptr;
    SystemGetMasterFn getMaster = nullptr;
    SystemGetVersionFn getVersion = nullptr;
    GroupAddDspFn addDsp = nullptr;
    GroupRemoveDspFn removeDsp = nullptr;
    GroupNumDspsFn numDsps = nullptr;
    GroupGetDspFn getDsp = nullptr;
    DspReleaseFn releaseDsp = nullptr;

    [[nodiscard]] bool complete() const noexcept {
        return createDsp && lockDsp && unlockDsp && getMaster && getVersion && addDsp && removeDsp && numDsps &&
               getDsp && releaseDsp;
    }
};

// Lifecycle state. Guarded by g_mutex. The mixer callback never takes it.
std::mutex g_mutex;
State g_state = State::Idle;
Api g_api;
FmodSystem *g_attachedSystem = nullptr;
FmodChannelGroup *g_group = nullptr;
FmodDsp *g_dsp = nullptr;
FmodDspDescription g_description{};
std::int32_t g_createRc = -1;
std::int32_t g_groupRc = -1;
std::int32_t g_addRc = -1;
std::int32_t g_membershipBefore = -1;
std::int32_t g_membershipAfter = -1;
std::uint32_t g_fmodVersion = 0;

// Written by the game thread (noteSystem) and read by the watcher thread (tick).
std::atomic<FmodSystem *> g_system{nullptr};

// Written by FMOD's threads. Read by the watcher thread for status.
std::atomic<std::uint64_t> g_createCb{0};
std::atomic<std::uint64_t> g_resetCb{0};
std::atomic<std::uint64_t> g_releaseCb{0};
std::atomic<std::uint64_t> g_readCalls{0};
std::atomic<std::uint64_t> g_nonSilent{0};
std::atomic<std::uint64_t> g_badReads{0};
std::atomic<std::uint32_t> g_lastLength{0};
std::atomic<std::int32_t> g_lastInChannels{0};
std::atomic<std::int32_t> g_lastOutChannels{0};
std::atomic<float> g_peak{0.0f};

FmodResult onCreate(void *) noexcept {
    g_createCb.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

FmodResult onReset(void *) noexcept {
    g_resetCb.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

FmodResult onRelease(void *) noexcept {
    g_releaseCb.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

void resolveApi(void *library, Api &api) noexcept {
    api.createDsp = reinterpret_cast<SystemCreateDspFn>(dlsym(library, "FMOD_System_CreateDSP"));
    api.lockDsp = reinterpret_cast<SystemLockDspFn>(dlsym(library, "FMOD_System_LockDSP"));
    api.unlockDsp = reinterpret_cast<SystemLockDspFn>(dlsym(library, "FMOD_System_UnlockDSP"));
    api.getMaster = reinterpret_cast<SystemGetMasterFn>(dlsym(library, "FMOD_System_GetMasterChannelGroup"));
    api.getVersion = reinterpret_cast<SystemGetVersionFn>(dlsym(library, "FMOD_System_GetVersion"));
    api.addDsp = reinterpret_cast<GroupAddDspFn>(dlsym(library, "FMOD_ChannelGroup_AddDSP"));
    api.removeDsp = reinterpret_cast<GroupRemoveDspFn>(dlsym(library, "FMOD_ChannelGroup_RemoveDSP"));
    api.numDsps = reinterpret_cast<GroupNumDspsFn>(dlsym(library, "FMOD_ChannelGroup_GetNumDSPs"));
    api.getDsp = reinterpret_cast<GroupGetDspFn>(dlsym(library, "FMOD_ChannelGroup_GetDSP"));
    api.releaseDsp = reinterpret_cast<DspReleaseFn>(dlsym(library, "FMOD_DSP_Release"));
}

// Attempts the attach. Caller holds g_mutex and state is Idle. Always leaves the
// state at Attached or Failed. Never retries, so a bad ABI cannot loop.
void attachLocked() {
    g_state = State::Failed;
    // Each attempt reports only its own results.
    g_createRc = -1;
    g_groupRc = -1;
    g_addRc = -1;
    g_membershipBefore = -1;
    g_membershipAfter = -1;
    void *const library = FmodTap::libraryHandle();
    FmodSystem *const system = g_system.load(std::memory_order_acquire);
    if (library == nullptr || system == nullptr)
        return;

    resolveApi(library, g_api);
    if (!g_api.complete())
        return;

    unsigned int version = 0;
    unsigned int build = 0;
    if (g_api.getVersion(system, &version, &build) == 0)
        g_fmodVersion = version;

    if (g_api.lockDsp(system) != 0)
        return;

    std::memset(&g_description, 0, sizeof g_description);
    g_description.pluginsdkversion = kPluginSdkVersion;
    std::strncpy(g_description.name, "SPP passthrough probe", sizeof g_description.name - 1);
    g_description.version = 1;
    g_description.numinputbuffers = 1;
    g_description.numoutputbuffers = 1;
    g_description.create = &onCreate;
    g_description.release = &onRelease;
    g_description.reset = &onReset;
    g_description.read = &detail::passthroughRead;

    FmodDsp *dsp = nullptr;
    g_createRc = g_api.createDsp(system, &g_description, &dsp);
    if (g_createRc != 0 || dsp == nullptr) {
        g_api.unlockDsp(system);
        return;
    }

    FmodChannelGroup *master = nullptr;
    g_groupRc = g_api.getMaster(system, &master);
    if (g_groupRc != 0 || master == nullptr) {
        g_api.releaseDsp(dsp);
        g_api.unlockDsp(system);
        return;
    }

    int before = -1;
    g_api.numDsps(master, &before);
    // Index 0 is the first user slot in the master chain. It is pass-through, so
    // its position does not change the level.
    g_addRc = g_api.addDsp(master, 0, dsp);
    int after = -1;
    if (g_addRc == 0)
        g_api.numDsps(master, &after);
    g_membershipBefore = before;
    g_membershipAfter = after;

    const bool member = g_addRc == 0 && before >= 0 && after == before + 1;
    if (!member) {
        if (g_addRc == 0)
            g_api.removeDsp(master, dsp);
        g_api.releaseDsp(dsp);
        g_api.unlockDsp(system);
        return;
    }

    g_api.unlockDsp(system);
    g_attachedSystem = system;
    g_group = master;
    g_dsp = dsp;
    g_state = State::Attached;
}

} // namespace

namespace detail {

int passthroughRead(void *, float *inBuffer, float *outBuffer, unsigned int length, int inChannels,
                    int *outChannels) noexcept {
    g_readCalls.fetch_add(1, std::memory_order_relaxed);
    g_lastLength.store(length, std::memory_order_relaxed);
    g_lastInChannels.store(inChannels, std::memory_order_relaxed);

    const bool sane = inBuffer != nullptr && outBuffer != nullptr && outChannels != nullptr && inChannels >= 1 &&
                      static_cast<std::size_t>(inChannels) <= kMaxChannels && length <= kMaxFrames;
    if (!sane) {
        g_badReads.fetch_add(1, std::memory_order_relaxed);
        if (outChannels != nullptr)
            *outChannels = inChannels;
        // Silence the output so stale samples never reach the mix. FMOD sizes the
        // output from the same channel count, so length * inChannels fits. Only
        // zero when that count is plausible.
        if (outBuffer != nullptr && inChannels >= 1 && static_cast<std::size_t>(inChannels) <= kMaxZeroChannels &&
            length <= kMaxFrames) {
            std::memset(outBuffer, 0, static_cast<std::size_t>(length) * inChannels * sizeof(float));
        }
        return 0;
    }

    const std::size_t count = static_cast<std::size_t>(length) * static_cast<std::size_t>(inChannels);
    float peak = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        const float magnitude = std::fabs(inBuffer[i]);
        if (magnitude > peak)
            peak = magnitude;
    }
    std::memcpy(outBuffer, inBuffer, count * sizeof(float));
    *outChannels = inChannels;
    g_lastOutChannels.store(inChannels, std::memory_order_relaxed);
    if (peak > kSilenceThreshold)
        g_nonSilent.fetch_add(1, std::memory_order_relaxed);
    if (peak > g_peak.load(std::memory_order_relaxed))
        g_peak.store(peak, std::memory_order_relaxed);
    return 0;
}

void resetCountersForTest() noexcept {
    g_createCb.store(0);
    g_resetCb.store(0);
    g_releaseCb.store(0);
    g_readCalls.store(0);
    g_nonSilent.store(0);
    g_badReads.store(0);
    g_lastLength.store(0);
    g_lastInChannels.store(0);
    g_lastOutChannels.store(0);
    g_peak.store(0.0f);
}

} // namespace detail

void noteSystem(void *fmodSystem) noexcept {
    if (fmodSystem == nullptr)
        return;
    auto *system = static_cast<FmodSystem *>(fmodSystem);
    if (g_system.load(std::memory_order_relaxed) != system)
        g_system.store(system, std::memory_order_release);
}

bool tick() {
    if (g_system.load(std::memory_order_acquire) == nullptr)
        return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state != State::Idle)
        return false;
    attachLocked();
    return true;
}

void resume() noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state == State::Disabled)
        g_state = State::Idle;
}

void shutdown() noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state != State::Attached) {
        if (g_state == State::Idle)
            g_state = State::Disabled;
        return;
    }
    // If the graph lock fails, keep the DSP recorded as Attached. Re-attaching
    // while it may still be in the chain would add a second copy.
    if (g_api.lockDsp(g_attachedSystem) != 0)
        return;
    g_api.removeDsp(g_group, g_dsp);
    g_api.releaseDsp(g_dsp);
    g_api.unlockDsp(g_attachedSystem);
    g_dsp = nullptr;
    g_group = nullptr;
    g_attachedSystem = nullptr;
    g_state = State::Disabled;
}

Stats snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    Stats stats;
    stats.state = g_state;
    stats.systemSeen = g_system.load(std::memory_order_acquire) != nullptr;
    stats.fmodVersion = g_fmodVersion;
    stats.createRc = g_createRc;
    stats.groupRc = g_groupRc;
    stats.addRc = g_addRc;
    stats.membershipBefore = g_membershipBefore;
    stats.membershipAfter = g_membershipAfter;
    stats.createCallbacks = g_createCb.load(std::memory_order_relaxed);
    stats.resetCallbacks = g_resetCb.load(std::memory_order_relaxed);
    stats.releaseCallbacks = g_releaseCb.load(std::memory_order_relaxed);
    stats.readCalls = g_readCalls.load(std::memory_order_relaxed);
    stats.nonSilentReads = g_nonSilent.load(std::memory_order_relaxed);
    stats.badReads = g_badReads.load(std::memory_order_relaxed);
    stats.lastLength = g_lastLength.load(std::memory_order_relaxed);
    stats.lastInChannels = g_lastInChannels.load(std::memory_order_relaxed);
    stats.lastOutChannels = g_lastOutChannels.load(std::memory_order_relaxed);
    stats.peak = g_peak.load(std::memory_order_relaxed);
    return stats;
}

std::string statusLine() {
    const Stats s = snapshot();
    const char *state = s.state == State::Attached   ? "attached"
                         : s.state == State::Failed   ? "failed"
                         : s.state == State::Disabled ? "disabled"
                                                      : "idle";
    char buffer[512];
    std::snprintf(buffer, sizeof buffer,
                  "FMOD DSP probe: state=%s system=%d fmod=0x%08x createRc=%d groupRc=%d addRc=%d "
                  "members=%d->%d create=%llu reset=%llu release=%llu reads=%llu nonSilent=%llu bad=%llu "
                  "len=%u in=%d out=%d peak=%.6f",
                  state, s.systemSeen ? 1 : 0, s.fmodVersion, s.createRc, s.groupRc, s.addRc, s.membershipBefore,
                  s.membershipAfter, static_cast<unsigned long long>(s.createCallbacks),
                  static_cast<unsigned long long>(s.resetCallbacks),
                  static_cast<unsigned long long>(s.releaseCallbacks), static_cast<unsigned long long>(s.readCalls),
                  static_cast<unsigned long long>(s.nonSilentReads), static_cast<unsigned long long>(s.badReads),
                  s.lastLength, s.lastInChannels, s.lastOutChannels, static_cast<double>(s.peak));
    return buffer;
}

} // namespace spp_bedrock::fmod_dsp_probe
