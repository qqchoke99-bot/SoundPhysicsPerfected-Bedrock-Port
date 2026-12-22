#include "spp/runtime/WorldQuery.hpp"
#include <algorithm>
#include <cmath>

namespace spp::runtime {
namespace {
int cellCoordinate(double v) { return static_cast<int>(std::floor(v)); }
}
double countWeightedBlocks(const WorldQuery& world,const Vec3& start,const Vec3& end,
                           const config::SppConfig& cfg) {
    double totalDistanceInBlocks=0.0;
    Vec3 currentStart=start;
    const BlockCell endCell{cellCoordinate(end.x),cellCoordinate(end.y),cellCoordinate(end.z)};
    const double step=std::max(cfg.permeationStepSize,0.001);
    // The source advances by fixed permeationStepSize until it exits the block's
    // collision-shape AABB. The finite iteration guard prevents malformed
    // native geometry from locking the game thread forever.
    for(int iteration=0;iteration<4096 && totalDistanceInBlocks<cfg.maxBlocksPermeated;++iteration) {
        const auto hit=world.clipCollider(currentStart,end,cfg.barrierAsAir);
        if(!hit) break;
        if(hit->cell==endCell) break;
        Vec3 direction=(end-currentStart).normalized();
        Aabb bounds=hit->shapeBounds;
        const bool invalidBounds=(bounds.min==bounds.max);
        if(invalidBounds) {
            bounds.min={static_cast<double>(hit->cell.x),static_cast<double>(hit->cell.y),static_cast<double>(hit->cell.z)};
            bounds.max=bounds.min+Vec3{1.0,1.0,1.0};
        }
        Vec3 exitPoint=hit->point;
        int steps=0;
        while(bounds.contains(exitPoint) && steps<4096) { exitPoint+=direction*step; ++steps; }
        if(steps>=4096) break;
        const double distanceInBlock=hit->point.distance(exitPoint);
        double absorption=1.0;
        if(cfg.useExplosionResistance) {
            absorption=hit->material.dampensVibrations?cfg.maxBlocksPermeated
                :std::min(hit->material.explosionResistance/6.0,5.0);
        }
        totalDistanceInBlocks+=distanceInBlock*absorption;
        currentStart=exitPoint+direction*0.01;
        if((end-currentStart).lengthSquared()<1.0e-8) break;
    }
    return totalDistanceInBlocks;
}
} // namespace spp::runtime
