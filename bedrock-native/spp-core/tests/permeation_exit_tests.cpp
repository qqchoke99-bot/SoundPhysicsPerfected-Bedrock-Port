// Checks that countWeightedBlocks' analytic block-exit distance matches the
// original fixed-step walk (the reference below). Each case is one block hit
// followed by no further hits.
#include "spp/runtime/WorldQuery.hpp"

#include <cmath>
#include <cstdio>
#include <optional>
#include <random>

using spp::runtime::Aabb;
using spp::runtime::BlockCell;
using spp::runtime::BlockHit;
using spp::runtime::countWeightedBlocks;
using spp::runtime::WorldQuery;
using spp::math::Vec3;

namespace {

// One hit at `hit` in box `bounds`, then nothing.
class OneHitWorld final : public WorldQuery {
  public:
    OneHitWorld(Vec3 point, Aabb bounds) : mPoint(point), mBounds(bounds) {}
    std::optional<BlockHit> clipCollider(const Vec3 &, const Vec3 &, bool) const override {
        if (mUsed)
            return std::nullopt;
        mUsed = true;
        BlockHit hit;
        hit.point = mPoint;
        hit.cell = BlockCell{-100000, -100000, -100000}; // never the end cell
        hit.shapeBounds = mBounds;
        return hit;
    }
    spp::runtime::MaterialSample sampleMaterialAt(const Vec3 &) const override { return {}; }
    std::vector<spp::runtime::SoundEmitter> activeEmitters() const override { return {}; }

  private:
    Vec3 mPoint;
    Aabb mBounds;
    mutable bool mUsed = false;
};

// Reference: the original fixed-step walk, with absorption 1 and the same distance formula.
double referenceDistance(Vec3 p0, Vec3 direction, const Aabb &bounds, double step) {
    Vec3 exitPoint = p0;
    int steps = 0;
    while (bounds.contains(exitPoint) && steps < 4096) {
        exitPoint += direction * step;
        ++steps;
    }
    if (steps >= 4096)
        return 0.0;
    return p0.distance(exitPoint);
}

} // namespace

int main() {
    std::mt19937 rng(12345);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    std::uniform_real_distribution<double> dirDist(-1.0, 1.0);

    int cases = 0, exact = 0, withinOneStep = 0, failures = 0;
    for (int i = 0; i < 2000; ++i) {
        // A random block [0,1]^3 offset to a random cell, and a point on its surface or inside.
        const double ox = std::floor(unit(rng) * 20.0), oy = std::floor(unit(rng) * 20.0),
                     oz = std::floor(unit(rng) * 20.0);
        const Aabb bounds{{ox, oy, oz}, {ox + 1.0, oy + 1.0, oz + 1.0}};
        const Vec3 p0{ox + unit(rng), oy + unit(rng), oz + unit(rng)};
        Vec3 dir{dirDist(rng), dirDist(rng), dirDist(rng)};
        const double len = dir.length();
        if (len < 1e-3)
            continue;
        dir = dir * (1.0 / len);

        spp::config::SppConfig cfg;
        cfg.useExplosionResistance = false;
        cfg.maxBlocksPermeated = 1.0e9;
        cfg.permeationStepSize = 0.0625;
        const double step = cfg.permeationStepSize;

        const Vec3 end = p0 + dir * 1000.0; // far end, never reached as a cell
        const OneHitWorld world(p0, bounds);
        const double got = countWeightedBlocks(world, p0 - dir * 0.0, end, cfg);
        const double want = referenceDistance(p0, dir, bounds, step);

        ++cases;
        const double diff = std::fabs(got - want);
        if (diff < 1e-9)
            ++exact;
        if (diff <= step + 1e-9)
            ++withinOneStep;
        else {
            ++failures;
            if (failures <= 5)
                std::printf("FAIL case %d: got %.6f want %.6f\n", i, got, want);
        }
    }
    std::printf("cases=%d exact=%d withinOneStep=%d failures=%d\n", cases, exact, withinOneStep, failures);
    const bool ok = failures == 0 && withinOneStep == cases && exact * 100 >= cases * 99;
    std::printf("%s\n", ok ? "ALL PASS" : "FAILED");
    return ok ? 0 : 1;
}
