#include "spp/acoustics/ListenerRayTracer.hpp"
#include "spp/acoustics/Doppler.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace spp::acoustics {
using spp::math::Vec3;
namespace {
constexpr double kSoundSpeedPerGameTick=17.15;
void addSurfaceSample(ReverbTelemetry& metrics,const runtime::WorldQuery& world,const Vec3& p,
                      double distance,const config::SppConfig& cfg) {
    const auto material=world.sampleMaterialAt(p);
    if(material.isAir) return;
    const double absorption=material.dampensVibrations ? cfg.maxBlocksPermeated
        : std::min(material.explosionResistance/6.0,5.0);
    const double distanceWeight=1.0/std::max(distance,1.0);
    metrics.surfaceAbsorptionWeighted+=absorption*distanceWeight;
    metrics.surfaceSamples+=1.0;
}
void addEmitterHits(TraceResult& out,const runtime::WorldQuery& world,const Vec3& rayStart,
                    double currentDistance,const Vec3& initialDirection,int bounces,
                    const std::vector<runtime::SoundEmitter>& emitters,
                    const config::SppConfig& cfg) {
    for(const auto& emitter:emitters) {
        const Vec3 emitterPosition=emitter.position;
        const double distance=rayStart.distance(emitterPosition);
        double blockCount=0.0,permeation=1.0,weight=0.0;
        EmitterTrace* result=nullptr;

        if(cfg.permeation) {
            // RedRay processes SoundData entries (the ordinary sound queue) and
            // already-permeated tickables only. It never consumes ordinary
            // RedTickableInstance entries from tickQueue.
            if(emitter.tickable && !emitter.permeated) continue;
            if(!emitter.tickable) {
                // SPP creates an empty redRaysToTarget entry for ordinary queued
                // sounds before checking range, so zero-hit sounds are silenced.
                auto& entry=out.emitters[emitter.id];
                entry.emitter=emitter;
                result=&entry;
            }
            if(distance+currentDistance>static_cast<double>(cfg.maxRayLength)*16.0) continue;
            blockCount=runtime::countWeightedBlocks(world,rayStart,emitterPosition,cfg);
            weight=pathWeight(currentDistance,blockCount,distance,cfg);
            permeation=std::pow(cfg.permeationAbsorption,blockCount);
            weight*=permeation; // SPP applies the permeation factor a second time here.
            // The permeated-tickable queue has no result entry until a ray
            // passed range testing and its hit is being appended.
        } else {
            // GreenRay consumes ordinary sounds plus the normal tick queue, but
            // not the permeated tick queue. It creates an entry even on a miss.
            if(emitter.permeated) continue;
            auto& entry=out.emitters[emitter.id];
            entry.emitter=emitter;
            result=&entry;
            if(distance+currentDistance>16.0*emitter.volume) continue;
            // SPP's green LOS ClipContext does not override barrier blocks.
            const auto hit=world.clipCollider(rayStart,emitterPosition,false);
            const bool los=!hit.has_value() || rayStart.distance(hit->point)>=distance-1.0;
            if(!los) continue;
            weight=pathWeight(currentDistance,0.0,distance,cfg);
        }

        if(result==nullptr) {
            auto& entry=out.emitters[emitter.id];
            entry.emitter=emitter;
            result=&entry;
        }
        RayHit hit{};
        hit.initialDirection=initialDirection;
        hit.totalDistance=distance;
        hit.weight=weight;
        hit.muffleFactor=cfg.permeation?permeation:0.0;
        hit.bounces=bounces;
        result->hits.push_back(hit);
    }
}
}
TraceResult ListenerRayTracer::trace(const runtime::WorldQuery& world,const ListenerState& listener,
                                     const std::vector<runtime::SoundEmitter>& emitters,
                                     const config::SppConfig& cfg) const {
    TraceResult out{};
    if(cfg.raysCast<=0) return out;
    out.raysCast=cfg.raysCast;
    const auto directions=generateRayDirections(cfg.raysCast);
    const double maxTotalDistance=16.0*cfg.maxRayLength*cfg.raysBounced;
    const double bounceMultiplier=(cfg.bounceAbsorptionMultiplier>0.0)?cfg.bounceAbsorptionMultiplier:0.9;
    for(const Vec3& direction:directions) {
        Vec3 currentPosition=listener.eyePosition;
        Vec3 currentDirection=direction.normalized();
        Vec3 initialDirection=currentDirection.normalized();
        double remainingDistance=maxTotalDistance;
        double totalDistance=0.0;

        // SPP checks sources at the listener before following any bounce.
        addEmitterHits(out,world,listener.eyePosition,totalDistance,initialDirection,-1,emitters,cfg);
        for(int bounce=0;bounce<=cfg.raysBounced && remainingDistance>0.0;++bounce) {
            const double segmentDistance=std::min(16.0*cfg.maxRayLength,remainingDistance);
            const Vec3 segmentEnd=currentPosition+currentDirection*segmentDistance;
            const auto hit=world.clipCollider(currentPosition,segmentEnd,cfg.barrierAsAir);
            const Vec3 actualEnd=hit?hit->point:segmentEnd;
            const double segmentTravelled=currentPosition.distance(actualEnd);
            totalDistance+=segmentTravelled;
            totalDistance*=1.0/bounceMultiplier;
            if(hit) {
                if(cfg.reverb) {
                    const Vec3 playerCenter=listener.boundsCenter;
                    const Vec3 toPlayer=(playerCenter-actualEnd).normalized();
                    const Vec3 rayStart=actualEnd+toPlayer*0.1;
                    const double distanceToPlayer=rayStart.distance(playerCenter);
                    // The original BlueRay uses the normal collider context; barrierAsAir
                    // is not applied here (it is applied to the white ray and RedRay count).
                    const auto returnHit=world.clipCollider(rayStart,playerCenter,false);
                    const bool visible=!returnHit.has_value();
                    if(bounce<=2) addSurfaceSample(out.reverb,world,actualEnd,totalDistance,cfg);
                    const double reflectionDelay=totalDistance/kSoundSpeedPerGameTick;
                    if(reflectionDelay<0.05) {
                        out.reverb.earlyReflectionStrengthSum+=visible?1.0:0.0;
                        ++out.reverb.earlyReflectionCount;
                    } else {
                        out.reverb.lateReflectionStrengthSum+=visible?0.6:0.0;
                        ++out.reverb.lateReflectionCount;
                    }
                    out.reverb.reverbSamples+=1.0;
                    if(visible) {
                        out.reverb.wallDistanceSum+=totalDistance;
                        out.reverb.wallDistanceSamples+=1.0;
                        out.reverb.reverbStrengthHits+=1.0;
                        const Vec3 reflectionAngle=initialDirection-toPlayer;
                        const double quality=std::max(0.1,1.0-reflectionAngle.length());
                        out.reverb.weightedReverbStrengthSum+=quality;
                        initialDirection=rayStart-playerCenter;
                        totalDistance=distanceToPlayer;
                        totalDistance*=1.0/bounceMultiplier;
                    }
                }
                addEmitterHits(out,world,actualEnd,totalDistance,initialDirection,bounce,emitters,cfg);
                const Vec3 reflected=reflect(currentDirection,hit->normal).normalized();
                currentPosition=actualEnd+reflected*0.01;
                currentDirection=reflected;
                remainingDistance-=segmentTravelled;
                ++out.raysHitSurface;
                out.reverb.outdoorSamples+=1.0;
            } else {
                const Vec3 toCenter=(listener.playerPosition-actualEnd).normalized();
                const Vec3 reflected=reflect(currentDirection,toCenter).normalized();
                currentPosition=segmentEnd+reflected*0.01;
                currentDirection=reflected;
                remainingDistance-=segmentTravelled;
                out.reverb.outdoorLeakHits+=1.0;
                out.reverb.outdoorSamples+=1.0;
                if(bounce==0) break;
            }
        }
    }
    for(auto& [id,emitter]:out.emitters) {
        (void)id;
        emitter.average=weightedAverage(emitter.hits);
    }
    return out;
}
PlaybackSolution ListenerRayTracer::playback(const runtime::SoundEmitter& emitter,const WeightedAverage& avg,
                                               int totalSurfaceHits,const ListenerState& listener,
                                               const Vec3& listenerVelocity,const Vec3& emitterVelocity,
                                               const runtime::WorldQuery& world,const config::SppConfig& cfg) {
    PlaybackSolution p{};
    p.targetPosition=avg.totalWeight==0.0?emitter.position:listener.eyePosition+avg.averageDirection*avg.averageDistance;
    if(cfg.attenuationType==config::AttenuationType::VercidiumInverseSquare) {
        p.confidence=static_cast<double>(avg.rayCount)/std::max(totalSurfaceHits,1);
        p.distanceAttenuation=1.0/std::pow(std::max(avg.averageDistance,0.01),2.0);
    } else if(cfg.attenuationType==config::AttenuationType::VercidiumLinear) {
        p.confidence=static_cast<double>(avg.rayCount)/std::max(totalSurfaceHits,1);
        p.distanceAttenuation=1.0/std::max(avg.averageDistance,0.01);
    } else {
        p.confidence=avg.totalWeight/std::max(cfg.raysCast,1)*cfg.raysBounced;
    }
    p.muffle=cfg.permeation?avg.averageMuffle:1.0;
    if(cfg.permeation && cfg.shortcutDirectionality) {
        const double count=runtime::countWeightedBlocks(world,listener.eyePosition,emitter.position,cfg);
        if(count==0.0) { p.targetPosition=emitter.position; p.confidence=1.0; }
    }
    p.gain=emitter.volume*cfg.volumeMultiplier*p.confidence*p.distanceAttenuation*p.muffle;
    const double doppler=(emitter.relative||emitter.masterCategory)?1.0
        :dopplerFactor(listener.eyePosition,emitter.position,listenerVelocity,emitterVelocity,cfg);
    p.pitch=emitter.pitch*doppler;
    if(!std::isfinite(p.gain)||p.gain<0.0) p.gain=0.0;
    if(!cfg.permeation) {
        const double floor=(emitter.tickable?0.01:0.001);
        p.gain=std::clamp(p.gain,floor,1.0);
        if(!emitter.tickable) p.pitch=std::clamp(p.pitch,0.5,2.0);
    } else if(!emitter.tickable) {
        p.gain=std::max(0.01,p.gain);
    }
    if(!std::isfinite(p.pitch)||p.pitch<=0.0) p.pitch=emitter.pitch;
    return p;
}
} // namespace spp::acoustics
