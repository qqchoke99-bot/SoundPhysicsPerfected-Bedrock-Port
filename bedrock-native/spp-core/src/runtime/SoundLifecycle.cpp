#include "spp/runtime/SoundLifecycle.hpp"
#include "spp/acoustics/Doppler.hpp"
#include "spp/acoustics/Doppler.hpp"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cmath>

namespace spp::runtime {
namespace {
constexpr double kMaximumPositionSpeedPerTick=17.15;
constexpr double kMaximumEmitterSpeed=200.0;
constexpr double kTickSeconds=1.0/20.0;

double smoothing(double dt,const config::SppConfig& cfg) {
    const double ms=std::max(0,cfg.dopplerSmoothingMs);
    return ms<=0.0?1.0:1.0-std::exp(-dt/(ms/1000.0));
}
std::string lower(std::string value) {
    std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    return value;
}
}

bool SoundLifecycle::matchesBlacklist(const std::string& name,
                                      const std::vector<std::string>& entries) {
    if(name.empty()) return false;
    const auto haystack=lower(name);
    for(const auto& raw:entries) {
        const auto needle=lower(raw);
        const auto first=needle.find_first_not_of(" \t\r\n");
        if(first==std::string::npos) continue;
        const auto last=needle.find_last_not_of(" \t\r\n");
        if(haystack.find(needle.substr(first,last-first+1))!=std::string::npos) return true;
    }
    return false;
}

void SoundLifecycle::setTarget(const Vec3& position,double volume,double muffle,
                               double attenuationMultiplier) {
    state_.targetPosition=position;
    state_.targetVolume=volume;
    state_.targetMuffle=muffle;
    state_.attenuationMultiplier=attenuationMultiplier;
}

void SoundLifecycle::setTickBlacklistStatus(const std::string& soundName,
                                            const config::SppConfig& cfg) {
    state_.blacklisted=matchesBlacklist(soundName,cfg.soundTickBlacklist);
}

void SoundLifecycle::updateWrapped(const WrappedSoundFrame& wrapped,
                                   const config::SppConfig& cfg) {
    if(!wrapped.tickable) return;
    const Vec3 delta=wrapped.position-state_.originalPosition;
    state_.originalPosition=wrapped.position;
    state_.originalVolume=wrapped.volume;
    if(wrapped.volume==0.0) {
        state_.volume=0.0;
        state_.targetVolume=0.0;
    }
    state_.position+=delta;
    state_.targetPosition=state_.position;
    Vec3 instantVelocity=delta*20.0;
    const double speed=instantVelocity.length();
    if(!std::isfinite(speed)||speed>kMaximumEmitterSpeed) instantVelocity={};
    if(!state_.emitterSampled) {
        state_.emitterVelocity=instantVelocity;
        state_.emitterSampled=true;
    } else {
        const double alpha=smoothing(kTickSeconds,cfg);
        state_.emitterVelocity=state_.emitterVelocity*(1.0-alpha)+instantVelocity*alpha;
    }
}

void SoundLifecycle::updatePosition(int tickRate) {
    const Vec3 delta=state_.targetPosition-state_.position;
    const double distance=delta.length();
    if(distance<=0.001 || distance>kMaximumPositionSpeedPerTick*static_cast<double>(tickRate)) {
        state_.position=state_.targetPosition;
        return;
    }
    const double moveDistance=std::min(kMaximumPositionSpeedPerTick,distance);
    state_.position+=delta*(moveDistance/distance);
}

void SoundLifecycle::updateVolume(int tickRate) {
    const double delta=state_.targetVolume-state_.volume;
    if(std::abs(delta)<=0.001) {
        state_.volume=state_.targetVolume;
        return;
    }
    // The original wrapper returns early when tickRate == 0, so this method
    // is only called with a positive value.
    const double timeToTarget=static_cast<double>(tickRate)*0.05;
    const double alpha=1.0-std::pow(0.001,0.05/timeToTarget);
    state_.volume+=delta*alpha;
    if(std::abs(state_.targetVolume-state_.volume)<0.001) state_.volume=state_.targetVolume;
}

void SoundLifecycle::updateMuffle(int tickRate) {
    const double delta=state_.targetMuffle-state_.permeationIndex;
    const double maxChange=std::max(std::abs(delta/static_cast<double>(tickRate)),0.3);
    if(std::abs(delta)<=0.001 || std::abs(delta)>maxChange*static_cast<double>(tickRate)) {
        state_.permeationIndex=state_.targetMuffle;
        return;
    }
    const double change=std::min(maxChange,std::abs(delta));
    state_.permeationIndex+=(delta>0.0?change:-change);
}

SoundTickResult SoundLifecycle::tick(const WrappedSoundFrame& wrapped,bool permeated,
                                     const config::SppConfig& cfg) {
    updateWrapped(wrapped,cfg);
    if(!permeated && state_.blacklisted) return {false,!state_.stopped};
    auto& tickCounter=permeated?state_.permeatedTickCount:state_.tickCount;
    ++tickCounter;
    if(wrapped.stopped) state_.stopped=true;
    if(state_.stopped || cfg.tickRate==0) return {false,!state_.stopped};
    const bool enqueue=(tickCounter%static_cast<std::uint64_t>(cfg.tickRate))==0;
    updatePosition(cfg.tickRate);
    updateVolume(cfg.tickRate);
    if(permeated) updateMuffle(cfg.tickRate);
    return {enqueue,true};
}

double SoundLifecycle::reportedVolume(const config::SppConfig& cfg) const {
    double result=state_.volume*cfg.volumeMultiplier;
    if(!cfg.experimentalReverb) return result;
    if(state_.attenuationMultiplier==0.0) return result;
    if(cfg.attenuationType==config::AttenuationType::VercidiumLinear ||
       cfg.attenuationType==config::AttenuationType::VercidiumInverseSquare)
        result*=1.0/state_.attenuationMultiplier;
    return result;
}

bool SoundLifecycle::usesLinearVanillaAttenuation(const config::SppConfig& cfg) const noexcept {
    return cfg.experimentalReverb;
}

void SoundLifecycle::updatePitch(double wrappedPitch,const Vec3& listenerPosition,
                                  const Vec3& listenerVelocity,bool relative,
                                  bool masterCategory,const config::SppConfig& cfg) {
    const double factor=(relative||masterCategory)?1.0:
        acoustics::dopplerFactor(listenerPosition,state_.originalPosition,listenerVelocity,
                                 state_.emitterVelocity,cfg);
    state_.pitch=wrappedPitch*factor;
}

CaptureDecision decideSoundCapture(const SoundCaptureRequest& request,const Vec3& listenerEye,
                                   const config::SppConfig& cfg) {
    if(SoundLifecycle::matchesBlacklist(request.soundId,cfg.soundBlacklist))
        return CaptureDecision::PassThrough;
    if(cfg.disableFXOnUI && request.masterCategory)
        return CaptureDecision::PassThrough;
    if(request.isSppWrapper) {
        if(cfg.permeation && request.isPermeatedWrapper)
            return CaptureDecision::QueuePermeatedFilter;
        return CaptureDecision::PassThrough;
    }
    if(request.attenuationNone) return CaptureDecision::PassThrough;
    if(cfg.procRange!=-1 && request.position.distance(listenerEye)>static_cast<double>(cfg.procRange))
        return CaptureDecision::PassThrough;
    // SPP checks size > maxSounds (not >=); preserve that boundary behaviour.
    if(static_cast<long long>(request.currentQueueSize)>static_cast<long long>(cfg.maxSounds))
        return CaptureDecision::PassThrough;
    return CaptureDecision::InterceptAndQueue;
}

Vec3 EmitterVelocityTracker::sample(const std::string& key,const Vec3& position,
                                    std::uint64_t tick,const config::SppConfig& cfg) {
    if(!position.finite() || key.empty()) return {};
    for(auto it=samples_.begin();it!=samples_.end();) {
        if(tick>=it->second.tick && tick-it->second.tick>10) it=samples_.erase(it);
        else ++it;
    }
    const auto found=samples_.find(key);
    if(found==samples_.end()) {
        samples_[key]={position,tick};
        return {};
    }
    const Sample previous=found->second;
    found->second={position,tick};
    if(tick<=previous.tick || tick-previous.tick>10) return {};
    Vec3 velocity=(position-previous.position)*(20.0/static_cast<double>(tick-previous.tick));
    const double speed=velocity.length();
    if(!std::isfinite(speed)||speed>kMaximumEmitterSpeed) return {};
    (void)cfg; // Source samples raw non-tickable velocity here; smoothing is applied by its consumer.
    return velocity;
}
void EmitterVelocityTracker::reset(){samples_.clear();}

} // namespace spp::runtime
