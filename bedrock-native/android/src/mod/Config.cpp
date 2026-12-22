#include "mod/Config.h"

#include <algorithm>

namespace spp_bedrock {

spp::config::SppConfig toSppConfig(const ModConfig &config) {
    spp::config::SppConfig spp;
    spp.raysCast = std::clamp(config.raysCast, 0, 2000);
    spp.raysBounced = std::clamp(config.raysBounced, 0, 8);
    spp.maxRayLength = std::clamp(config.maxRayLength, 1, 16);
    spp.procRange = config.procRange;
    spp.volumeMultiplier = config.volumeMultiplier;
    spp.tickRate = std::clamp(config.tickRate, 0, 40);
    spp.permeation = config.permeation;
    spp.attenuationType = static_cast<spp::config::AttenuationType>(
        std::clamp(config.attenuationType, 0, 3));
    spp.barrierAsAir = config.barrierAsAir;
    spp.useExplosionResistance = config.useExplosionResistance;
    spp.shortcutDirectionality = config.shortcutDirectionality;
    spp.reverb = config.reverb;
    spp.doppler = config.doppler;
    spp.debug = static_cast<spp::config::DebugType>(std::clamp(config.debug, 0, 2));
    spp.soundBlacklist = config.soundBlacklist;
    spp.soundTickBlacklist = config.soundTickBlacklist;
    return spp;
}

nlohmann::json makeDefaultConfigJson() { return pl::config::defaultJson(ModConfig{}); }

nlohmann::json makeConfigSchemaJson() { return pl::config::schema(ModConfig{}); }

} // namespace spp_bedrock
