#include "runtime/FmodTap.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include <dlfcn.h>
#include <link.h>

#include <pl/memory/Hook.hpp>

#include "runtime/SourceClassify.hpp"

#ifdef SPP_FMOD_DSP_PROBE
#include "runtime/FmodDspProbe.h"
#endif

namespace spp_bedrock {
namespace {

struct FmodVector {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

using Result = std::int32_t;
using PlaySoundFn = Result (*)(void *, void *, void *, bool, void **);
using Set3DAttributesFn = Result (*)(void *, const FmodVector *, const FmodVector *);
using Set3DListenerFn = Result (*)(void *, int, const FmodVector *, const FmodVector *, const FmodVector *,
                                   const FmodVector *);
using SetVolumeFn = Result (*)(void *, float);
using GetVolumeFn = Result (*)(void *, float *);
using SetPitchFn = Result (*)(void *, float);
using GetPitchFn = Result (*)(void *, float *);
using GetModeFn = Result (*)(void *, unsigned int *);
using GetNameFn = Result (*)(void *, char *, int);
using IsPlayingFn = Result (*)(void *, bool *);

constexpr char kPlaySoundName[] =
    "_ZN4FMOD6System9playSoundEPNS_5SoundEPNS_12ChannelGroupEbPPNS_7ChannelE";
constexpr char kSet3DAttributesName[] = "_ZN4FMOD14ChannelControl15set3DAttributesEPK11FMOD_VECTORS3_";
constexpr char kSet3DListenerName[] =
    "_ZN4FMOD6System23set3DListenerAttributesEiPK11FMOD_VECTORS3_S3_S3_";
constexpr char kSetVolumeName[] = "_ZN4FMOD14ChannelControl9setVolumeEf";
constexpr char kGetVolumeName[] = "_ZN4FMOD14ChannelControl9getVolumeEPf";
constexpr char kSetPitchName[] = "_ZN4FMOD14ChannelControl8setPitchEf";
constexpr char kGetPitchName[] = "_ZN4FMOD14ChannelControl8getPitchEPf";
constexpr char kGetModeName[] = "_ZN4FMOD14ChannelControl7getModeEPj";
constexpr char kGetNameName[] = "_ZN4FMOD5Sound7getNameEPci";
constexpr char kIsPlayingName[] = "_ZN4FMOD14ChannelControl9isPlayingEPb";

constexpr std::size_t kMaxChannels = 128;

std::mutex g_mutex;
std::unordered_map<void *, FmodChannelInfo> g_channels;
// Channel handles that were classified as 2D/UI/unknown. FMOD reuses channel
// handles, so a handle that once held a 3D world sound must not keep its
// SPP registration when a UI sound takes it over.
std::unordered_set<void *> g_excluded;
std::atomic<bool> g_installed{false};
std::atomic<std::uint64_t> g_playCalls{0};
std::atomic<std::uint64_t> g_positioned{0};
std::atomic<std::uint64_t> g_world3D{0};
std::atomic<std::uint64_t> g_excludedCalls{0};

void *g_library = nullptr;
void *g_playTarget = nullptr;
void *g_sourceTarget = nullptr;
void *g_listenerTarget = nullptr;
void *g_playOriginal = nullptr;
void *g_sourceOriginal = nullptr;
void *g_listenerOriginal = nullptr;

std::atomic<SetVolumeFn> g_setVolume{nullptr};
std::atomic<GetVolumeFn> g_getVolume{nullptr};
std::atomic<SetPitchFn> g_setPitch{nullptr};
std::atomic<GetPitchFn> g_getPitch{nullptr};
std::atomic<GetModeFn> g_getMode{nullptr};
std::atomic<GetNameFn> g_getName{nullptr};
std::atomic<IsPlayingFn> g_isPlaying{nullptr};

bool finite3(float x, float y, float z) {
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::abs(x) < 3.0e7f &&
           std::abs(y) < 3.0e7f && std::abs(z) < 3.0e7f;
}

void *findLibrary(const char *soname) {
    void *handle = dlopen(soname, RTLD_NOW | RTLD_NOLOAD);
    if (handle != nullptr)
        return handle;
    // libfmod.so is loaded from a private absolute path
    // (files/minecraft_libs/Minecraft_<version>/arm64/libfmod.so), so fall
    // back to the full mapped path from dl_iterate_phdr.
    std::string found;
    dl_iterate_phdr(
        [](struct dl_phdr_info *info, std::size_t, void *data) {
            const auto *needle = static_cast<const char *>(data);
            if (info->dlpi_name != nullptr && std::strstr(info->dlpi_name, needle) != nullptr) {
                *static_cast<std::string *>(data) = info->dlpi_name;
                return 1;
            }
            return 0;
        },
        const_cast<char *>(soname));
    if (!found.empty())
        return dlopen(found.c_str(), RTLD_NOW | RTLD_NOLOAD);
    return nullptr;
}

Result playSoundDetour(void *system, void *sound, void *group, bool paused, void **channelOut) noexcept {
    const auto original = reinterpret_cast<PlaySoundFn>(g_playOriginal);
    if (original == nullptr) {
        if (channelOut != nullptr)
            *channelOut = nullptr;
        return 1;
    }
    const Result result = original(system, sound, group, paused, channelOut);
    if (result != 0 || channelOut == nullptr || *channelOut == nullptr)
        return result;
#ifdef SPP_FMOD_DSP_PROBE
    fmod_dsp_probe::noteSystem(system);
#endif

    g_playCalls.fetch_add(1, std::memory_order_relaxed);
    void *const channel = *channelOut;

    char name[96] = {};
    bool nameKnown = false;
    const auto getName = g_getName.load(std::memory_order_acquire);
    if (getName != nullptr && sound != nullptr &&
        getName(sound, name, static_cast<int>(sizeof(name))) == 0) {
        name[sizeof(name) - 1] = '\0';
        nameKnown = true;
    }

    unsigned int mode = 0;
    bool modeKnown = false;
    const auto getMode = g_getMode.load(std::memory_order_acquire);
    if (getMode != nullptr && getMode(channel, &mode) == 0)
        modeKnown = true;

    const auto kind = classify::classify(modeKnown, mode, nameKnown, nameKnown ? std::string_view(name) : std::string_view{});
    if (kind == classify::Kind::World3D) {
        g_world3D.fetch_add(1, std::memory_order_relaxed);
        FmodTap::noteChannel(channel, name);
#ifdef SPP_FMOD_DSP_PROBE
        // Per-channel pass-through DSP for this 3D world voice. A no-op until the
        // channel tap is enabled, and it never affects the dry audio.
        fmod_dsp_probe::attachChannel(channel);
#endif
    } else {
        // 2D, menu/UI, or unknown: never processed. Drop any stale registration
        // for a reused handle.
        g_excludedCalls.fetch_add(1, std::memory_order_relaxed);
        FmodTap::excludeChannel(channel);
    }
    return result;
}

Result set3DAttributesDetour(void *control, const FmodVector *position, const FmodVector *velocity) noexcept {
    const auto original = reinterpret_cast<Set3DAttributesFn>(g_sourceOriginal);
    if (original == nullptr)
        return 0;
    const Result result = original(control, position, velocity);
    if (result == 0 && control != nullptr && position != nullptr &&
        finite3(position->x, position->y, position->z)) {
        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        bool hasVelocity = false;
        if (velocity != nullptr && finite3(velocity->x, velocity->y, velocity->z)) {
            vx = velocity->x;
            vy = velocity->y;
            vz = velocity->z;
            hasVelocity = true;
        }
        FmodTap::notePosition(control, position->x, position->y, position->z, vx, vy, vz, hasVelocity);
    }
    return result;
}

Result set3DListenerDetour(void *system, int listener, const FmodVector *position, const FmodVector *velocity,
                           const FmodVector *forward, const FmodVector *up) noexcept {
    const auto original = reinterpret_cast<Set3DListenerFn>(g_listenerOriginal);
    if (original == nullptr)
        return 0;
    // Listener pose is read from the player actor instead (BedrockWorld);
    // this detour exists so the tap can observe that audio is live.
    return original(system, listener, position, velocity, forward, up);
}

} // namespace

bool FmodTap::install() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_installed.load(std::memory_order_acquire))
        return true;

    g_library = findLibrary("libfmod.so");
    if (g_library == nullptr)
        return false;

    void *play = dlsym(g_library, kPlaySoundName);
    void *source = dlsym(g_library, kSet3DAttributesName);
    void *listener = dlsym(g_library, kSet3DListenerName);
    if (play == nullptr || source == nullptr || listener == nullptr)
        return false;

    g_setVolume.store(reinterpret_cast<SetVolumeFn>(dlsym(g_library, kSetVolumeName)),
                      std::memory_order_release);
    g_getVolume.store(reinterpret_cast<GetVolumeFn>(dlsym(g_library, kGetVolumeName)),
                      std::memory_order_release);
    g_setPitch.store(reinterpret_cast<SetPitchFn>(dlsym(g_library, kSetPitchName)),
                     std::memory_order_release);
    g_getPitch.store(reinterpret_cast<GetPitchFn>(dlsym(g_library, kGetPitchName)),
                     std::memory_order_release);
    g_getMode.store(reinterpret_cast<GetModeFn>(dlsym(g_library, kGetModeName)),
                    std::memory_order_release);
    g_getName.store(reinterpret_cast<GetNameFn>(dlsym(g_library, kGetNameName)),
                    std::memory_order_release);
    g_isPlaying.store(reinterpret_cast<IsPlayingFn>(dlsym(g_library, kIsPlayingName)),
                      std::memory_order_release);

    if (g_getMode.load(std::memory_order_acquire) == nullptr)
        return false; // without the mode query we cannot tell 3D world sounds from UI
    g_playTarget = play;
    g_sourceTarget = source;
    g_listenerTarget = listener;
    if (pl::memory::hook(play, reinterpret_cast<void *>(&playSoundDetour), &g_playOriginal) != 0)
        return false;
    if (pl::memory::hook(source, reinterpret_cast<void *>(&set3DAttributesDetour), &g_sourceOriginal) != 0) {
        pl::memory::unhook(play, reinterpret_cast<void *>(&playSoundDetour));
        return false;
    }
    if (pl::memory::hook(listener, reinterpret_cast<void *>(&set3DListenerDetour), &g_listenerOriginal) != 0) {
        pl::memory::unhook(source, reinterpret_cast<void *>(&set3DAttributesDetour));
        pl::memory::unhook(play, reinterpret_cast<void *>(&playSoundDetour));
        return false;
    }

    g_installed.store(true, std::memory_order_release);
    return true;
}

void FmodTap::uninstall() noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_installed.exchange(false, std::memory_order_acq_rel))
        return;
    if (g_listenerTarget != nullptr)
        pl::memory::unhook(g_listenerTarget, reinterpret_cast<void *>(&set3DListenerDetour));
    if (g_sourceTarget != nullptr)
        pl::memory::unhook(g_sourceTarget, reinterpret_cast<void *>(&set3DAttributesDetour));
    if (g_playTarget != nullptr)
        pl::memory::unhook(g_playTarget, reinterpret_cast<void *>(&playSoundDetour));
    g_channels.clear();
    g_excluded.clear();
    // The library handle is intentionally kept: detours lived in it and the
    // game keeps it mapped for the process lifetime.
}

bool FmodTap::installed() noexcept { return g_installed.load(std::memory_order_acquire); }

void *FmodTap::libraryHandle() noexcept { return g_library; }

void FmodTap::noteChannel(void *channel, const char *soundName) noexcept {
    if (channel == nullptr)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_excluded.erase(channel);
    if (g_channels.size() >= kMaxChannels && g_channels.find(channel) == g_channels.end())
        return;
    FmodChannelInfo info;
    info.channel = channel;
    if (soundName != nullptr)
        info.soundName = soundName;
    g_channels[channel] = std::move(info);
}

void FmodTap::excludeChannel(void *channel) noexcept {
    if (channel == nullptr)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_channels.erase(channel);
    if (g_excluded.size() >= kMaxChannels)
        g_excluded.clear();
    g_excluded.insert(channel);
}

void FmodTap::notePosition(void *channel, float x, float y, float z, float vx, float vy, float vz,
                           bool hasVelocity) noexcept {
    if (channel == nullptr)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_excluded.find(channel) != g_excluded.end())
        return; // 2D/UI channel: positions never make it eligible
    auto it = g_channels.find(channel);
    if (it == g_channels.end()) {
        if (g_channels.size() >= kMaxChannels)
            return;
        FmodChannelInfo info;
        info.channel = channel;
        it = g_channels.emplace(channel, std::move(info)).first;
    }
    it->second.x = x;
    it->second.y = y;
    it->second.z = z;
    if (hasVelocity) {
        it->second.vx = vx;
        it->second.vy = vy;
        it->second.vz = vz;
    }
    if (!it->second.hasPosition) {
        it->second.hasPosition = true;
        g_positioned.fetch_add(1, std::memory_order_relaxed);
    }
}

std::vector<FmodChannelInfo> FmodTap::snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<FmodChannelInfo> out;
    out.reserve(g_channels.size());
    for (const auto &[channel, info] : g_channels) {
        (void)channel;
        out.push_back(info);
    }
    return out;
}

void FmodTap::applyGainPitch(void *channel, float gain, float pitch) noexcept {
    if (channel == nullptr)
        return;
    try {
        const auto setVolume = g_setVolume.load(std::memory_order_acquire);
        const auto getVolume = g_getVolume.load(std::memory_order_acquire);
        const auto setPitch = g_setPitch.load(std::memory_order_acquire);
        const auto getPitch = g_getPitch.load(std::memory_order_acquire);

        float baseVolume = 1.0f;
        float basePitch = 1.0f;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            auto it = g_channels.find(channel);
            if (it == g_channels.end())
                return;
            // If the game changed the volume/pitch since our last write, adopt
            // the new value as the base (avoids a feedback loop).
            if (getVolume != nullptr) {
                float current = 0.0f;
                if (getVolume(channel, &current) == 0 && std::isfinite(current) &&
                    (it->second.lastSetVolume < 0.0f ||
                     std::abs(current - it->second.lastSetVolume) > 1.0e-4f)) {
                    it->second.baseVolume = current;
                }
            }
            if (getPitch != nullptr) {
                float current = 0.0f;
                if (getPitch(channel, &current) == 0 && std::isfinite(current) && current > 0.0f &&
                    (it->second.lastSetPitch < 0.0f ||
                     std::abs(current - it->second.lastSetPitch) > 1.0e-4f)) {
                    it->second.basePitch = current;
                }
            }
            baseVolume = it->second.baseVolume;
            basePitch = it->second.basePitch;
        }

        const float targetVolume = std::clamp(baseVolume * gain, 0.0f, 4.0f);
        const float targetPitch = std::clamp(basePitch * pitch, 0.05f, 8.0f);
        if (setVolume != nullptr)
            setVolume(channel, targetVolume);
        if (setPitch != nullptr)
            setPitch(channel, targetPitch);

        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_channels.find(channel);
        if (it != g_channels.end()) {
            it->second.lastSetVolume = targetVolume;
            it->second.lastSetPitch = targetPitch;
        }
    } catch (...) {
        // Never let an exception escape into the game.
    }
}

void FmodTap::reapFinished() {
    const auto isPlaying = g_isPlaying.load(std::memory_order_acquire);
    if (isPlaying == nullptr)
        return;
    std::vector<void *> finished;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto it = g_channels.begin(); it != g_channels.end();) {
            bool playing = false;
            bool dead = false;
            try {
                dead = isPlaying(it->first, &playing) != 0 || !playing;
            } catch (...) {
                dead = false;
            }
            if (dead) {
                finished.push_back(it->first);
                it = g_channels.erase(it);
            } else {
                ++it;
            }
        }
    }
    // Detach outside g_mutex, so the registry lock and the channel-DSP lock never nest.
#ifdef SPP_FMOD_DSP_PROBE
    for (void *channel : finished)
        fmod_dsp_probe::detachChannel(channel, false);
#endif
}

std::uint64_t FmodTap::playSoundCalls() noexcept { return g_playCalls.load(std::memory_order_relaxed); }

std::uint64_t FmodTap::positionedSources() noexcept {
    return g_positioned.load(std::memory_order_relaxed);
}

std::uint64_t FmodTap::world3DCalls() noexcept { return g_world3D.load(std::memory_order_relaxed); }

std::uint64_t FmodTap::excludedCalls() noexcept { return g_excludedCalls.load(std::memory_order_relaxed); }

} // namespace spp_bedrock
