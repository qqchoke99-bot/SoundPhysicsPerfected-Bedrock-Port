#include "runtime/Engine.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>

#include <dlfcn.h>

#include <pl/Logger.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>
#include <pl/memory/Vtable.hpp>

#include "runtime/BedrockWorld.h"
#include "runtime/FmodTap.h"
#include "spp/acoustics/Doppler.hpp"
#include "spp/acoustics/ListenerRayTracer.hpp"
#include "spp/runtime/RuntimeGate.hpp"
#include "spp/runtime/SoundLifecycle.hpp"

namespace spp_bedrock {
namespace {

using spp::math::Vec3;

// ClientInstance::update(bool, bool) — 72-byte head, byte-identical on
// 1.26.60 and 1.26.62 (see research/BEDROCK_26_62_RE.md).
constexpr char kUpdateSignature[] =
    "E8 0F 19 FC FD 7B 01 A9 FC 6F 02 A9 FA 67 03 A9 F8 5F 04 A9 F6 57 05 A9 "
    "F4 4F 06 A9 FD 43 00 91 FF 03 13 D1 59 D0 3B D5 DA 1B 98 52 F5 03 02 2A "
    "28 17 40 F9 F4 03 01 2A F3 03 00 AA BA D5 BB 72 A8 03 1E F8 08 00 40 F9";

constexpr std::size_t kClientUpdateSlot = 24;
constexpr const char *kClientTypeInfo = "_ZTS14ClientInstance";
constexpr const char *kGameLibrary = "libminecraftpe.so";
constexpr std::uint64_t kTraceEveryFrames = 3;

using UpdateFn = std::uint64_t (*)(void *, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);

std::mutex g_configMutex;
ModConfig g_config;
std::atomic<bool> g_active{false};
std::atomic<bool> g_installed{false};
std::atomic<std::uint64_t> g_frames{0};
std::atomic<std::uint64_t> g_traces{0};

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

bool Engine::install() {
    if (g_installed.load(std::memory_order_acquire))
        return true;

    const auto vtableTarget =
        pl::memory::resolveVtableFunction(kClientTypeInfo, kClientUpdateSlot, kGameLibrary);
    const auto signatureTarget = pl::memory::resolveSignature(kUpdateSignature, kGameLibrary);
    logger().info("ClientInstance::update resolve: vtable=0x{:x} signature=0x{:x}", vtableTarget,
                  signatureTarget);

    if (vtableTarget == 0) {
        logger().error("SPP: ClientInstance vtable slot {} did not resolve; mod inactive", kClientUpdateSlot);
        return false;
    }
    if (signatureTarget != 0 && signatureTarget != vtableTarget) {
        logger().error("SPP: update signature (0x{:x}) disagrees with vtable slot (0x{:x}); refusing to hook",
                       signatureTarget, vtableTarget);
        return false;
    }

    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(vtableTarget), &info) == 0 || info.dli_fbase == nullptr) {
        logger().error("SPP: update target is not inside a mapped library; refusing to hook");
        return false;
    }
    const auto rva = vtableTarget - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
    const std::string version = versionFromPath(info.dli_fname);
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

std::uint64_t Engine::onFrame(void *clientInstance) noexcept {
    const std::uint64_t frame = g_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    if (frame % kTraceEveryFrames != 0)
        return 0;

    ModConfig config;
    {
        std::lock_guard<std::mutex> lock(g_configMutex);
        config = g_config;
    }
    if (!config.enabled)
        return 0;

    void *player = BedrockWorld::localPlayerForClient(clientInstance);
    if (player == nullptr)
        return 0;
    const auto eye = BedrockWorld::actorEyePosition(player);
    if (!eye)
        return 0;
    void *region = BedrockWorld::regionForClient(clientInstance);
    if (region == nullptr)
        return 0;

    BedrockWorld world(region);
    if (!world.valid())
        return 0;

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

    const auto channels = FmodTap::snapshot();
    std::vector<spp::runtime::SoundEmitter> emitters;
    emitters.reserve(channels.size());
    for (const auto &channel : channels) {
        if (!channel.hasPosition)
            continue;
        if (!channel.soundName.empty() &&
            spp::runtime::SoundLifecycle::matchesBlacklist(channel.soundName, sppConfig.soundBlacklist))
            continue;
        const Vec3 position{channel.x, channel.y, channel.z};
        if (!position.finite())
            continue;
        if (sppConfig.procRange != -1 &&
            position.distance(*eye) > static_cast<double>(sppConfig.procRange))
            continue;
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
    if (emitters.empty())
        return 0;

    const spp::acoustics::ListenerRayTracer tracer;
    const auto trace = tracer.trace(world, listener, emitters, sppConfig);
    g_traces.fetch_add(1, std::memory_order_relaxed);

    for (const auto &emitter : emitters) {
        const auto found = trace.emitters.find(emitter.id);
        if (found == trace.emitters.end())
            continue;
        const Vec3 emitterVelocity{0.0, 0.0, 0.0};
        const auto solution = spp::acoustics::ListenerRayTracer::playback(
            emitter, found->second.average, trace.raysHitSurface, listener, velocity, emitterVelocity, world,
            sppConfig);
        FmodTap::applyGainPitch(reinterpret_cast<void *>(static_cast<std::uintptr_t>(emitter.id)),
                                static_cast<float>(solution.gain), static_cast<float>(solution.pitch));
    }

    FmodTap::reapFinished();
    return 0;
}

} // namespace spp_bedrock
