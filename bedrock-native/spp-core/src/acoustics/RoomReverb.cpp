#include "spp/acoustics/RoomReverb.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace spp::acoustics {
namespace {
constexpr float kMinWall=0.5f,kMaxWall=200.0f,kMinRt=0.1f,kMaxRt=10.0f;
constexpr float kMinCalcRt=0.1f,kMaxCalcRt=8.0f,kMinRoom=1.0f,kMaxRoom=100.0f;
constexpr float kMinAbs=0.01f,kMaxAbs=0.9f,kMinEarly=0.001f,kMaxEarly=0.1f;
constexpr float kMinLate=0.005f,kMaxLate=0.1f,kMinRatio=0.1f,kMaxRatio=5.0f;
constexpr float kMinDecay=0.1f,kMaxDecay=8.0f,kMinDecayRatio=0.1f,kMaxDecayRatio=2.0f;
constexpr float kMinRefGain=0.0f,kMaxRefGain=3.0f,kMinLateGain=0.0f,kMaxLateGain=10.0f;
constexpr float kMinAir=0.892f,kMaxAir=1.0f,kMinEchoTime=0.075f,kMaxEchoTime=0.25f;
constexpr float kMinModTime=0.04f,kMaxModTime=4.0f,kMinGainLF=0.1f,kMaxGainLF=1.0f;
float clampf(float v,float lo,float hi){return std::clamp(v,lo,hi);}
float lerpf(float a,float b,float t){return a+(b-a)*t;}
}
std::optional<EnhancedReverbData> enhancedReverb(const ReverbTelemetry& t,const config::SppConfig&) {
    if(t.wallDistanceSamples<=0.0 || t.reverbSamples<=0.0 || t.outdoorSamples<=0.0) return std::nullopt;
    const double totalSurface=t.surfaceSamples;
    const double avgAbs=totalSurface>0.0?t.surfaceAbsorptionWeighted/totalSurface:0.05;
    const double meanWall=t.wallDistanceSum/t.wallDistanceSamples;
    const double volume=std::pow(meanWall,3.0);
    const double totalAbsorption=totalSurface*avgAbs;
    const double rt60=totalAbsorption>0.0?(0.161*volume)/totalAbsorption:0.0;
    const double radius=std::cbrt(volume*3.0/(4.0*std::numbers::pi));
    const double earlyDelay=radius/17.15;
    const double late=t.lateReflectionCount>0?t.lateReflectionStrengthSum/t.lateReflectionCount:0.0;
    const double leak=t.outdoorLeakHits/t.outdoorSamples;
    std::string profile="generic_room";
    // SPP's surfaceToVolumeRatio accumulator is declared but not populated
    // in the supplied source, so its value remains zero in this version.
    constexpr double sourceSurfaceToVolumeRatio=0.0;
    if(volume>10000.0) profile="cathedral";
    else if(avgAbs>0.6) profile="padded_room";
    else if(avgAbs<0.1 && sourceSurfaceToVolumeRatio<0.3) profile="gymnasium";
    else if(sourceSurfaceToVolumeRatio>1.0) profile="small_room";
    else if(avgAbs>0.3) profile="living_room";
    const bool indoors=leak<0.05;
    return EnhancedReverbData{rt60,earlyDelay,late,radius,avgAbs,profile,indoors};
}
std::optional<EaxReverbParameters> eaxReverbParameters(const ReverbTelemetry& t,const config::SppConfig& c) {
    const auto data=enhancedReverb(t,c);
    if(!data || t.wallDistanceSamples<=0 || t.reverbSamples<=0 || t.outdoorSamples<=0) return std::nullopt;
    const float wall=clampf(static_cast<float>(t.wallDistanceSum/t.wallDistanceSamples),kMinWall,kMaxWall);
    const float rev=clampf(static_cast<float>(t.reverbStrengthHits/t.reverbSamples),0.0f,1.0f);
    const float weighted=clampf(static_cast<float>(t.weightedReverbStrengthSum/t.reverbSamples),0.0f,1.0f);
    const float leak=clampf(static_cast<float>(t.outdoorLeakHits/t.outdoorSamples),0.0f,1.0f);
    const int reflectionTotal=t.earlyReflectionCount+t.lateReflectionCount;
    const float earlyRatio=reflectionTotal>0?clampf(static_cast<float>(t.earlyReflectionCount)/static_cast<float>(reflectionTotal),0,1):0.0f;
    const float room=clampf(static_cast<float>(data->roomRadius),kMinRoom,kMaxRoom);
    const float absorption=clampf(static_cast<float>(data->absorption),kMinAbs,kMaxAbs);
    const float earlyDelay=clampf(static_cast<float>(data->earlyReflectionDelay),kMinEarly,kMaxEarly);
    const float lateStrength=clampf(static_cast<float>(data->lateReflectionStrength),0.0f,1.0f);
    float enclosure=data->isIndoors?(1.0f-leak)*c.indoorBias:std::max(0.0f,rev-leak)*c.outdoorBias;
    enclosure=clampf(enclosure,0,1);
    const float openness=1.0f-enclosure;
    const float estimatedVolume=room*room*room*c.roomVolumeMultiplier;
    const float estimatedSurface=c.surfaceAreaMultiplier*room*room;
    const float surfaceToVolume=clampf(estimatedSurface/std::max(estimatedVolume,1.0f),kMinRatio,kMaxRatio);
    const float dynamicAbsorption=absorption;
    const float totalAbsorption=estimatedSurface*dynamicAbsorption;
    float calculatedRt=static_cast<float>(data->rt60);
    if(calculatedRt<kMinRt || calculatedRt>kMaxRt) {
        calculatedRt=c.rt60SabineConstant*estimatedVolume/std::max(totalAbsorption,c.minTotalAbsorption);
        calculatedRt=clampf(calculatedRt,kMinCalcRt,kMaxCalcRt);
    }
    float effectiveDecay=clampf(calculatedRt*enclosure,kMinDecay,kMaxDecay);
    const float distanceAttenuation=1.0f/(1.0f+wall*c.distanceAttenuationLinear+wall*wall*c.distanceAttenuationQuadratic);
    const float airAbsorption=clampf(1.0f-wall*c.airAbsorptionRate,c.minAirAbsorption,1.0f);
    const float decayHf=clampf((1.0f-dynamicAbsorption)*airAbsorption*enclosure,kMinDecayRatio,kMaxDecayRatio);
    const float reflectionsDelay=earlyDelay;
    float reflectionsGain=clampf(earlyRatio*rev*enclosure*distanceAttenuation*c.globalReverbIntensity,kMinRefGain,kMaxRefGain);
    const float lateDelay=clampf(earlyDelay*c.lateReverbDelayMultiplier+room/c.soundSpeed,kMinLate,kMaxLate);
    float lateGain=clampf(lateStrength*enclosure*distanceAttenuation*c.globalReverbIntensity,kMinLateGain,kMaxLateGain);
    const float roomComplexity=std::min(1.0f,surfaceToVolume/c.roomComplexityDivisor);
    float roomScale=1.0f,smallRoomReduction=1.0f,volumeReduction=1.0f;
    if(room<0.5f){roomScale=0.05f;smallRoomReduction=0.1f;volumeReduction=0.1f;}
    else if(room<2.0f){roomScale=0.15f;smallRoomReduction=0.25f;volumeReduction=0.3f;}
    else if(room<5.0f){roomScale=0.4f;smallRoomReduction=0.5f;volumeReduction=0.6f;}
    else if(room<20.0f){roomScale=0.7f;smallRoomReduction=0.8f;volumeReduction=0.8f;}
    volumeReduction*=std::max(0.1f,std::min(1.0f,estimatedVolume/500.0f));
    const float roomEmphasis=room<10.0f?c.smallRoomEmphasis*smallRoomReduction:c.largeRoomEmphasis;
    const float diffusion=clampf(lerpf(c.minDiffusion,c.maxDiffusion,roomComplexity*c.diffusionComplexityWeight*enclosure*c.diffusionEnclosureWeight*weighted*c.diffusionReverbWeight*roomEmphasis),0.1f,1.0f);
    const float density=clampf(lerpf(c.minDensity,1.0f,enclosure*(1.0f-room/c.densityRoomSizeFactor)*roomEmphasis),0.1f,1.0f);
    const float overallGain=clampf(enclosure*distanceAttenuation*roomScale*volumeReduction*(c.baseReverbGain+rev*c.reverbGainMultiplier)*c.globalReverbIntensity,0.0f,c.maxOverallGain);
    const float gainHf=clampf((1.0f-dynamicAbsorption)*airAbsorption*enclosure,0.1f,1.0f);
    const float airHf=clampf(airAbsorption*enclosure+openness*c.outdoorHfLeak,kMinAir,kMaxAir);
    const float roomRolloff=clampf((1.0f-enclosure)*(room/c.roomRolloffSizeFactor),0.0f,1.0f);
    const float sendHf=gainHf*c.sendFilterHfReduction;
    const float echoDensity=clampf(lerpf(1.0f,0.4f,room/c.densityRoomSizeFactor)*enclosure,0.1f,1.0f);
    (void)echoDensity; // Calculated in SPP but not sent to an EAX parameter.
    const float modulationTime=clampf(room*c.modulationTimeMultiplier,kMinModTime,kMaxModTime);
    const float modulationDepth=clampf(enclosure*c.modulationDepthMultiplier,0.0f,1.0f);
    const float hfReference=clampf(c.baseHfReference-room*c.hfRoomSizeFactor,1000.0f,20000.0f);
    const float lfReference=clampf(c.baseLfReference-room*c.lfRoomSizeFactor,20.0f,1000.0f);
    const float gainLf=clampf(1.0f-dynamicAbsorption*c.dynamicAbsorptionLfFactor,kMinGainLF,kMaxGainLF);
    const float decayLf=clampf(decayHf*c.decayLfMultiplier,kMinDecayRatio,kMaxDecayRatio);
    const float echoTime=clampf(room*c.echoTimeMultiplier,kMinEchoTime,kMaxEchoTime);
    const float echoDepth=clampf(std::clamp(lerpf(1.0f,0.4f,room/c.densityRoomSizeFactor)*enclosure,0.1f,1.0f)*c.echoDepthMultiplier,0.0f,1.0f);
    reflectionsGain=clampf(reflectionsGain*roomScale,kMinRefGain,kMaxRefGain);
    lateGain=clampf(lateGain*roomScale,kMinLateGain,kMaxLateGain);
    effectiveDecay=clampf(effectiveDecay*roomScale,kMinDecay,kMaxDecay);
    return EaxReverbParameters{density,diffusion,overallGain,gainHf,gainLf,effectiveDecay,decayHf,decayLf,
        reflectionsGain,reflectionsDelay,lateGain,lateDelay,airHf,roomRolloff,echoTime,echoDepth,
        modulationTime,modulationDepth,hfReference,lfReference,overallGain,sendHf};
}

std::optional<LegacyReverbParameters> legacyReverbParameters(const ReverbTelemetry& t,
                                                              config::LegacyReverb mode) {
    if(mode==config::LegacyReverb::Modern || t.wallDistanceSamples<=0.0 ||
       t.reverbSamples<=0.0 || t.outdoorSamples<=0.0) return std::nullopt;
    float wall=static_cast<float>(t.wallDistanceSum/t.wallDistanceSamples);
    float reverb=static_cast<float>(t.reverbStrengthHits/t.reverbSamples);
    float outdoor=static_cast<float>(t.outdoorLeakHits/t.outdoorSamples);
    const bool initial=mode==config::LegacyReverb::Version100;
    if(!initial) {
        reverb=1.0f-reverb;
        outdoor*=2.0f;
    }
    const float distance=clampf(wall,1.0f,100.0f);
    float occlusion=initial?reverb:reverb;
    if(initial) {
        // The initial 1.0 method uses the same inversion as 1.4 below.
        occlusion=1.0f-clampf(occlusion+outdoor,0.0f,1.0f);
    } else {
        occlusion=1.0f-clampf(occlusion+outdoor,0.0f,1.0f);
    }
    outdoor=clampf(outdoor,0.0f,1.0f);
    const float dry=1.0f-outdoor;
    constexpr float speedOfSound=343.0f;
    const float wallDelay=(distance*2.0f)/speedOfSound;
    const auto lerp=[](float a,float b,float amount){return a+(b-a)*amount;};
    LegacyReverbParameters p{};
    p.decayTime=clampf(wallDelay*5.0f*dry,0.1f,6.0f);
    p.reflectionsDelay=clampf(wallDelay*0.5f,0.005f,0.05f);
    p.lateReverbDelay=clampf(wallDelay,0.01f,0.1f);
    p.decayHFRatio=lerp(0.5f,1.3f,(1.0f-occlusion)*dry);
    p.diffusion=lerp(0.3f,1.0f,dry*(1.0f-occlusion));
    p.gainHF=lerp(0.05f,0.9f,(1.0f-occlusion)*dry);
    p.reflectionsGain=lerp(0.0f,0.7f,dry);
    p.lateReverbGain=lerp(0.0f,1.0f,dry);
    p.density=lerp(0.3f,1.0f,dry);
    p.gain=lerp(0.05f,0.3f,dry);
    p.airAbsorptionGainHF=lerp(0.95f,0.99f,dry);
    p.roomRolloff=0.4f;
    p.sendFilterGain=p.gain;
    p.sendFilterGainHF=1.0f;
    p.disableAutomaticSendGain=initial;
    p.attachAuxiliarySend=!initial || outdoor<0.95f;
    return p;
}

MuffleFilterParameters directMuffleFilter(double muffleStrength) {
    const float strength=clampf(static_cast<float>(muffleStrength),0.0f,1.0f);
    return {lerpf(1.0f,0.2f,strength),lerpf(1.0f,0.1f,strength)};
}

} // namespace spp::acoustics
