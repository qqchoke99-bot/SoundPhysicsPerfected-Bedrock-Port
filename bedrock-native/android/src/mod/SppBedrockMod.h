#pragma once

#include <atomic>
#include <optional>

#include "mod/Config.h"

#include <pl/Mod.hpp>

namespace spp_bedrock {

class SppBedrockMod {
  public:
    static SppBedrockMod &instance();

    SppBedrockMod();

    [[nodiscard]] ll::mod::NativeMod &getSelf() const { return mSelf; }

    bool load();
    bool enable();
    bool disable();
    bool unload();

  private:
    void startWatcher();
    void stopWatcher() noexcept;
    void watcherLoop();
    void registerMenu();
    void applyConfigToEngine();

    ll::mod::NativeMod &mSelf;
    ModConfig mConfig;
    std::optional<pl::config::ConfigFile<ModConfig>> mConfigFile;
    std::atomic<bool> mWatcherStop{false};
    bool mMenuRegistered = false;
};

} // namespace spp_bedrock
