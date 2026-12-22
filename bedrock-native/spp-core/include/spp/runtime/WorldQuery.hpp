#pragma once
#include "spp/config/SppConfig.hpp"
#include "spp/math/Vec3.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace spp::runtime {
using spp::math::Vec3;
struct Aabb { Vec3 min{}, max{}; bool contains(const Vec3& p) const {
    return p.x>=min.x&&p.x<=max.x&&p.y>=min.y&&p.y<=max.y&&p.z>=min.z&&p.z<=max.z;
}};
struct BlockCell { int x=0,y=0,z=0; friend bool operator==(const BlockCell&,const BlockCell&)=default; };
struct MaterialSample { bool isAir=true, dampensVibrations=false; double explosionResistance=0.0; };
struct BlockHit {
    Vec3 point{}, normal{};
    BlockCell cell{};
    Aabb shapeBounds{};
    MaterialSample material{};
};
struct SoundEmitter {
    std::int64_t id=0;
    Vec3 position{};
    double volume=1.0;
    double pitch=1.0;
    bool tickable=false;
    bool permeated=false;
    bool relative=false;
    bool masterCategory=false;
};

// Implemented by the version-locked Bedrock adapter. Collision queries must
// use Bedrock's actual collider shape (not a full-cube solidity shortcut).
class WorldQuery {
public:
    virtual ~WorldQuery()=default;
    virtual std::optional<BlockHit> clipCollider(const Vec3& from,const Vec3& to,
                                                  bool barrierAsAir) const=0;
    virtual MaterialSample sampleMaterialAt(const Vec3& worldPosition) const=0;
    virtual std::vector<SoundEmitter> activeEmitters() const=0;
};

double countWeightedBlocks(const WorldQuery& world,const Vec3& start,const Vec3& end,
                           const config::SppConfig& cfg);
} // namespace spp::runtime
