#pragma once
#include "spp/acoustics/RayMath.hpp"
#include "spp/acoustics/RoomReverb.hpp"
#include "spp/runtime/WorldQuery.hpp"
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace spp::acoustics {
struct ListenerState { spp::math::Vec3 eyePosition{}, playerPosition{}, boundsCenter{}; };
struct EmitterTrace { spp::runtime::SoundEmitter emitter{}; std::vector<RayHit> hits; WeightedAverage average{}; };
struct TraceResult {
    std::unordered_map<std::int64_t,EmitterTrace> emitters;
    ReverbTelemetry reverb{};
    int raysCast=0;
    int raysHitSurface=0;
};
struct PlaybackSolution {
    spp::math::Vec3 targetPosition{};
    double gain=0.0, pitch=1.0, confidence=0.0, distanceAttenuation=1.0, muffle=1.0;
};
class ListenerRayTracer {
public:
    TraceResult trace(const runtime::WorldQuery& world,const ListenerState& listener,
                      const std::vector<runtime::SoundEmitter>& emitters,
                      const config::SppConfig& cfg) const;
    static PlaybackSolution playback(const runtime::SoundEmitter& emitter,
                                     const WeightedAverage& average,int totalRaysHitSurface,
                                     const ListenerState& listener,const Vec3& listenerVelocity,
                                     const Vec3& emitterVelocity,const runtime::WorldQuery& world,
                                     const config::SppConfig& cfg);
};
} // namespace spp::acoustics
