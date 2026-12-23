#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <pl/Config.hpp>

#include "spp/config/SppConfig.hpp"

namespace spp_bedrock {

// User-facing subset of SPP's 72 settings. Every field here maps 1:1 onto
// spp::config::SppConfig; the remaining SPP settings keep their Java defaults
// (see toSppConfig). Defaults below are transcribed from SPP Config.java.
struct ModConfig {
    int version = 1;
    bool enabled = true;
    int raysCast = 200;
    int raysBounced = 3;
    int maxRayLength = 4; // chunks
    int procRange = 200; // blocks, -1 = unlimited
    float volumeMultiplier = 1.0f;
    int tickRate = 10;
    bool permeation = true;
    int attenuationType = 3; // spp::config::AttenuationType::VercidiumLinear
    bool barrierAsAir = true;
    bool useExplosionResistance = true;
    bool shortcutDirectionality = true;
    bool reverb = true;
    // Kill switch for the per-channel OpenAL wet path. On in the EFX test build,
    // off in the shipped build. Read when the mod is enabled.
#ifdef SPP_OPENAL_PROBE
    bool efxChannelWetPath = true;
#else
    bool efxChannelWetPath = false;
#endif
    bool doppler = true;
    int debug = 0; // spp::config::DebugType
    std::vector<std::string> soundBlacklist;
    std::vector<std::string> soundTickBlacklist;
};

spp::config::SppConfig toSppConfig(const ModConfig &config);

nlohmann::json makeDefaultConfigJson();
nlohmann::json makeConfigSchemaJson();

} // namespace spp_bedrock

template <> struct pl::config::Schema<spp_bedrock::ModConfig> {
    static constexpr std::string_view title = "Sound Physics Perfected — Bedrock";
    static constexpr std::string_view description =
        "SPP ray-traced audio settings. Defaults match the Java SPP mod.";

    static constexpr FieldSchema field(std::string_view name) {
        if (name == "version")
            return {.title = "Version", .readOnly = true};
        if (name == "enabled")
            return {.title = "Enabled", .description = "Master switch for SPP audio processing."};
        if (name == "raysCast")
            return {.title = "Rays Cast", .description = "Listener-origin Fibonacci ray count per trace.",
                    .minimum = 0, .maximum = 2000};
        if (name == "raysBounced")
            return {.title = "Rays Bounced", .description = "Reflection bounces per ray.",
                    .minimum = 0, .maximum = 8};
        if (name == "maxRayLength")
            return {.title = "Max Ray Length", .description = "Ray segment length in chunks (16 blocks each).",
                    .minimum = 1, .maximum = 16};
        if (name == "procRange")
            return {.title = "Process Range", .description = "Sounds farther than this (blocks) are left to vanilla. -1 disables.",
                    .minimum = -1, .maximum = 512};
        if (name == "volumeMultiplier")
            return {.title = "Volume Multiplier", .minimum = 0.0f, .maximum = 4.0f};
        if (name == "tickRate")
            return {.title = "Tick Rate", .description = "SPP wrapper update cadence (kept for parity).",
                    .minimum = 0, .maximum = 40};
        if (name == "permeation")
            return {.title = "Permeation", .description = "Enable red-ray permeation (sound through blocks)."};
        if (name == "attenuationType")
            return {.title = "Attenuation Type",
                    .description = "0 InverseSquare, 1 Linear, 2 VercidiumInverseSquare, 3 VercidiumLinear.",
                    .minimum = 0, .maximum = 3};
        if (name == "barrierAsAir")
            return {.title = "Barrier As Air", .description = "Treat barrier blocks as air for raycasts."};
        if (name == "useExplosionResistance")
            return {.title = "Use Explosion Resistance",
                    .description = "Weight permeation by block explosion resistance."};
        if (name == "shortcutDirectionality")
            return {.title = "Shortcut Directionality",
                    .description = "Snap to true position when line of sight is clear."};
        if (name == "reverb")
            return {.title = "Reverb", .description = "Room reverb telemetry (DSP output pending in 0.1.0)."};
        if (name == "efxChannelWetPath")
            return {.title = "Channel wet path", .description = "Renders reverb through OpenAL per 3D channel. On in the EFX build, off in the shipped build. Read when the mod is enabled."};
        if (name == "doppler")
            return {.title = "Doppler", .description = "Pitch shift for moving sounds."};
        if (name == "debug")
            return {.title = "Debug", .description = "0 Off, 1 Chat, 2 ActionBar.", .minimum = 0, .maximum = 2};
        if (name == "soundBlacklist")
            return {.title = "Sound Blacklist", .description = "Substrings; matching sounds bypass SPP."};
        if (name == "soundTickBlacklist")
            return {.title = "Sound Tick Blacklist", .description = "Substrings; matching sounds bypass SPP."};
        return {};
    }
};
