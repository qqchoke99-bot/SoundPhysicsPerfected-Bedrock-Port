#include "spp/acoustics/RayMath.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace spp::acoustics {
std::vector<Vec3> generateRayDirections(int rayCount) {
    const int count=std::max(0,rayCount);
    std::vector<Vec3> directions;
    directions.reserve(static_cast<std::size_t>(count));
    const double goldenRatio=(1.0+std::sqrt(5.0))/2.0;
    for(int i=0;i<count;++i) {
        const double theta=2.0*std::numbers::pi*static_cast<double>(i)/goldenRatio;
        const double phi=std::acos(1.0-2.0*(static_cast<double>(i)+0.5)/static_cast<double>(count));
        const double x=std::sin(phi)*std::cos(theta);
        const double y=std::cos(phi);
        const double z=std::sin(phi)*std::sin(theta);
        directions.emplace_back(x,y,z);
    }
    return directions;
}
Vec3 reflect(const Vec3& incident,const Vec3& normal) {
    return incident-normal*(2.0*incident.dot(normal));
}
double pathWeight(double currentDistance,double weightedBlockCount,double distanceToEmitter,
                  const config::SppConfig& cfg) {
    const double permeation=std::pow(cfg.permeationAbsorption,weightedBlockCount);
    const double distance=std::max(distanceToEmitter+currentDistance,0.1);
    switch(cfg.attenuationType) {
      case config::AttenuationType::InverseSquare:
      case config::AttenuationType::VercidiumInverseSquare:
      case config::AttenuationType::VercidiumLinear: // Preserve the supplied SPP implementation's current formula.
        return permeation/(distance*distance);
      case config::AttenuationType::Linear:
        return permeation/distance;
    }
    return 0.0;
}
WeightedAverage weightedAverage(const std::vector<RayHit>& hits) {
    WeightedAverage out{};
    Vec3 dirSum{};
    double distanceSum=0.0,muffleSum=0.0;
    out.rayCount=hits.size();
    for(const auto& hit:hits) {
        out.totalWeight+=hit.weight;
        distanceSum+=hit.totalDistance*hit.weight;
        muffleSum+=hit.muffleFactor*hit.weight;
        dirSum+=hit.initialDirection*hit.weight;
    }
    if(out.totalWeight==0.0) {
        out.averageDirection=dirSum;
        out.averageDistance=distanceSum;
        return out;
    }
    out.averageDistance=distanceSum/out.totalWeight;
    out.averageDirection=(dirSum/out.totalWeight).normalized();
    out.averageMuffle=muffleSum/out.totalWeight;
    return out;
}
} // namespace spp::acoustics
