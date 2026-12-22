#pragma once
#include <string>
#include <vector>

namespace spp::config {
enum class AttenuationType { InverseSquare, Linear, VercidiumInverseSquare, VercidiumLinear };
enum class DebugType { Off, Chat, ActionBar };
enum class LegacyReverb { Modern, Version140, Version100 };

// Defaults are transcribed from the supplied SPP Config.java (SPP 1.18.0 source).
struct SppConfig {
    int raysCast=200, raysBounced=3, maxRayLength=4, procRange=200;
    float volumeMultiplier=1.0f;
    int tickRate=10;
    bool permeation=true;
    double permeationStepSize=0.0625;
    bool useExplosionResistance=true;
    AttenuationType attenuationType=AttenuationType::VercidiumLinear;
    double maxBlocksPermeated=3.0, permeationAbsorption=0.4;
    bool barrierAsAir=true, disableFXOnUI=false;
    double bounceAbsorptionMultiplier=0.9;
    bool shortcutDirectionality=true;
    int maxSounds=100;
    DebugType debug=DebugType::Off;
    std::vector<std::string> soundBlacklist, soundTickBlacklist;

    bool reverb=true;
    DebugType reverbTuning=DebugType::Off;
    LegacyReverb legacyReverb=LegacyReverb::Modern;
    bool experimentalReverb=true;
    float globalReverbIntensity=2.0f, indoorBias=2.0f, outdoorBias=0.2f;
    float smallRoomEmphasis=1.0f, largeRoomEmphasis=1.0f;
    float distanceAttenuationLinear=0.0f, distanceAttenuationQuadratic=0.0f;
    float airAbsorptionRate=0.003f, minAirAbsorption=0.1f;
    float roomVolumeMultiplier=0.7f, surfaceAreaMultiplier=6.0f, roomComplexityDivisor=2.0f;
    float lateReverbDelayMultiplier=1.5f, soundSpeed=343.0f;
    float baseReverbGain=0.1f, reverbGainMultiplier=0.4f, maxOverallGain=1.0f;
    float sendFilterHfReduction=0.7f;
    float minDiffusion=0.3f, maxDiffusion=0.95f, minDensity=0.3f, densityRoomSizeFactor=100.0f;
    float dynamicAbsorptionLfFactor=3.0f, decayLfMultiplier=1.2f, outdoorHfLeak=0.7f;
    float echoTimeMultiplier=0.002f, echoDepthMultiplier=0.1f;
    float modulationTimeMultiplier=0.01f, modulationDepthMultiplier=0.1f;
    float baseHfReference=5000.0f, hfRoomSizeFactor=20.0f;
    float baseLfReference=250.0f, lfRoomSizeFactor=2.0f;
    float roomRolloffSizeFactor=50.0f, rt60SabineConstant=0.161f, minTotalAbsorption=0.1f;
    float diffusionComplexityWeight=1.0f, diffusionEnclosureWeight=1.0f, diffusionReverbWeight=1.0f;

    bool voicechatReverb=true, voicechatReverbSelf=false, voicechatMuffle=true, voicechatMuffleVolume=true;
    bool doppler=true;
    float dopplerStrength=1.0f, dopplerMaxSemitones=12.0f;
    int dopplerSmoothingMs=100;
    bool dopplerDebug=false;
};
} // namespace spp::config
