#include "spp/acoustics/Doppler.hpp"
#include <algorithm>
#include <cmath>

namespace spp::acoustics {
namespace { constexpr double kTickSeconds=1.0/20.0, kMaxSpeed=200.0, kMinDistance=1.0;
 double smoothing(double dt,const config::SppConfig& c) {
    const double ms=std::max(0,c.dopplerSmoothingMs);
    return ms<=0 ? 1.0 : 1.0-std::exp(-dt/(ms/1000.0));
 }
}
Vec3 sampledVelocity(const Vec3& position,std::uint64_t tick,DopplerSample& s,const config::SppConfig& cfg) {
    if(!position.finite()) return {};
    if(!s.initialized || tick<s.tick) { s={position,Vec3{},tick,true}; return {}; }
    const auto elapsed=tick-s.tick;
    if(elapsed==0) return s.velocity;
    if(elapsed>20) { s={position,Vec3{},tick,true}; return {}; }
    Vec3 instant=(position-s.position)*(20.0/static_cast<double>(elapsed));
    const double speed=instant.length();
    if(!std::isfinite(speed)||speed>kMaxSpeed) instant={};
    const double alpha=smoothing(kTickSeconds,cfg);
    s.velocity=s.velocity*(1.0-alpha)+instant*alpha;
    s.position=position;
    s.tick=tick;
    return s.velocity;
}
double dopplerFactor(const Vec3& listenerPos,const Vec3& sourcePos,const Vec3& listenerVel,
                     const Vec3& emitterVel,const config::SppConfig& cfg) {
    if(!cfg.doppler || !listenerPos.finite() || !sourcePos.finite() ||
       !listenerVel.finite() || !emitterVel.finite()) return 1.0;
    const Vec3 toSource=sourcePos-listenerPos;
    const double distance=toSource.length();
    if(!std::isfinite(distance)||distance<kMinDistance) return 1.0;
    const Vec3 direction=toSource/distance;
    const double strength=std::max(0.0,static_cast<double>(cfg.dopplerStrength));
    const double vListener=listenerVel.dot(direction)*strength;
    const double vSource=emitterVel.dot(direction)*strength;
    if(!std::isfinite(vListener)||!std::isfinite(vSource)) return 1.0;
    const double speed=std::max(static_cast<double>(cfg.soundSpeed),1.0);
    const double numerator=std::max(speed+vListener,speed*0.05);
    const double denominator=std::max(speed+vSource,speed*0.05);
    const double shift=numerator/denominator;
    const double semitones=std::max(0.0,static_cast<double>(cfg.dopplerMaxSemitones));
    const double min=std::pow(2.0,-semitones/12.0), max=std::pow(2.0,semitones/12.0);
    return std::clamp(shift,min,max);
}
} // namespace spp::acoustics
