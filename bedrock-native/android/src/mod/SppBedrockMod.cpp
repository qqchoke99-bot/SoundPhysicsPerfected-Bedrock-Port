#include "mod/SppBedrockMod.h"

#include <chrono>
#include <filesystem>
#include <thread>

#include <dlfcn.h>
#include <cstddef>

#include <pl/ModMenu.hpp>

#include "runtime/Engine.h"
#include "runtime/FmodTap.h"
#ifdef SPP_FMOD_DSP_PROBE
#include "runtime/FmodDspProbe.h"
#ifdef SPP_OPENAL_PROBE
#include "runtime/ChannelWetPath.h"
#endif
#endif

namespace spp_bedrock {
namespace {

constexpr const char *kGameLibrary = "libminecraftpe.so";
constexpr int kSettleDelayMs = 5000;

bool libraryMapped() {
    void *handle = dlopen(kGameLibrary, RTLD_NOW | RTLD_NOLOAD);
    if (handle == nullptr)
        return false;
    dlclose(handle);
    return true;
}

#ifdef SPP_OPENAL_PROBE
// EFX variant only. The probe is linked into the mod, so it runs in-process. It
// does not dlopen anything. A crash inside OpenAL would take the game down with it.
extern "C" int spp_openal_probe(char *report, std::size_t cap) noexcept;

void runOpenAlProbe(ll::mod::NativeMod &self) {
    char report[1024] = {};
    const int rc = spp_openal_probe(report, sizeof report);
    self.getLogger().info("OpenAL probe rc={}\n{}", rc, static_cast<const char *>(report));
}
#endif

} // namespace

SppBedrockMod &SppBedrockMod::instance() {
    static SppBedrockMod instance;
    return instance;
}

SppBedrockMod::SppBedrockMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool SppBedrockMod::load() {
    auto &self = getSelf();
    self.getLogger().info("Loading Sound Physics Perfected — Bedrock 0.1.0 (target: Minecraft 1.26.62.1)");

    std::error_code ec;
    std::filesystem::create_directories(self.getDataDir(), ec);
    std::filesystem::create_directories(self.getConfigDir(), ec);

    mConfigFile.emplace();
    if (!mConfigFile->load()) {
        self.getLogger().warn("Failed to load typed config; using defaults");
        mConfig = ModConfig{};
    } else {
        mConfig = mConfigFile->value();
    }
    applyConfigToEngine();
    registerMenu();

    self.getLogger().info("Loaded {} from {}", self.getName(), self.getModDir().string());
#ifdef SPP_OPENAL_PROBE
    runOpenAlProbe(self);
#endif
    return true;
}

bool SppBedrockMod::enable() {
    getSelf().getLogger().debug("Enabling...");
#ifdef SPP_FMOD_DSP_PROBE
    spp_bedrock::fmod_dsp_probe::resume();
#endif
    bool wetStarted = false;
#ifdef SPP_OPENAL_PROBE
    // The EFX build always requests the wet path. The persisted efxChannelWetPath
    // value was read here before, and a saved false (device log: requested=false)
    // kept the wet path off, so the saved value is no longer read.
    constexpr bool wetRequested = true;
    if (wetRequested)
        wetStarted = spp_bedrock::wetpath::start(48000);
    getSelf().getLogger().info("Channel wet path: requested={} started={} (forced in EFX build)",
                               wetRequested, wetStarted);
    if (wetRequested && !wetStarted)
        getSelf().getLogger().warn("Channel wet path failed to start; 3D channels stay on FMOD dry");
#endif
#ifdef SPP_FMOD_DSP_PROBE
    // Per-channel DSPs are attached only while the wet path runs. A pass-through
    // with no consumer changes the game's channels for no benefit.
    spp_bedrock::fmod_dsp_probe::setChannelTapEnabled(wetStarted);
#endif
    (void)wetStarted;
    startWatcher();
    return true;
}

bool SppBedrockMod::disable() {
    getSelf().getLogger().debug("Disabling...");
    stopWatcher();
    Engine::setActive(false);
    Engine::uninstall();
#ifdef SPP_OPENAL_PROBE
    spp_bedrock::wetpath::stop();
#endif
#ifdef SPP_FMOD_DSP_PROBE
    spp_bedrock::fmod_dsp_probe::shutdown();
#endif
    FmodTap::uninstall();
    return true;
}

bool SppBedrockMod::unload() {
    getSelf().getLogger().debug("Unloading...");
    stopWatcher();
    Engine::setActive(false);
    Engine::uninstall();
#ifdef SPP_OPENAL_PROBE
    spp_bedrock::wetpath::stop();
#endif
#ifdef SPP_FMOD_DSP_PROBE
    spp_bedrock::fmod_dsp_probe::shutdown();
#endif
    FmodTap::uninstall();
    mConfigFile.reset();
    return true;
}

void SppBedrockMod::applyConfigToEngine() {
    Engine::setConfig(mConfig);
    Engine::setActive(mConfig.enabled);
}

void SppBedrockMod::registerMenu() {
    if (mMenuRegistered)
        return;
    auto &self = getSelf();
    const bool ok = pl::modmenu::ModuleBuilder("spp_bedrock.main", "Sound Physics Perfected")
                        .description("Ray-traced sound occlusion, permeation and Doppler for Bedrock. "
                                     "Target: Minecraft 1.26.62.1 (arm64-v8a).")
                        .defaultEnabled(mConfig.enabled)
                        .onToggle([this](std::string_view, bool on) {
                            mConfig.enabled = on;
                            applyConfigToEngine();
                        })
                        .onConfigChanged([this](std::string_view, std::string_view key, std::string_view value) {
                            try {
                                if (key == "raysCast")
                                    mConfig.raysCast = std::stoi(std::string(value));
                                else if (key == "raysBounced")
                                    mConfig.raysBounced = std::stoi(std::string(value));
                                else if (key == "maxRayLength")
                                    mConfig.maxRayLength = std::stoi(std::string(value));
                                else if (key == "procRange")
                                    mConfig.procRange = std::stoi(std::string(value));
                                else if (key == "volumeMultiplier")
                                    mConfig.volumeMultiplier = std::stof(std::string(value));
                                else if (key == "permeation")
                                    mConfig.permeation = (value == "true" || value == "1");
                                else if (key == "doppler")
                                    mConfig.doppler = (value == "true" || value == "1");
                                else if (key == "reverb")
                                    mConfig.reverb = (value == "true" || value == "1");
                                applyConfigToEngine();
                            } catch (...) {
                                // Menu values are strings; ignore malformed input.
                            }
                        })
                        .config("raysCast", "Rays Cast", pl::modmenu::ConfigType::SliderInt, "200", "0", "2000")
                        .config("raysBounced", "Rays Bounced", pl::modmenu::ConfigType::SliderInt, "3", "0", "8")
                        .config("maxRayLength", "Max Ray Length (chunks)",
                                pl::modmenu::ConfigType::SliderInt, "4", "1", "16")
                        .config("procRange", "Process Range (blocks)", pl::modmenu::ConfigType::SliderInt, "200",
                                "-1", "512")
                        .config("volumeMultiplier", "Volume Multiplier",
                                pl::modmenu::ConfigType::SliderFloat, "1.0", "0.0", "4.0")
                        .config("permeation", "Permeation", pl::modmenu::ConfigType::Toggle, "true", "", "")
                        .config("doppler", "Doppler", pl::modmenu::ConfigType::Toggle, "true", "", "")
                        .config("reverb", "Reverb", pl::modmenu::ConfigType::Toggle, "true", "", "")
                        .registerModule();
    mMenuRegistered = ok;
    if (!ok)
        self.getLogger().warn("Mod Menu module registration returned false (see preloader log)");
}

void SppBedrockMod::startWatcher() {
    mWatcherStop.store(false, std::memory_order_release);
    std::thread([this] { watcherLoop(); }).detach();
}

void SppBedrockMod::stopWatcher() noexcept { mWatcherStop.store(true, std::memory_order_release); }

void SppBedrockMod::watcherLoop() {
    auto &self = getSelf();
    self.getLogger().info("Watcher: waiting for {} to be mapped", kGameLibrary);

    // Phase 1: wait for the game library to be mapped.
    bool mapped = false;
    for (int i = 0; i < 12000; ++i) {
        if (mWatcherStop.load(std::memory_order_acquire))
            return;
        if (libraryMapped()) {
            mapped = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(i < 6000 ? 1 : 50));
    }
    if (!mapped) {
        self.getLogger().error("Watcher: timed out waiting for {}; mod inactive", kGameLibrary);
        return;
    }
    self.getLogger().info("Watcher: {} mapped, settling", kGameLibrary);

    // Phase 2: let the linker finish relocations and the game finish its own
    // early initialisation before touching anything.
    for (int waited = 0; waited < kSettleDelayMs; waited += 100) {
        if (mWatcherStop.load(std::memory_order_acquire))
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // Phase 3: resolve and install.
    if (mWatcherStop.load(std::memory_order_acquire))
        return;
    if (!Engine::install()) {
        self.getLogger().error("Watcher: engine attach failed; mod inactive");
        return;
    }
    if (!FmodTap::install()) {
        self.getLogger().warn("Watcher: FMOD tap unavailable (libfmod.so not mapped yet or symbols missing); "
                              "engine hook is live but no sources will be processed");
    } else {
        self.getLogger().info("Watcher: FMOD tap installed (playSoundCalls={}, positioned={})",
                              FmodTap::playSoundCalls(), FmodTap::positionedSources());
    }
    Engine::setActive(mConfig.enabled);
    self.getLogger().info("Watcher: SPP active (frames={}, traces={})", Engine::frameCount(),
                          Engine::traceCount());

    // Periodic status so a stalled frame hook or an empty FMOD tap is visible in
    // logcat over time, not just at install.
    // Polls once per second so the EFX-only DSP probe attaches soon after the
    // first game sound. The status logs still run every 30 seconds.
    for (int second = 1; !mWatcherStop.load(std::memory_order_acquire); ++second) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (mWatcherStop.load(std::memory_order_acquire))
            break;
#ifdef SPP_FMOD_DSP_PROBE
        if (spp_bedrock::fmod_dsp_probe::tick())
            self.getLogger().info("{}", spp_bedrock::fmod_dsp_probe::statusLine());
#endif
        if (second % 30 != 0)
            continue;
        self.getLogger().info(
            "Status: frames={} traces={} playSoundCalls={} world3D={} excluded={} positioned={}",
            Engine::frameCount(), Engine::traceCount(), FmodTap::playSoundCalls(), FmodTap::world3DCalls(),
            FmodTap::excludedCalls(), FmodTap::positionedSources());
        using Stage = Engine::Stage;
        self.getLogger().info(
            "Trace stages: cfgOff={} noPlayer={} noEye={} noRegion={} noWorld={} noEmitters={} traced={}",
            Engine::stageCount(Stage::ConfigOff), Engine::stageCount(Stage::NoPlayer),
            Engine::stageCount(Stage::NoEye), Engine::stageCount(Stage::NoRegion),
            Engine::stageCount(Stage::NoWorld), Engine::stageCount(Stage::NoEmitters),
            Engine::stageCount(Stage::Traced));
        self.getLogger().info(
            "Emitter filters: noPos={} blacklist={} outOfRange={} nonFinite={}",
            Engine::stageCount(Stage::EmitterNoPosition), Engine::stageCount(Stage::EmitterBlacklisted),
            Engine::stageCount(Stage::EmitterOutOfRange), Engine::stageCount(Stage::EmitterNonFinite));
        self.getLogger().info(
            "Player lookup: noGetter={} threw={} null={} sameAsClient={} unreadable={} traceUs(last={} max={})",
            Engine::stageCount(Stage::PlayerNoGetter), Engine::stageCount(Stage::PlayerCallThrew),
            Engine::stageCount(Stage::PlayerNull), Engine::stageCount(Stage::PlayerSameAsClient),
            Engine::stageCount(Stage::PlayerUnreadable), Engine::lastTraceMicros(), Engine::maxTraceMicros());
#ifdef SPP_FMOD_DSP_PROBE
        self.getLogger().info("{}", spp_bedrock::fmod_dsp_probe::statusLine());
        self.getLogger().info("{}", spp_bedrock::fmod_dsp_probe::channelStatusLine());
#endif
#ifdef SPP_OPENAL_PROBE
        self.getLogger().info("{}", spp_bedrock::wetpath::statusLine());
#endif
    }
}

} // namespace spp_bedrock
