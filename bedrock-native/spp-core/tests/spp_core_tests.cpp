#include "spp/acoustics/Doppler.hpp"
#include "spp/acoustics/ListenerRayTracer.hpp"
#include "spp/acoustics/RayMath.hpp"
#include "spp/acoustics/RoomReverb.hpp"
#include "spp/runtime/RuntimeGate.hpp"
#include "spp/runtime/AudioBackend.hpp"
#include "spp/runtime/ExternalAudioBridge.hpp"
#include "spp/runtime/SoundLifecycle.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {
int failures=0;
void check(bool condition,const char* name) {
    if(condition) std::cout<<"[PASS] "<<name<<'\n';
    else { std::cerr<<"[FAIL] "<<name<<'\n'; ++failures; }
}
bool near(double a,double b,double eps=1.0e-6){return std::abs(a-b)<=eps;}
struct MockBridgeState { bool valid=true; int spatial=0, muffle=0, reverb=0, reset=0, echo=0, lowPass=0, routing=0; };
bool mockValid(void* p, spp::runtime::AudioSourceHandle) noexcept {
    return static_cast<MockBridgeState*>(p)->valid;
}
bool mockSpatial(void* p, spp::runtime::AudioSourceHandle,
                 const spp::runtime::SpatialSourceState&) noexcept {
    ++static_cast<MockBridgeState*>(p)->spatial; return true;
}
bool mockMuffle(void* p, spp::runtime::AudioSourceHandle,
                const spp::acoustics::MuffleFilterParameters&) noexcept {
    ++static_cast<MockBridgeState*>(p)->muffle; return true;
}
bool mockReverb(void* p, spp::runtime::AudioSourceHandle,
                const spp::acoustics::EaxReverbParameters&) noexcept {
    ++static_cast<MockBridgeState*>(p)->reverb; return true;
}
void mockReset(void* p, spp::runtime::AudioSourceHandle) noexcept {
    ++static_cast<MockBridgeState*>(p)->reset;
}

bool mockEcho(void* p, spp::runtime::AudioSourceHandle,
              const spp::runtime::EchoParameters&) noexcept {
    ++static_cast<MockBridgeState*>(p)->echo; return true;
}
bool mockLowPass(void* p, spp::runtime::AudioSourceHandle,
                 const spp::runtime::LowPassParameters&) noexcept {
    ++static_cast<MockBridgeState*>(p)->lowPass; return true;
}
bool mockRouting(void* p, spp::runtime::AudioSourceHandle,
                 const spp::runtime::EfxGraphState&) noexcept {
    ++static_cast<MockBridgeState*>(p)->routing; return true;
}

class EmptyWorld final : public spp::runtime::WorldQuery {
public:
    std::optional<spp::runtime::BlockHit> clipCollider(const spp::math::Vec3&,const spp::math::Vec3&,bool) const override { return std::nullopt; }
    spp::runtime::MaterialSample sampleMaterialAt(const spp::math::Vec3&) const override { return {}; }
    std::vector<spp::runtime::SoundEmitter> activeEmitters() const override { return {}; }
};

class BarrierSensitiveWorld final : public spp::runtime::WorldQuery {
public:
    std::optional<spp::runtime::BlockHit> clipCollider(const spp::math::Vec3& from,
                                                        const spp::math::Vec3& to,
                                                        bool barrierAsAir) const override {
        if(barrierAsAir) return std::nullopt;
        spp::runtime::BlockHit h{};
        h.point=(from+to)*0.5;
        h.normal={-1,0,0};
        h.cell={0,0,0};
        h.shapeBounds={{0,0,0},{1,1,1}};
        h.material={false,false,6.0};
        return h;
    }
    spp::runtime::MaterialSample sampleMaterialAt(const spp::math::Vec3&) const override { return {false,false,6.0}; }
    std::vector<spp::runtime::SoundEmitter> activeEmitters() const override { return {}; }
};

class SingleBlockWorld final : public spp::runtime::WorldQuery {
public:
    std::optional<spp::runtime::BlockHit> clipCollider(const spp::math::Vec3& from,const spp::math::Vec3& to,bool) const override {
        if(from.x>=1.0 || to.x<0.0) return std::nullopt;
        spp::runtime::BlockHit h{};
        h.point={std::max(0.0,from.x),0.5,0.5}; h.normal={-1,0,0}; h.cell={0,0,0};
        h.shapeBounds={{0,0,0},{1,1,1}}; h.material={false,false,6.0};
        return h;
    }
    spp::runtime::MaterialSample sampleMaterialAt(const spp::math::Vec3&) const override { return {false,false,6.0}; }
    std::vector<spp::runtime::SoundEmitter> activeEmitters() const override { return {}; }
};
}
int main() {
    using namespace spp;
    config::SppConfig cfg{};
    const auto rays=acoustics::generateRayDirections(200);
    check(rays.size()==200,"SPP default ray count is 200");
    bool unit=true; for(const auto& r:rays) unit &= near(r.length(),1.0,1.0e-9);
    check(unit,"Fibonacci sphere directions are normalized");
    check(acoustics::generateRayDirections(0).empty(),"zero ray count yields empty direction set");

    check(near(acoustics::pathWeight(0,0,10,cfg),0.01),"Vercidium Linear weighting preserves current SPP inverse-square implementation");
    cfg.attenuationType=config::AttenuationType::Linear;
    check(near(acoustics::pathWeight(0,0,10,cfg),0.1),"legacy Linear weighting uses inverse-distance");
    cfg.attenuationType=config::AttenuationType::VercidiumLinear;

    std::vector<acoustics::RayHit> hits{
        {{1,0,0},10,1.0,0.25,0},
        {{0,1,0},20,3.0,0.75,1}
    };
    const auto avg=acoustics::weightedAverage(hits);
    check(avg.rayCount==2 && near(avg.totalWeight,4.0),"weighted average preserves ray count and weight sum");
    check(near(avg.averageDistance,17.5),"weighted average preserves weighted path distance");
    check(near(avg.averageMuffle,0.625),"weighted average preserves weighted permeation value");
    check(avg.averageDirection.finite()&&near(avg.averageDirection.length(),1.0),"weighted average normalizes weighted direction");
    const auto emptyAvg=acoustics::weightedAverage({});
    check(emptyAvg.totalWeight==0.0&&emptyAvg.rayCount==0,"empty hit set is stable");

    const auto reflected=acoustics::reflect({1,-1,0},{0,1,0});
    check(near(reflected.x,1)&&near(reflected.y,1)&&near(reflected.z,0),"specular reflection formula");

    cfg.doppler=true;
    const double approaching=acoustics::dopplerFactor({0,0,0},{10,0,0},{0,0,0},{-34.3,0,0},cfg);
    const double receding=acoustics::dopplerFactor({0,0,0},{10,0,0},{0,0,0},{34.3,0,0},cfg);
    check(approaching>1.0&&receding<1.0,"Doppler sign: approaching raises pitch, receding lowers it");
    cfg.doppler=false;
    check(near(acoustics::dopplerFactor({0,0,0},{10,0,0},{0,0,0},{-34.3,0,0},cfg),1.0),"Doppler disable switch");

    cfg.doppler=true;
    acoustics::DopplerSample sample{};
    const auto v0=acoustics::sampledVelocity({0,0,0},100,sample,cfg);
    const auto v1=acoustics::sampledVelocity({1,0,0},101,sample,cfg);
    check(v0.length()==0.0&&v1.x>0.0,"listener velocity sampling and smoothing");

    acoustics::ReverbTelemetry metrics{};
    metrics.wallDistanceSum=40; metrics.wallDistanceSamples=10;
    metrics.reverbStrengthHits=8; metrics.reverbSamples=10; metrics.weightedReverbStrengthSum=6.5;
    metrics.outdoorLeakHits=0; metrics.outdoorSamples=10;
    metrics.surfaceAbsorptionWeighted=1.2; metrics.surfaceSamples=6;
    metrics.earlyReflectionCount=6; metrics.lateReflectionCount=4; metrics.lateReflectionStrengthSum=2.4;
    const auto eax=acoustics::eaxReverbParameters(metrics,cfg);
    check(eax.has_value(),"reverb parameter calculation requires complete telemetry and succeeds");
    if(eax) {
        check(std::isfinite(eax->decayTime)&&eax->decayTime>=0.1f&&eax->decayTime<=8.0f,"EAX decay time clamps to SPP range");
        check(eax->gain>=0.0f&&eax->gain<=cfg.maxOverallGain,"EAX gain clamps to SPP configured maximum");
        check(eax->hfReference>=1000.0f&&eax->hfReference<=20000.0f,"EAX HF reference clamps to SPP range");
    }
    check(!acoustics::eaxReverbParameters({},cfg).has_value(),"reverb does not apply without sufficient ray telemetry");


    // Sound wrapper lifecycle parity: queue cadence, interpolation, muffle and blacklist.
    config::SppConfig lifecycleCfg{};
    runtime::SoundLifecycleState initialLifecycle{};
    initialLifecycle.position={0,0,0};
    initialLifecycle.originalPosition={0,0,0};
    initialLifecycle.targetPosition={0,0,0};
    initialLifecycle.volume=0.0;
    initialLifecycle.targetVolume=1.0;
    initialLifecycle.permeationIndex=1.0;
    initialLifecycle.targetMuffle=0.0;
    runtime::SoundLifecycle lifecycle(initialLifecycle);
    lifecycle.setTarget({100,0,0},1.0,0.0,1.0);
    bool queued=false;
    double firstInterpolatedPosition=0.0;
    for(int i=0;i<9;++i) {
        const auto tick=lifecycle.tick({{0,0,0},1.0,1.0,false,false},false,lifecycleCfg);
        queued|=tick.enqueueForRaytrace;
        if(i==0) firstInterpolatedPosition=lifecycle.state().position.x;
    }
    check(queued,"tickable wrapper schedules ray work on configured tick cadence");
    runtime::SoundLifecycle permeatedCadence;
    bool permeatedQueuedEarly=false;
    for(int i=0;i<9;++i) {
        permeatedQueuedEarly|=permeatedCadence.tick({{0,0,0},1.0,1.0,false,false},true,lifecycleCfg).enqueueForRaytrace;
    }
    check(!permeatedQueuedEarly,"permeated wrapper uses its own zero-based SPP tick counter");
    check(permeatedCadence.tick({{0,0,0},1.0,1.0,false,false},true,lifecycleCfg).enqueueForRaytrace,
          "permeated wrapper enqueues on its tenth tick");
    check(near(firstInterpolatedPosition,17.15),
          "sound wrapper position advances with SPP 17.15-block-per-tick interpolation");
    check(lifecycle.state().volume>0.0&&lifecycle.state().volume<1.0,
          "sound wrapper volume uses SPP exponential interpolation");
    check(lifecycle.usesLinearVanillaAttenuation(lifecycleCfg),
          "SPP wrapper selects linear engine attenuation when experimental reverb is enabled");
    auto legacyAttenuationCfg=lifecycleCfg; legacyAttenuationCfg.experimentalReverb=false;
    check(!lifecycle.usesLinearVanillaAttenuation(legacyAttenuationCfg),
          "SPP wrapper disables vanilla attenuation when experimental reverb is disabled");
    runtime::SoundLifecycle muffleLifecycle(initialLifecycle);
    muffleLifecycle.setTarget({0,0,0},1.0,0.0,1.0);
    for(int i=0;i<3;++i) (void)muffleLifecycle.tick({{0,0,0},1.0,1.0,false,false},true,lifecycleCfg);
    check(muffleLifecycle.state().permeationIndex<1.0,
          "permeated wrapper smooths muffle index toward its target");
    check(runtime::SoundLifecycle::matchesBlacklist("minecraft:entity.zombie.ambient",{"ZOMBIE"}),
          "sound blacklist uses case-insensitive substring matching");
    check(!runtime::SoundLifecycle::matchesBlacklist("minecraft:entity.cow.ambient",{"  ","pig"}),
          "empty blacklist entries are ignored");
    auto tickBlacklistCfg=lifecycleCfg; tickBlacklistCfg.soundTickBlacklist={"zombie"};
    runtime::SoundLifecycle tickBlacklisted;
    tickBlacklisted.setTickBlacklistStatus("minecraft:entity.zombie.ambient",tickBlacklistCfg);
    check(tickBlacklisted.state().blacklisted &&
          !tickBlacklisted.tick({{0,0,0},1.0,1.0,true,false},false,tickBlacklistCfg).enqueueForRaytrace,
          "tick blacklist suppresses normal tickable queue updates");
    runtime::SoundCaptureRequest capture{};
    capture.soundId="minecraft:entity.zombie.ambient";
    capture.position={2,0,0};
    capture.currentQueueSize=0;
    check(runtime::decideSoundCapture(capture,{0,0,0},lifecycleCfg)==runtime::CaptureDecision::InterceptAndQueue,
          "eligible positional sounds are intercepted into SPP processing");
    capture.soundId="minecraft:entity.cow.ambient";
    auto blacklistCfg=lifecycleCfg;
    blacklistCfg.soundBlacklist={"COW"};
    check(runtime::decideSoundCapture(capture,{0,0,0},blacklistCfg)==runtime::CaptureDecision::PassThrough,
          "sound blacklist leaves matching sounds on vanilla path");
    capture.soundId="minecraft:entity.cow.ambient";
    capture.isSppWrapper=true; capture.isPermeatedWrapper=true;
    check(runtime::decideSoundCapture(capture,{0,0,0},lifecycleCfg)==runtime::CaptureDecision::QueuePermeatedFilter,
          "already-permeated SPP wrapper is routed to muffle-filter queue");
    capture.isSppWrapper=false; capture.isPermeatedWrapper=false;
    capture.soundId="minecraft:entity.cow.ambient";
    lifecycleCfg.soundBlacklist.clear(); lifecycleCfg.procRange=1;
    check(runtime::decideSoundCapture(capture,{0,0,0},lifecycleCfg)==runtime::CaptureDecision::PassThrough,
          "out-of-proc-range sound remains on vanilla path");
    lifecycleCfg.procRange=200;
    runtime::SoundLifecycle dopplerLifecycle;
    dopplerLifecycle.state().originalPosition={10,0,0};
    dopplerLifecycle.state().emitterVelocity={-30,0,0};
    dopplerLifecycle.updatePitch(1.0,{0,0,0},{0,0,0},false,false,lifecycleCfg);
    check(dopplerLifecycle.state().pitch>1.0,
          "sound wrapper updates pitch using SPP Doppler factor");
    runtime::EmitterVelocityTracker emitterTracker;
    const auto emitterV0=emitterTracker.sample("test#hostile",{0,0,0},10,lifecycleCfg);
    const auto emitterV1=emitterTracker.sample("test#hostile",{1,0,0},11,lifecycleCfg);
    check(emitterV0.length()==0.0&&near(emitterV1.x,20.0),
          "non-tickable emitter velocity sampling matches SPP 20-tick-per-second scale");

    acoustics::ReverbTelemetry legacyTelemetry{};
    legacyTelemetry.wallDistanceSum=20; legacyTelemetry.wallDistanceSamples=4;
    legacyTelemetry.reverbStrengthHits=3; legacyTelemetry.reverbSamples=4;
    legacyTelemetry.outdoorLeakHits=1; legacyTelemetry.outdoorSamples=4;
    const auto legacy140=acoustics::legacyReverbParameters(legacyTelemetry,config::LegacyReverb::Version140);
    auto legacyOutdoor=legacyTelemetry;
    legacyOutdoor.outdoorLeakHits=4;
    const auto legacy100=acoustics::legacyReverbParameters(legacyOutdoor,config::LegacyReverb::Version100);
    check(legacy140.has_value()&&legacy100.has_value(),"both SPP legacy reverb modes calculate");
    if(legacy140&&legacy100) {
        check(!legacy140->disableAutomaticSendGain&&legacy100->disableAutomaticSendGain,
              "SPP legacy 1.0 mode disables automatic auxiliary-send gain only");
        check(legacy100->attachAuxiliarySend==false,
              "SPP legacy 1.0 mode skips auxiliary send when outdoor leak is at least 95 percent");
        check(legacy140->decayTime>=0.1f&&legacy140->decayTime<=6.0f,
              "SPP legacy 1.4 decay range is preserved");
    }
    const auto muffleFilter=acoustics::directMuffleFilter(1.0);
    check(near(muffleFilter.gain,0.2)&&near(muffleFilter.gainHF,0.1),
          "SPP direct low-pass muffle endpoint is preserved");

    // External bridge boundary: SPP remains independent from concrete FMOD/OpenAL APIs.
    MockBridgeState mockBridgeState{};
    runtime::ExternalAudioBridgeV1 bridge{};
    bridge.context=&mockBridgeState;
    bridge.isValid=&mockValid; bridge.setSpatialState=&mockSpatial;
    bridge.applyDirectMuffle=&mockMuffle; bridge.applyReverb=&mockReverb;
    bridge.resetEffects=&mockReset; bridge.applyEcho=&mockEcho;
    bridge.applyLowPass=&mockLowPass; bridge.setEfxRouting=&mockRouting;
    runtime::ExternalAudioBridgeBackend bridgeBackend{bridge};
    check(bridgeBackend.readyForSPP(),"external audio bridge reports complete SPP backend capability");
    check(bridgeBackend.readyForFullEfx(),"external audio bridge exposes EAX reverb, echo, low-pass and send routing");
    check(bridgeBackend.setSpatialState(42,{{1,2,3},0.8,1.1,false}),
          "external bridge forwards spatial source state");
    check(bridgeBackend.applyDirectMuffle(42,muffleFilter),
          "external bridge forwards SPP direct muffle parameters");
    check(bridgeBackend.applyReverb(42,eax.value_or(acoustics::EaxReverbParameters{})),
          "external bridge forwards SPP EAX reverb parameters");
    check(bridgeBackend.applyEcho(42,runtime::EchoParameters{0.18f,0.22f,0.4f,0.55f,0.0f}),
          "external bridge forwards OpenAL EFX echo parameters");
    check(bridgeBackend.applyLowPass(42,runtime::LowPassParameters{0.7f,0.25f}),
          "external bridge forwards OpenAL EFX low-pass parameters");
    runtime::EfxGraphState efxState{}; efxState.echoEnabled=true;
    check(bridgeBackend.setEfxRouting(42,efxState),
          "external bridge forwards EFX effect-slot and auxiliary-send routing");
    bridgeBackend.resetEffects(42);
    check(mockBridgeState.spatial==1&&mockBridgeState.muffle==1&&
          mockBridgeState.reverb==1&&mockBridgeState.reset==1&&
          mockBridgeState.echo==1&&mockBridgeState.lowPass==1&&mockBridgeState.routing==1,
          "external bridge invokes each bound backend operation exactly once");
    mockBridgeState.valid=false;
    check(!bridgeBackend.setSpatialState(42,{{0,0,0},1,1,false}),
          "external bridge fails closed for invalid or retired audio sources");
    bridge.abiVersion=1;
    runtime::ExternalAudioBridgeBackend incompatibleBridge{bridge};
    check(!incompatibleBridge.readyForSPP(),"external bridge rejects unsupported ABI versions");

    check(runtime::acceptsRuntime("1.26.62.1",runtime::kTargetClientInstanceUpdateRva),"exact target version and update RVA accepted");
    check(!runtime::acceptsRuntime("1.26.62",runtime::kTargetClientInstanceUpdateRva),"nearby base version rejected");
    check(!runtime::acceptsRuntime("1.26.62.2",runtime::kTargetClientInstanceUpdateRva),"different patch version rejected");
    check(!runtime::acceptsRuntime("1.26.62.1",runtime::kTargetClientInstanceUpdateRva+4),"unexpected update RVA rejected");

    SingleBlockWorld blockWorld;
    config::SppConfig blockCfg{};
    const double blockDistance=runtime::countWeightedBlocks(blockWorld,{-1,0.5,0.5},{2,0.5,0.5},blockCfg);
    check(near(blockDistance,1.0625,1.0e-6),"permeation traversal steps through collision AABB using SPP default 1/16 step");

    EmptyWorld world;
    config::SppConfig rayCfg{}; rayCfg.raysCast=8;
    const auto trace=acoustics::ListenerRayTracer{}.trace(world,{{0,0,0},{0,0,0},{0,0,0}},
        {runtime::SoundEmitter{7,{5,0,0},1,1,false,false,false,false}},rayCfg);
    check(trace.raysCast==8&&trace.emitters.contains(7),"listener-origin trace registers nearby emitter with empty world");
    check(trace.emitters.at(7).average.rayCount==8,"each listener ray contributes the same direct-path candidate as SPP does");
    const auto tickQueueTrace=acoustics::ListenerRayTracer{}.trace(world,{{0,0,0},{0,0,0},{0,0,0}},
        {runtime::SoundEmitter{9,{5,0,0},1,1,true,false,false,false}},rayCfg);
    check(!tickQueueTrace.emitters.contains(9),"permeation-enabled SPP red-ray path excludes ordinary tickable queue entries");

    BarrierSensitiveWorld barrierWorld;
    config::SppConfig barrierCfg{};
    barrierCfg.raysCast=1; barrierCfg.permeation=false; barrierCfg.reverb=false;
    const auto barrierTrace=acoustics::ListenerRayTracer{}.trace(barrierWorld,
        {{0,0,0},{0,0,0},{0,0,0}},
        {runtime::SoundEmitter{11,{0,4,0},1,1,false,false,false,false}},barrierCfg);
    check(barrierTrace.emitters.contains(11)&&barrierTrace.emitters.at(11).average.rayCount==0,
          "GreenRay keeps barrier collision even when white ray uses barrierAsAir");
    config::SppConfig permeatedFarCfg{};
    permeatedFarCfg.raysCast=1; permeatedFarCfg.permeation=true;
    const auto farPermeated=acoustics::ListenerRayTracer{}.trace(world,
        {{0,0,0},{0,0,0},{0,0,0}},
        {runtime::SoundEmitter{12,{0,1000,0},1,1,true,true,false,false}},permeatedFarCfg);
    check(!farPermeated.emitters.contains(12),
          "SPP permeated-tickable queue does not create an empty result outside RedRay range");
    const auto farSound=acoustics::ListenerRayTracer{}.trace(world,
        {{0,0,0},{0,0,0},{0,0,0}},
        {runtime::SoundEmitter{13,{0,1000,0},1,1,false,false,false,false}},permeatedFarCfg);
    check(farSound.emitters.contains(13)&&farSound.emitters.at(13).average.rayCount==0,
          "SPP ordinary RedRay sound queue retains zero-hit entries outside range");

    std::cout<<(failures==0?"All SPP core checks passed":"Some SPP core checks failed")<<" ("<<failures<<" failures)\n";
    return failures==0?EXIT_SUCCESS:EXIT_FAILURE;
}
