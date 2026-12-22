#include "runtime/FmodDspProbe.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>

#include <dlfcn.h>

#include "runtime/ChannelDspPool.h"
#include "runtime/FmodTap.h"

namespace spp_bedrock::fmod_dsp_probe {
namespace {

// ---- FMOD C ABI (declared locally; no SDK headers in this repo) ----

using FmodResult = std::int32_t;
using FmodSystem = void;
using FmodDsp = void;
using FmodChannelGroup = void;

// FMOD_PLUGIN_SDK_VERSION as reported by SPZR's header mirror (110). Confirmed
// by the device run on 1.26.62.1: FMOD accepted the description (createRc=0).
constexpr unsigned int kPluginSdkVersion = 110;
constexpr std::size_t kMaxChannels = 8;
// Upper bound for zeroing an unusable output buffer. Larger than kMaxChannels so
// a surprising channel count still gets silence rather than stale samples.
constexpr std::size_t kMaxZeroChannels = 32;
constexpr std::size_t kMaxFrames = 8192;
constexpr float kSilenceThreshold = 1.0e-5f;
// How long the processor stays gated after a UI, menu, or 2D sound (SPZR uses 500 ms).
constexpr std::uint64_t kUiGateNs = 500'000'000ULL;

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
using SystemGetSoftwareFormatFn = FmodResult (*)(FmodSystem *, int *, int *, int *);
using GroupAddDspFn = FmodResult (*)(FmodChannelGroup *, int, FmodDsp *);
using GroupRemoveDspFn = FmodResult (*)(FmodChannelGroup *, FmodDsp *);
using GroupNumDspsFn = FmodResult (*)(FmodChannelGroup *, int *);
using GroupGetDspFn = FmodResult (*)(FmodChannelGroup *, int, FmodDsp **);
using DspReleaseFn = FmodResult (*)(FmodDsp *);
// ChannelControl::addDSP(int, DSP*) and removeDSP(DSP*). The C++ wrappers are
// what libfmod.so exports; the channel is the implicit `this` argument.
using ChannelAddDspFn = FmodResult (*)(void *channel, int index, FmodDsp *dsp);
using ChannelRemoveDspFn = FmodResult (*)(void *channel, FmodDsp *dsp);
constexpr char kChannelAddDspSymbol[] = "_ZN4FMOD14ChannelControl6addDSPEiPNS_3DSPE";
constexpr char kChannelRemoveDspSymbol[] = "_ZN4FMOD14ChannelControl9removeDSPEPNS_3DSPE";
// FMOD_CHANNELCONTROL_DSP_HEAD: insert at the head of the channel's chain (as SPZR does).
constexpr int kChannelDspHead = -1;

struct Api {
    SystemCreateDspFn createDsp = nullptr;
    SystemLockDspFn lockDsp = nullptr;
    SystemLockDspFn unlockDsp = nullptr;
    SystemGetMasterFn getMaster = nullptr;
    SystemGetVersionFn getVersion = nullptr;
    SystemGetSoftwareFormatFn getSoftwareFormat = nullptr; // optional: sample rate for the path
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

std::uint64_t monotonicNs() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<std::uint64_t>(ts.tv_nsec);
}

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
std::int32_t g_sampleRate = 0;

// Written by the game thread (noteSystem) and read by the watcher thread (tick).
std::atomic<FmodSystem *> g_system{nullptr};
// Written by the game thread (noteUiSound) and read by the mixer (gate).
std::atomic<std::uint64_t> g_lastUiNs{0};
// Written by the watcher thread and read by the mixer.
std::atomic<const BlockProcessor *> g_processor{nullptr};

// Written by FMOD's threads. Read by the watcher thread for status.
std::atomic<std::uint64_t> g_createCb{0};
std::atomic<std::uint64_t> g_resetCb{0};
std::atomic<std::uint64_t> g_releaseCb{0};
std::atomic<std::uint64_t> g_readCalls{0};
std::atomic<std::uint64_t> g_nonSilent{0};
std::atomic<std::uint64_t> g_badReads{0};
std::atomic<std::uint64_t> g_processed{0};
std::atomic<std::uint64_t> g_gated{0};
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

// ---- Per-channel state. g_chMutex guards the pool, the DSP handles, and the
// build/resolve flags. The mixer thread never takes it.
std::mutex g_chMutex;
ChannelDspPool<kChannelSlots> g_chPool;
std::atomic<const ChannelLifecycle *> g_chLifecycle{nullptr};
std::atomic<const ChannelWetHook *> g_chWetHook{nullptr};
FmodDsp *g_chDsp[kChannelSlots] = {};
FmodDspDescription g_chDescription{};
bool g_chResolved = false;
bool g_chPoolBuilt = false;
bool g_chPoolFailed = false;
Api g_chApi;
ChannelAddDspFn g_chAdd = nullptr;
ChannelRemoveDspFn g_chRemove = nullptr;
int g_chPendingSlot = -1; // set under g_chMutex around each create; read by onChannelCreate
std::atomic<bool> g_chEnabled{false};
std::atomic<std::uint64_t> g_chAttached{0};
std::atomic<std::uint64_t> g_chAlreadyBound{0};
std::atomic<std::uint64_t> g_chAttachFailed{0};
std::atomic<std::uint64_t> g_chNoSlot{0};
std::atomic<std::uint64_t> g_chDetached{0};
std::atomic<std::uint64_t> g_chRemoveFailed{0};
std::atomic<std::uint64_t> g_chCreateCb{0};
std::atomic<std::uint64_t> g_chReads{0};
std::atomic<std::uint64_t> g_chNonSilent{0};
std::atomic<std::uint64_t> g_chUnrouted{0};
std::atomic<std::uint64_t> g_chBad{0};
std::atomic<float> g_chPeak{0.0f};

FmodResult onChannelCreate(void *state) noexcept {
    g_chCreateCb.fetch_add(1, std::memory_order_relaxed);
    // FMOD_DSP_STATE layout: instance at 0, plugindata at 8. Store slot + 1 so
    // a zeroed field means "unrouted".
    if (state != nullptr && g_chPendingSlot >= 0) {
        static_cast<void **>(state)[1] =
            reinterpret_cast<void *>(static_cast<std::uintptr_t>(g_chPendingSlot) + 1);
    }
    return 0;
}

void resolveApi(void *library, Api &api) noexcept {
    api.createDsp = reinterpret_cast<SystemCreateDspFn>(dlsym(library, "FMOD_System_CreateDSP"));
    api.lockDsp = reinterpret_cast<SystemLockDspFn>(dlsym(library, "FMOD_System_LockDSP"));
    api.unlockDsp = reinterpret_cast<SystemLockDspFn>(dlsym(library, "FMOD_System_UnlockDSP"));
    api.getMaster = reinterpret_cast<SystemGetMasterFn>(dlsym(library, "FMOD_System_GetMasterChannelGroup"));
    api.getVersion = reinterpret_cast<SystemGetVersionFn>(dlsym(library, "FMOD_System_GetVersion"));
    api.getSoftwareFormat =
        reinterpret_cast<SystemGetSoftwareFormatFn>(dlsym(library, "FMOD_System_GetSoftwareFormat"));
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
    g_sampleRate = 0;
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
    if (g_api.getSoftwareFormat != nullptr) {
        int sampleRate = 0;
        int speakerMode = 0;
        int rawSpeakers = 0;
        if (g_api.getSoftwareFormat(system, &sampleRate, &speakerMode, &rawSpeakers) == 0)
            g_sampleRate = sampleRate;
    }

    if (g_api.lockDsp(system) != 0)
        return;

    std::memset(&g_description, 0, sizeof g_description);
    g_description.pluginsdkversion = kPluginSdkVersion;
    std::strncpy(g_description.name, "SPP master DSP", sizeof g_description.name - 1);
    g_description.version = 1;
    g_description.numinputbuffers = 1;
    g_description.numoutputbuffers = 1;
    g_description.create = &onCreate;
    g_description.release = &onRelease;
    g_description.reset = &onReset;
    g_description.read = &detail::mixerRead;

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
    // Index 0 is the first user slot in the master chain. The DSP is pass-through
    // until a processor is installed, so its position does not change the level.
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

int mixerRead(void *, float *inBuffer, float *outBuffer, unsigned int length, int inChannels,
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
    if (peak > kSilenceThreshold)
        g_nonSilent.fetch_add(1, std::memory_order_relaxed);
    if (peak > g_peak.load(std::memory_order_relaxed))
        g_peak.store(peak, std::memory_order_relaxed);

    *outChannels = inChannels;
    g_lastOutChannels.store(inChannels, std::memory_order_relaxed);

    if (const BlockProcessor *processor = g_processor.load(std::memory_order_acquire)) {
        const std::uint64_t lastUi = g_lastUiNs.load(std::memory_order_relaxed);
        const std::uint64_t now = monotonicNs();
        const bool gated = lastUi != 0 && now >= lastUi && now - lastUi < kUiGateNs;
        processor->run(processor->context, inBuffer, outBuffer, length, inChannels, gated);
        g_processed.fetch_add(1, std::memory_order_relaxed);
        if (gated)
            g_gated.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }

    std::memcpy(outBuffer, inBuffer, count * sizeof(float));
    return 0;
}

int channelRead(void *state, float *inBuffer, float *outBuffer, unsigned int length, int inChannels,
                int *outChannels) noexcept {
    g_chReads.fetch_add(1, std::memory_order_relaxed);
    const bool sane = inBuffer != nullptr && outBuffer != nullptr && outChannels != nullptr && inChannels >= 1 &&
                      static_cast<std::size_t>(inChannels) <= kMaxChannels && length <= kMaxFrames;
    if (!sane) {
        g_chBad.fetch_add(1, std::memory_order_relaxed);
        if (outChannels != nullptr)
            *outChannels = inChannels;
        if (outBuffer != nullptr && inChannels >= 1 && static_cast<std::size_t>(inChannels) <= kMaxZeroChannels &&
            length <= kMaxFrames) {
            std::memset(outBuffer, 0, static_cast<std::size_t>(length) * inChannels * sizeof(float));
        }
        return 0;
    }

    // Routing check only: the slot is recorded but the audio is not changed here.
    const auto slotWord = state != nullptr ? reinterpret_cast<std::uintptr_t>(static_cast<void *const *>(state)[1])
                                           : std::uintptr_t{0};
    if (slotWord == 0 || slotWord > kChannelSlots)
        g_chUnrouted.fetch_add(1, std::memory_order_relaxed);

    const std::size_t count = static_cast<std::size_t>(length) * static_cast<std::size_t>(inChannels);
    float peak = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        const float magnitude = std::fabs(inBuffer[i]);
        if (magnitude > peak)
            peak = magnitude;
    }
    if (peak > kSilenceThreshold)
        g_chNonSilent.fetch_add(1, std::memory_order_relaxed);
    if (peak > g_chPeak.load(std::memory_order_relaxed))
        g_chPeak.store(peak, std::memory_order_relaxed);

    *outChannels = inChannels;
    const ChannelWetHook *hook = g_chWetHook.load(std::memory_order_acquire);
    if (hook != nullptr && hook->run != nullptr && slotWord != 0 && slotWord <= kChannelSlots) {
        hook->run(hook->context, static_cast<int>(slotWord - 1), inBuffer, outBuffer, length, inChannels);
        return 0;
    }
    std::memcpy(outBuffer, inBuffer, count * sizeof(float));
    return 0;
}

void resetChannelCountersForTest() noexcept {
    g_chAttached.store(0);
    g_chAlreadyBound.store(0);
    g_chAttachFailed.store(0);
    g_chNoSlot.store(0);
    g_chDetached.store(0);
    g_chRemoveFailed.store(0);
    g_chCreateCb.store(0);
    g_chReads.store(0);
    g_chNonSilent.store(0);
    g_chUnrouted.store(0);
    g_chBad.store(0);
    g_chPeak.store(0.0f);
}

void resetCountersForTest() noexcept {
    g_createCb.store(0);
    g_resetCb.store(0);
    g_releaseCb.store(0);
    g_readCalls.store(0);
    g_nonSilent.store(0);
    g_badReads.store(0);
    g_processed.store(0);
    g_gated.store(0);
    g_lastLength.store(0);
    g_lastInChannels.store(0);
    g_lastOutChannels.store(0);
    g_peak.store(0.0f);
    g_lastUiNs.store(0);
    g_processor.store(nullptr);
}

} // namespace detail

void noteSystem(void *fmodSystem) noexcept {
    if (fmodSystem == nullptr)
        return;
    auto *system = static_cast<FmodSystem *>(fmodSystem);
    if (g_system.load(std::memory_order_relaxed) != system)
        g_system.store(system, std::memory_order_release);
}

void noteUiSound() noexcept { g_lastUiNs.store(monotonicNs(), std::memory_order_relaxed); }

void setBlockProcessor(const BlockProcessor *processor) noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_processor.store(processor, std::memory_order_release);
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
    g_chEnabled.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_mutex);
    // Clear the processor first. No callback can be running once the graph lock
    // below is held, so the processor's owner may tear down after this returns.
    g_processor.store(nullptr, std::memory_order_release);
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
    stats.sampleRate = g_sampleRate;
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
    stats.processedReads = g_processed.load(std::memory_order_relaxed);
    stats.gatedReads = g_gated.load(std::memory_order_relaxed);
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
    char buffer[640];
    std::snprintf(buffer, sizeof buffer,
                  "FMOD DSP: state=%s system=%d fmod=0x%08x rate=%d createRc=%d groupRc=%d addRc=%d "
                  "members=%d->%d create=%llu reset=%llu release=%llu reads=%llu nonSilent=%llu bad=%llu "
                  "processed=%llu gated=%llu len=%u in=%d out=%d peak=%.6f",
                  state, s.systemSeen ? 1 : 0, s.fmodVersion, s.sampleRate, s.createRc, s.groupRc, s.addRc,
                  s.membershipBefore, s.membershipAfter, static_cast<unsigned long long>(s.createCallbacks),
                  static_cast<unsigned long long>(s.resetCallbacks),
                  static_cast<unsigned long long>(s.releaseCallbacks), static_cast<unsigned long long>(s.readCalls),
                  static_cast<unsigned long long>(s.nonSilentReads), static_cast<unsigned long long>(s.badReads),
                  static_cast<unsigned long long>(s.processedReads), static_cast<unsigned long long>(s.gatedReads),
                  s.lastLength, s.lastInChannels, s.lastOutChannels, static_cast<double>(s.peak));
    return buffer;
}

namespace {

// Caller holds g_chMutex.
bool resolveChannelApiLocked() {
    if (!g_chResolved) {
        // Only a known library handle counts as resolved. A null handle on the first
        // attach is retried on the next one, rather than failing for the whole session.
        void *const library = FmodTap::libraryHandle();
        if (library == nullptr)
            return false;
        g_chResolved = true;
        resolveApi(library, g_chApi);
        g_chAdd = reinterpret_cast<ChannelAddDspFn>(dlsym(library, kChannelAddDspSymbol));
        g_chRemove = reinterpret_cast<ChannelRemoveDspFn>(dlsym(library, kChannelRemoveDspSymbol));
    }
    return g_chAdd != nullptr && g_chRemove != nullptr && g_chApi.complete();
}

// Builds the whole pool once, under the FMOD graph lock. Caller holds g_chMutex.
bool buildPoolLocked(FmodSystem *system) {
    if (g_chPoolBuilt)
        return true;
    if (g_chPoolFailed || system == nullptr)
        return false;

    std::memset(&g_chDescription, 0, sizeof g_chDescription);
    g_chDescription.pluginsdkversion = kPluginSdkVersion;
    std::strncpy(g_chDescription.name, "SPP channel DSP", sizeof g_chDescription.name - 1);
    g_chDescription.version = 1;
    g_chDescription.numinputbuffers = 1;
    g_chDescription.numoutputbuffers = 1;
    g_chDescription.create = &onChannelCreate;
    g_chDescription.release = &onRelease;
    g_chDescription.reset = &onReset;
    g_chDescription.read = &detail::channelRead;

    if (g_chApi.lockDsp(system) != 0) {
        g_chPoolFailed = true;
        return false;
    }
    bool ok = true;
    for (std::size_t i = 0; i < kChannelSlots && ok; ++i) {
        g_chPendingSlot = static_cast<int>(i);
        FmodDsp *dsp = nullptr;
        if (g_chApi.createDsp(system, &g_chDescription, &dsp) != 0 || dsp == nullptr)
            ok = false;
        else
            g_chDsp[i] = dsp;
    }
    g_chPendingSlot = -1;
    g_chApi.unlockDsp(system);
    if (!ok) {
        for (std::size_t i = 0; i < kChannelSlots; ++i) {
            if (g_chDsp[i] != nullptr) {
                g_chApi.releaseDsp(g_chDsp[i]);
                g_chDsp[i] = nullptr;
            }
        }
        g_chPoolFailed = true;
        return false;
    }
    g_chPoolBuilt = true;
    return true;
}

} // namespace

namespace {
// Shared by attachChannel and detachChannel for the key-to-slot mapping.
std::uintptr_t keyOf(void *channel) noexcept { return reinterpret_cast<std::uintptr_t>(channel); }
} // namespace

void setChannelTapEnabled(bool enabled) noexcept { g_chEnabled.store(enabled, std::memory_order_release); }

int attachChannel(void *fmodChannel) noexcept {
    if (fmodChannel == nullptr || !g_chEnabled.load(std::memory_order_acquire))
        return -1;
    std::lock_guard<std::mutex> lock(g_chMutex);
    FmodSystem *const system = g_system.load(std::memory_order_acquire);
    if (!resolveChannelApiLocked() || !buildPoolLocked(system)) {
        g_chAttachFailed.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    const std::uintptr_t key = keyOf(fmodChannel);
    if (const int bound = g_chPool.find(key); bound != ChannelDspPool<kChannelSlots>::kNone) {
        g_chAlreadyBound.fetch_add(1, std::memory_order_relaxed);
        return bound;
    }
    const int slot = g_chPool.acquire(key);
    if (slot == ChannelDspPool<kChannelSlots>::kNone) {
        g_chNoSlot.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    if (g_chApi.lockDsp(system) != 0) {
        g_chPool.release(slot);
        g_chAttachFailed.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    // Lifecycle before add, under the lock: the bridge slot is live before the
    // DSP can be reached from the mixer.
    if (const ChannelLifecycle *life = g_chLifecycle.load(std::memory_order_acquire); life != nullptr && life->attached)
        life->attached(life->context, slot);
    const int rc = g_chAdd(fmodChannel, kChannelDspHead, g_chDsp[slot]);
    g_chApi.unlockDsp(system);
    if (rc != 0) {
        if (const ChannelLifecycle *life = g_chLifecycle.load(std::memory_order_acquire);
            life != nullptr && life->detached)
            life->detached(life->context, slot);
        g_chPool.release(slot);
        g_chAttachFailed.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    g_chAttached.fetch_add(1, std::memory_order_relaxed);
    return slot;
}

void detachChannel(void *fmodChannel, bool alive) noexcept {
    (void)alive; // removal is always attempted; the outcome is counted either way
    if (fmodChannel == nullptr)
        return;
    std::lock_guard<std::mutex> lock(g_chMutex);
    const int slot = g_chPool.find(keyOf(fmodChannel));
    if (slot == ChannelDspPool<kChannelSlots>::kNone)
        return;
    FmodSystem *const system = g_system.load(std::memory_order_acquire);
    bool removed = false;
    const bool locked = system != nullptr && g_chApi.lockDsp(system) == 0;
    if (locked) {
        // Lifecycle before remove, under the lock: no mixer call can reach this slot after it.
        if (const ChannelLifecycle *life = g_chLifecycle.load(std::memory_order_acquire);
            life != nullptr && life->detached)
            life->detached(life->context, slot);
        removed = g_chRemove != nullptr && g_chRemove(fmodChannel, g_chDsp[slot]) == 0;
        g_chApi.unlockDsp(system);
    }
    if (removed) {
        g_chDetached.fetch_add(1, std::memory_order_relaxed);
        g_chPool.release(slot);
    } else {
        // The DSP may still be on this channel. Keep the slot reserved so no other
        // channel is routed into it. The slot is not reclaimed (counted in removeFailed).
        g_chRemoveFailed.fetch_add(1, std::memory_order_relaxed);
    }
}

void setChannelLifecycle(const ChannelLifecycle *lifecycle) noexcept {
    g_chLifecycle.store(lifecycle, std::memory_order_release);
}

void setChannelWetHook(const ChannelWetHook *hook) noexcept {
    g_chWetHook.store(hook, std::memory_order_release);
}

int slotOfChannel(void *fmodChannel) noexcept {
    if (fmodChannel == nullptr)
        return -1;
    std::lock_guard<std::mutex> lock(g_chMutex);
    const int slot = g_chPool.find(keyOf(fmodChannel));
    return slot == ChannelDspPool<kChannelSlots>::kNone ? -1 : slot;
}

ChannelStats channelSnapshot() {
    ChannelStats s;
    s.enabled = g_chEnabled.load(std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lock(g_chMutex);
        s.poolReady = g_chPoolBuilt;
        s.poolFailed = g_chPoolFailed;
        s.inUse = static_cast<std::uint32_t>(g_chPool.inUse());
    }
    s.attached = g_chAttached.load(std::memory_order_relaxed);
    s.alreadyBound = g_chAlreadyBound.load(std::memory_order_relaxed);
    s.attachFailed = g_chAttachFailed.load(std::memory_order_relaxed);
    s.noSlot = g_chNoSlot.load(std::memory_order_relaxed);
    s.detached = g_chDetached.load(std::memory_order_relaxed);
    s.removeFailed = g_chRemoveFailed.load(std::memory_order_relaxed);
    s.createCallbacks = g_chCreateCb.load(std::memory_order_relaxed);
    s.reads = g_chReads.load(std::memory_order_relaxed);
    s.nonSilentReads = g_chNonSilent.load(std::memory_order_relaxed);
    s.unroutedReads = g_chUnrouted.load(std::memory_order_relaxed);
    s.badReads = g_chBad.load(std::memory_order_relaxed);
    s.peak = g_chPeak.load(std::memory_order_relaxed);
    return s;
}

std::string channelStatusLine() {
    const ChannelStats s = channelSnapshot();
    char buffer[480];
    std::snprintf(buffer, sizeof buffer,
                  "FMOD channel DSP: enabled=%d pool=%s inUse=%u/%zu attached=%llu bound=%llu attachFail=%llu "
                  "noSlot=%llu detached=%llu removeFail=%llu creates=%llu reads=%llu nonSilent=%llu unrouted=%llu "
                  "bad=%llu peak=%.6f",
                  s.enabled ? 1 : 0, s.poolFailed ? "failed" : (s.poolReady ? "ready" : "unbuilt"), s.inUse,
                  kChannelSlots, static_cast<unsigned long long>(s.attached),
                  static_cast<unsigned long long>(s.alreadyBound), static_cast<unsigned long long>(s.attachFailed),
                  static_cast<unsigned long long>(s.noSlot), static_cast<unsigned long long>(s.detached),
                  static_cast<unsigned long long>(s.removeFailed), static_cast<unsigned long long>(s.createCallbacks),
                  static_cast<unsigned long long>(s.reads), static_cast<unsigned long long>(s.nonSilentReads),
                  static_cast<unsigned long long>(s.unroutedReads), static_cast<unsigned long long>(s.badReads),
                  static_cast<double>(s.peak));
    return buffer;
}

} // namespace spp_bedrock::fmod_dsp_probe
