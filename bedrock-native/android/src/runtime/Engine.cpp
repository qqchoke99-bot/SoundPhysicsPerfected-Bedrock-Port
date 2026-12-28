#include "runtime/Engine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>

#include <dlfcn.h>
#include <link.h>
#include <sys/types.h>

#include <pl/Logger.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

#include "runtime/BedrockWorld.h"
#include "runtime/LiveRtti.hpp"
#include "runtime/FmodTap.h"
#ifdef SPP_OPENAL_PROBE
#include "runtime/ChannelWetPath.h"
#endif
#include "spp/acoustics/Doppler.hpp"
#include "spp/acoustics/ListenerRayTracer.hpp"
#include "spp/acoustics/RoomReverb.hpp"
#include <utility>
#include <vector>
#include "spp/runtime/RuntimeGate.hpp"
#include "spp/runtime/SoundLifecycle.hpp"

namespace spp_bedrock {
namespace {

using spp::math::Vec3;

// ClientInstance::update(bool, bool) — 1.26.62.1 (libminecraftpe.so, build id
// c60fa329...). The 72-byte head matches only while the prologue is unpatched;
// other preload mods rewrite that page at runtime (rwx), so the tail from +0x10
// is also checked. The tail is unique in the pristine binary (verified offline).
constexpr char kUpdateSignature[] =
    "E8 0F 19 FC FD 7B 01 A9 FC 6F 02 A9 FA 67 03 A9 F8 5F 04 A9 F6 57 05 A9 "
    "F4 4F 06 A9 FD 43 00 91 FF 03 13 D1 59 D0 3B D5 DA 1B 98 52 F5 03 02 2A "
    "28 17 40 F9 F4 03 01 2A F3 03 00 AA BA D5 BB 72 A8 03 1E F8 08 00 40 F9";
constexpr char kUpdateSignatureTail[] =
    "F8 5F 04 A9 F6 57 05 A9 F4 4F 06 A9 FD 43 00 91 FF 03 13 D1 59 D0 3B D5 "
    "DA 1B 98 52 F5 03 02 2A 28 17 40 F9 F4 03 01 2A F3 03 00 AA BA D5 BB 72 "
    "A8 03 1E F8 08 00 40 F9";
constexpr std::uintptr_t kUpdateSignatureTailOffset = 0x10;

constexpr std::size_t kClientUpdateSlot = 24;
// Itanium source name of the class; the RTTI walk looks for "_ZTS" + this.
constexpr std::string_view kClientClassName = "14ClientInstance";
constexpr const char *kGameLibrary = "libminecraftpe.so";
constexpr std::uint64_t kTraceEveryFrames = 3;

using UpdateFn = std::uint64_t (*)(void *, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);

std::mutex g_configMutex;
ModConfig g_config;
std::atomic<bool> g_active{false};
std::atomic<bool> g_installed{false};
std::atomic<std::uint64_t> g_frames{0};
std::atomic<std::uint64_t> g_traces{0};
std::array<std::atomic<std::uint64_t>, static_cast<std::size_t>(Engine::Stage::Count)> g_stages{};
std::atomic<std::uint64_t> g_lastTraceMicros{0};
std::atomic<std::uint64_t> g_maxTraceMicros{0};

void bump(Engine::Stage stage) noexcept {
    g_stages[static_cast<std::size_t>(stage)].fetch_add(1, std::memory_order_relaxed);
}

void *g_updateTarget = nullptr;
void *g_updateOriginal = nullptr;

pl::log::Logger &logger() { return pl::log::Logger::getOrCreate("Sound Physics Perfected — Bedrock"); }

std::string versionFromPath(const char *path) {
    if (path == nullptr)
        return {};
    const std::string full(path);
    const std::string marker = "Minecraft_";
    const auto at = full.find(marker);
    if (at == std::string::npos)
        return {};
    const auto begin = at + marker.size();
    const auto end = full.find('/', begin);
    return full.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

std::uint64_t updateDetour(void *self, std::uint64_t a, std::uint64_t b, std::uint64_t c,
                           std::uint64_t d) noexcept {
    const auto original = reinterpret_cast<UpdateFn>(g_updateOriginal);
    if (original == nullptr)
        return 0;
    const std::uint64_t result = original(self, a, b, c, d);
    if (g_active.load(std::memory_order_acquire)) {
        try {
            Engine::onFrame(self);
        } catch (...) {
            // Never let an exception escape into the game loop.
        }
    }
    return result;
}

} // namespace

namespace {

struct GameModule {
    std::uintptr_t base = 0;
    std::string path;
};

int findGameModule(dl_phdr_info *info, std::size_t, void *data) {
    auto *out = static_cast<GameModule *>(data);
    if (info->dlpi_name == nullptr)
        return 0;
    const std::string_view path(info->dlpi_name);
    constexpr std::string_view kSuffix = "libminecraftpe.so";
    if (path.size() < kSuffix.size() || path.substr(path.size() - kSuffix.size()) != kSuffix)
        return 0;
    out->base = static_cast<std::uintptr_t>(info->dlpi_addr); // load bias == VA 0 of the image
    out->path.assign(path);
    return 1; // stop iterating
}

struct FileReader {
    std::FILE *file;
};

bool readFileAt(void *ctx, std::uint64_t off, void *dst, std::size_t n) {
    auto *reader = static_cast<FileReader *>(ctx);
    if (fseeko(reader->file, static_cast<off_t>(off), SEEK_SET) != 0)
        return false;
    return std::fread(dst, 1, n, reader->file) == n;
}

} // namespace

bool Engine::install() {
    if (g_installed.load(std::memory_order_acquire))
        return true;

    GameModule module;
    if (dl_iterate_phdr(findGameModule, &module) == 0 || module.base == 0) {
        logger().error("SPP: {} is not loaded; mod inactive", kGameLibrary);
        return false;
    }

    // Section addresses come from the on-disk ELF section table; the walk runs
    // on the live, relocated image at the load base. This avoids the preloader's
    // GlossGetLibSection path, whose behavior on device is unverified.
    live::SectionTable sections{};
    if (std::FILE *file = std::fopen(module.path.c_str(), "rb")) {
        FileReader reader{file};
        const bool ok = live::readSectionTable(readFileAt, &reader, sections);
        std::fclose(file);
        if (!ok) {
            logger().error("SPP: could not read ELF sections of {}; mod inactive", module.path);
            return false;
        }
    } else {
        logger().error("SPP: could not open {}; mod inactive", module.path);
        return false;
    }

    const auto vtableTarget =
        static_cast<std::uintptr_t>(live::resolvePrimaryVtableSlot(module.base, sections, kClientClassName, kClientUpdateSlot));
    const auto headTarget = pl::memory::resolveSignature(kUpdateSignature, kGameLibrary);
    const auto tailHit = pl::memory::resolveSignature(kUpdateSignatureTail, kGameLibrary);
    const std::uintptr_t tailTarget = tailHit != 0 ? tailHit - kUpdateSignatureTailOffset : 0;
    const std::uintptr_t signatureTarget = headTarget != 0 ? headTarget : tailTarget;
    logger().info("ClientInstance::update resolve: vtable=0x{:x} signature=0x{:x} (head=0x{:x} tail=0x{:x})",
                  vtableTarget, signatureTarget, headTarget, tailTarget);

    if (vtableTarget == 0) {
        logger().error("SPP: ClientInstance vtable slot {} did not resolve; mod inactive", kClientUpdateSlot);
        return false;
    }
    if (signatureTarget != 0 && signatureTarget != vtableTarget) {
        logger().error("SPP: update signature (0x{:x}) disagrees with vtable slot (0x{:x}); refusing to hook",
                       signatureTarget, vtableTarget);
        return false;
    }
    if (headTarget != 0 && tailTarget != 0 && headTarget != tailTarget) {
        logger().error("SPP: update signature head and tail disagree; refusing to hook");
        return false;
    }

    if (vtableTarget < module.base) {
        logger().error("SPP: update target is outside the game library; refusing to hook");
        return false;
    }
    const auto rva = vtableTarget - module.base;
    const std::string version = versionFromPath(module.path.c_str());
    logger().info("SPP: update target RVA=0x{:x} version={}", rva,
                  version.empty() ? std::string("<unknown>") : version);

    const bool versionOk = version.empty() || spp::runtime::acceptsRuntime(version, rva);
    if (!versionOk || rva != spp::runtime::kTargetClientInstanceUpdateRva) {
        logger().error("SPP: runtime gate rejected this build (RVA=0x{:x}, expected 0x{:x}); mod inactive", rva,
                       spp::runtime::kTargetClientInstanceUpdateRva);
        return false;
    }

    g_updateTarget = reinterpret_cast<void *>(vtableTarget);
    if (pl::memory::hook(g_updateTarget, reinterpret_cast<void *>(&updateDetour), &g_updateOriginal) != 0) {
        logger().error("SPP: failed to install ClientInstance::update hook");
        g_updateTarget = nullptr;
        return false;
    }
    g_installed.store(true, std::memory_order_release);
    logger().info("SPP: ClientInstance::update hook installed at RVA 0x{:x}", rva);
    return true;
}

void Engine::uninstall() noexcept {
    if (!g_installed.exchange(false, std::memory_order_acq_rel))
        return;
    g_active.store(false, std::memory_order_release);
    if (g_updateTarget != nullptr)
        pl::memory::unhook(g_updateTarget, reinterpret_cast<void *>(&updateDetour));
    g_updateTarget = nullptr;
    g_updateOriginal = nullptr;
}

bool Engine::installed() noexcept { return g_installed.load(std::memory_order_acquire); }

void Engine::setConfig(const ModConfig &config) {
    std::lock_guard<std::mutex> lock(g_configMutex);
    g_config = config;
}

void Engine::setActive(bool active) noexcept { g_active.store(active, std::memory_order_release); }

std::uint64_t Engine::frameCount() noexcept { return g_frames.load(std::memory_order_relaxed); }

std::uint64_t Engine::traceCount() noexcept { return g_traces.load(std::memory_order_relaxed); }

std::uint64_t Engine::stageCount(Stage stage) noexcept {
    return g_stages[static_cast<std::size_t>(stage)].load(std::memory_order_relaxed);
}

std::uint64_t Engine::lastTraceMicros() noexcept { return g_lastTraceMicros.load(std::memory_order_relaxed); }

std::uint64_t Engine::maxTraceMicros() noexcept { return g_maxTraceMicros.load(std::memory_order_relaxed); }

std::uint64_t Engine::onFrame(void *clientInstance) noexcept {
    const std::uint64_t frame = g_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    if (frame % kTraceEveryFrames != 0)
        return 0;

    ModConfig config;
    {
        std::lock_guard<std::mutex> lock(g_configMutex);
        config = g_config;
    }
    if (!config.enabled) {
        bump(Stage::ConfigOff);
        return 0;
    }

    void *player = nullptr;
    const auto lookup = BedrockWorld::lookupLocalPlayer(clientInstance, &player);
    if (lookup != BedrockWorld::PlayerLookup::Ok) {
        bump(Stage::NoPlayer);
        switch (lookup) {
        case BedrockWorld::PlayerLookup::NoGetter:
            bump(Stage::PlayerNoGetter);
            break;
        case BedrockWorld::PlayerLookup::CallThrew:
            bump(Stage::PlayerCallThrew);
            break;
        case BedrockWorld::PlayerLookup::Null:
            bump(Stage::PlayerNull);
            break;
        case BedrockWorld::PlayerLookup::SameAsClient:
            bump(Stage::PlayerSameAsClient);
            break;
        case BedrockWorld::PlayerLookup::Unreadable:
            bump(Stage::PlayerUnreadable);
            break;
        case BedrockWorld::PlayerLookup::Ok:
            break;
        }
        return 0;
    }
    const auto eye = BedrockWorld::actorEyePosition(player);
    if (!eye) {
        bump(Stage::NoEye);
        return 0;
    }
    void *region = BedrockWorld::regionForClient(clientInstance);
    if (region == nullptr) {
        bump(Stage::NoRegion);
        return 0;
    }

    BedrockWorld world(region);
    if (!world.valid()) {
        bump(Stage::NoWorld);
        return 0;
    }

    const spp::config::SppConfig sppConfig = toSppConfig(config);

    // Listener velocity (blocks/second), smoothed like DopplerHelper.
    static thread_local Vec3 lastEye{};
    static thread_local Vec3 listenerVelocity{};
    static thread_local bool haveLastEye = false;
    Vec3 velocity{};
    if (haveLastEye) {
        const Vec3 instant = (*eye - lastEye) * 20.0;
        const double speed = instant.length();
        const Vec3 clamped = (std::isfinite(speed) && speed <= 200.0) ? instant : Vec3{};
        listenerVelocity = listenerVelocity * 0.8 + clamped * 0.2;
        velocity = listenerVelocity;
    }
    lastEye = *eye;
    haveLastEye = true;

    spp::acoustics::ListenerState listener;
    listener.eyePosition = *eye;
    listener.playerPosition = *eye - Vec3{0.0, 1.62, 0.0};
    listener.boundsCenter = *eye - Vec3{0.0, 0.81, 0.0};

    const auto traceStart = std::chrono::steady_clock::now();
    const auto channels = FmodTap::snapshot();
    std::vector<spp::runtime::SoundEmitter> emitters;
    emitters.reserve(channels.size());
    for (const auto &channel : channels) {
        if (!channel.hasPosition) {
            bump(Stage::EmitterNoPosition);
            continue;
        }
        if (!channel.soundName.empty() &&
            spp::runtime::SoundLifecycle::matchesBlacklist(channel.soundName, sppConfig.soundBlacklist)) {
            bump(Stage::EmitterBlacklisted);
            continue;
        }
        const Vec3 position{channel.x, channel.y, channel.z};
        if (!position.finite()) {
            bump(Stage::EmitterNonFinite);
            continue;
        }
        if (sppConfig.procRange != -1 &&
            position.distance(*eye) > static_cast<double>(sppConfig.procRange)) {
            bump(Stage::EmitterOutOfRange);
            continue;
        }
        spp::runtime::SoundEmitter emitter;
        emitter.id = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(channel.channel));
        emitter.position = position;
        emitter.volume = channel.baseVolume;
        emitter.pitch = channel.basePitch;
        emitter.tickable = false;
        emitter.permeated = false;
        emitter.relative = false;
        emitter.masterCategory = false;
        emitters.push_back(emitter);
    }
    if (emitters.empty()) {
        bump(Stage::NoEmitters);
        return 0;
    }

    const spp::acoustics::ListenerRayTracer tracer;
    const auto trace = tracer.trace(world, listener, emitters, sppConfig);
    g_traces.fetch_add(1, std::memory_order_relaxed);
    bump(Stage::Traced);

#ifdef SPP_OPENAL_PROBE
    // Wet path (kill switch: efxChannelWetPath). Collected per channel, applied once below.
    const bool wetOn = spp_bedrock::wetpath::running();
    std::vector<std::pair<void *, float>> wetMuffles;
    if (wetOn)
        wetMuffles.reserve(emitters.size());
#endif
    for (const auto &emitter : emitters) {
        const auto found = trace.emitters.find(emitter.id);
        if (found == trace.emitters.end())
            continue;
        const Vec3 emitterVelocity{0.0, 0.0, 0.0};
        const auto solution = spp::acoustics::ListenerRayTracer::playback(
            emitter, found->second.average, trace.raysHitSurface, listener, velocity, emitterVelocity, world,
            sppConfig);
        void *const channelPtr = reinterpret_cast<void *>(static_cast<std::uintptr_t>(emitter.id));
        FmodTap::applyGainPitch(channelPtr, static_cast<float>(solution.gain), static_cast<float>(solution.pitch));
#ifdef SPP_OPENAL_PROBE
        if (wetOn)
            wetMuffles.emplace_back(channelPtr, static_cast<float>(solution.muffle));
#endif
    }
#ifdef SPP_OPENAL_PROBE
    if (wetOn)
        spp_bedrock::wetpath::applyFrame(spp::acoustics::eaxReverbParameters(trace.reverb, sppConfig), wetMuffles);
#endif

    FmodTap::reapFinished();
    const auto micros = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - traceStart).count());
    g_lastTraceMicros.store(micros, std::memory_order_relaxed);
    if (micros > g_maxTraceMicros.load(std::memory_order_relaxed))
        g_maxTraceMicros.store(micros, std::memory_order_relaxed);
    return 0;
}

} // namespace spp_bedrock
