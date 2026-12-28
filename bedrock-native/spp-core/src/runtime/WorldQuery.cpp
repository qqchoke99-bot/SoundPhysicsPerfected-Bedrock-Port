#include "spp/runtime/WorldQuery.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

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
        // Exit distance in whole permeation steps, computed analytically. This is
        // the same value the fixed-step walk produced: the first k >= 1 with
        // hit + k*step*direction outside the closed box, i.e. floor(tExit/step)+1.
        int steps=0;
        if(bounds.contains(hit->point)) {
            double tExit=std::numeric_limits<double>::infinity();
            const auto axisExit=[&](double p,double lo,double hi,double d) {
                if(d>0.0) tExit=std::min(tExit,(hi-p)/d);
                else if(d<0.0) tExit=std::min(tExit,(lo-p)/d);
            };
            axisExit(hit->point.x,bounds.min.x,bounds.max.x,direction.x);
            axisExit(hit->point.y,bounds.min.y,bounds.max.y,direction.y);
            axisExit(hit->point.z,bounds.min.z,bounds.max.z,direction.z);
            if(std::isfinite(tExit)) {
                const double k=std::floor(std::max(tExit,0.0)/step)+1.0;
                steps=(k>=4096.0)?4096:static_cast<int>(k);
            }
        }
        if(steps>=4096) break;
        const Vec3 exitPoint=hit->point+direction*(static_cast<double>(steps)*step);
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
