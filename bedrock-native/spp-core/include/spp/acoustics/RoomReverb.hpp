#pragma once
#include "spp/config/SppConfig.hpp"
#include <optional>
#include <string>

namespace spp::acoustics {
struct ReverbTelemetry {
    double wallDistanceSum=0.0, wallDistanceSamples=0.0;
    double reverbStrengthHits=0.0, reverbSamples=0.0, weightedReverbStrengthSum=0.0;
    double outdoorLeakHits=0.0, outdoorSamples=0.0;
    double surfaceAbsorptionWeighted=0.0, surfaceSamples=0.0;
    double earlyReflectionStrengthSum=0.0, lateReflectionStrengthSum=0.0;
    int earlyReflectionCount=0, lateReflectionCount=0;
};
struct EnhancedReverbData {
    double rt60=0.0, earlyReflectionDelay=0.0, lateReflectionStrength=0.0;
    double roomRadius=0.0, absorption=0.05;
    std::string acousticProfile="generic_room";
    bool isIndoors=false;
};
struct MuffleFilterParameters { float gain=1.0f, gainHF=1.0f; };
struct LegacyReverbParameters {
    float density=0.3f, gain=0.05f, gainHF=0.05f, diffusion=0.3f;
    float decayTime=0.1f, decayHFRatio=0.5f;
    float reflectionsGain=0.0f, reflectionsDelay=0.005f;
    float lateReverbGain=0.0f, lateReverbDelay=0.01f;
    float airAbsorptionGainHF=0.95f, roomRolloff=0.4f;
    float sendFilterGain=0.05f, sendFilterGainHF=1.0f;
    bool disableAutomaticSendGain=false;
    bool attachAuxiliarySend=true;
};
struct EaxReverbParameters {
    float density=0.3f, diffusion=0.3f, gain=0.0f, gainHF=0.1f, gainLF=1.0f;
    float decayTime=0.1f, decayHFRatio=0.1f, decayLFRatio=0.1f;
    float reflectionsGain=0.0f, reflectionsDelay=0.001f;
    float lateReverbGain=0.0f, lateReverbDelay=0.005f;
    float airAbsorptionGainHF=0.892f, roomRolloff=0.0f;
    float echoTime=0.075f, echoDepth=0.0f;
    float modulationTime=0.04f, modulationDepth=0.0f;
    float hfReference=1000.0f, lfReference=20.0f;
    float sendFilterGain=0.0f, sendFilterGainHF=0.0f;
};
std::optional<EnhancedReverbData> enhancedReverb(const ReverbTelemetry& telemetry,
                                                 const config::SppConfig& cfg);
std::optional<EaxReverbParameters> eaxReverbParameters(const ReverbTelemetry& telemetry,
                                                       const config::SppConfig& cfg);
std::optional<LegacyReverbParameters> legacyReverbParameters(const ReverbTelemetry& telemetry,
                                                              config::LegacyReverb mode);
MuffleFilterParameters directMuffleFilter(double muffleStrength);
} // namespace spp::acoustics
