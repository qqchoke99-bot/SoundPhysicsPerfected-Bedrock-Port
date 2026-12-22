#pragma once
#include "spp/config/SppConfig.hpp"
#include "spp/math/Vec3.hpp"
#include <cstddef>
#include <vector>

namespace spp::acoustics {
using spp::math::Vec3;
struct RayHit {
    Vec3 initialDirection{};
    double totalDistance=0.0;
    double weight=0.0;
    double muffleFactor=0.0;
    int bounces=0;
};
struct WeightedAverage {
    Vec3 averageDirection{};
    double averageDistance=0.0;
    double totalWeight=0.0;
    double averageMuffle=0.0;
    std::size_t rayCount=0;
};
std::vector<Vec3> generateRayDirections(int rayCount);
Vec3 reflect(const Vec3& incident, const Vec3& normal);
double pathWeight(double currentDistance, double weightedBlockCount, double distanceToEmitter,
                  const config::SppConfig& config);
WeightedAverage weightedAverage(const std::vector<RayHit>& hits);
} // namespace spp::acoustics
