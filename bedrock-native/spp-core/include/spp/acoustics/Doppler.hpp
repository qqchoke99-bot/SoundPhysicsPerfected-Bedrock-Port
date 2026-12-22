#pragma once
#include "spp/config/SppConfig.hpp"
#include "spp/math/Vec3.hpp"
#include <cstdint>

namespace spp::acoustics {
using spp::math::Vec3;
struct DopplerSample {
    Vec3 position{}, velocity{};
    std::uint64_t tick=0;
    bool initialized=false;
};
Vec3 sampledVelocity(const Vec3& currentPosition, std::uint64_t currentTick,
                     DopplerSample& sample, const config::SppConfig& cfg);
double dopplerFactor(const Vec3& listenerPosition, const Vec3& sourcePosition,
                     const Vec3& listenerVelocity, const Vec3& emitterVelocity,
                     const config::SppConfig& cfg);
} // namespace spp::acoustics
