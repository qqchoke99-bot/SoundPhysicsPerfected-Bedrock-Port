#include "runtime/BedrockWorld.h"
#include "runtime/PointerTag.hpp"
#include "runtime/StateVector.hpp"
#include "runtime/BlockKey.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <pl/memory/Vtable.hpp>

namespace spp_bedrock {
namespace {

using spp::math::Vec3;

constexpr std::size_t kClientGetRegionSlot = 30;
constexpr std::size_t kClientGetLocalPlayerSlot = 31;
constexpr std::size_t kBlockSourceIsSolidSlot = 54;
constexpr std::size_t kActorStateVectorOffset = 0x228;

struct BlockPos {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
};

using GetRegionFn = void *(*)(void *);
using GetLocalPlayerFn = void *(*)(void *);
using IsSolidFn = bool (*)(void *, const BlockPos &);

template <class Fn> Fn vtableFn(const void *object, std::size_t slot) {
    if (object == nullptr || !isReadable(object, sizeof(void *)))
        return nullptr;
    void *vtable = nullptr;
    std::memcpy(&vtable, tag::untagPointer(object), sizeof(vtable));
    if (vtable == nullptr || !isReadable(vtable, (slot + 1) * sizeof(void *)))
        return nullptr;
    void *fn = nullptr;
    std::memcpy(&fn, static_cast<const std::byte *>(tag::untagPointer(vtable)) + slot * sizeof(void *), sizeof(fn));
    return reinterpret_cast<Fn>(fn);
}

bool finiteWorld(const Vec3 &v) {
    return v.finite() && std::abs(v.x) < 3.0e7 && std::abs(v.y) < 3.0e7 && std::abs(v.z) < 3.0e7;
}

int cellOf(double v) { return static_cast<int>(std::floor(v)); }

bool rangesContain(const std::vector<std::pair<std::uintptr_t, std::uintptr_t>> &ranges, std::uintptr_t begin,
                   std::uintptr_t end) {
    for (const auto &[rangeBegin, rangeEnd] : ranges) {
        if (begin >= rangeBegin && end <= rangeEnd)
            return true;
    }
    return false;
}

} // namespace

bool isReadable(const void *ptr, std::size_t len) {
    if (ptr == nullptr || len == 0)
        return false;
    const auto begin = tag::untagAddress(reinterpret_cast<std::uintptr_t>(ptr));
    const auto end = begin + len;
    if (end < begin)
        return false;

    static std::mutex mutex;
    static std::vector<std::pair<std::uintptr_t, std::uintptr_t>> ranges;

    std::lock_guard<std::mutex> lock(mutex);
    if (rangesContain(ranges, begin, end))
        return true;
    // Refresh the snapshot on a miss (mappings change as the game loads).
    ranges.clear();
    std::ifstream maps("/proc/self/maps");
    std::string line;
    while (std::getline(maps, line)) {
        unsigned long long lo = 0, hi = 0;
        char perms[5] = {};
        if (std::sscanf(line.c_str(), "%llx-%llx %4s", &lo, &hi, perms) != 3)
            continue;
        if (perms[0] != 'r')
            continue;
        ranges.emplace_back(static_cast<std::uintptr_t>(lo), static_cast<std::uintptr_t>(hi));
    }
    return rangesContain(ranges, begin, end);
}

void *BedrockWorld::regionForClient(void *clientInstance) {
    const auto fn = vtableFn<GetRegionFn>(clientInstance, kClientGetRegionSlot);
    if (fn == nullptr)
        return nullptr;
    void *region = nullptr;
    try {
        region = fn(clientInstance);
    } catch (...) {
        return nullptr;
    }
    if (region == nullptr || region == clientInstance)
        return nullptr;
    return isReadable(region, sizeof(void *)) ? region : nullptr;
}

BedrockWorld::PlayerLookup BedrockWorld::lookupLocalPlayer(void *clientInstance, void **player) {
    if (player != nullptr)
        *player = nullptr;
    const auto fn = vtableFn<GetLocalPlayerFn>(clientInstance, kClientGetLocalPlayerSlot);
    if (fn == nullptr)
        return PlayerLookup::NoGetter;
    void *raw = nullptr;
    try {
        raw = fn(clientInstance);
    } catch (...) {
        return PlayerLookup::CallThrew;
    }
    if (raw == nullptr)
        return PlayerLookup::Null;
    if (raw == clientInstance)
        return PlayerLookup::SameAsClient;
    if (!isReadable(raw, sizeof(void *)))
        return PlayerLookup::Unreadable;
    if (player != nullptr)
        *player = raw;
    return PlayerLookup::Ok;
}

void *BedrockWorld::localPlayerForClient(void *clientInstance) {
    void *player = nullptr;
    return lookupLocalPlayer(clientInstance, &player) == PlayerLookup::Ok ? player : nullptr;
}

std::optional<Vec3> BedrockWorld::actorEyePosition(void *actor) {
    if (actor == nullptr || !isReadable(actor, kActorStateVectorOffset + sizeof(void *)))
        return std::nullopt;
    void *component = nullptr;
    std::memcpy(&component,
                static_cast<const std::byte *>(tag::untagPointer(actor)) + kActorStateVectorOffset, sizeof(component));
    if (component == nullptr || !isReadable(component, sizeof(state::StatePosition)))
        return std::nullopt;
    state::StatePosition raw{};
    std::memcpy(&raw, tag::untagPointer(component), sizeof(raw));
    const Vec3 position{static_cast<double>(raw.x), static_cast<double>(raw.y), static_cast<double>(raw.z)};
    if (!finiteWorld(position))
        return std::nullopt;
    return position;
}

bool BedrockWorld::isSolidBlock(int x, int y, int z) const {
    if (mBlockSource == nullptr)
        return false;
    // Keep queries inside the world's vertical range.
    if (y < -64 || y >= 320)
        return false;

    std::uint64_t key = 0;
    const bool cacheable = blockkey::pack(x, y, z, key);
    if (cacheable) {
        const auto cached = mSolidCache.find(key);
        if (cached != mSolidCache.end())
            return cached->second;
    }

    // Resolve the vtable entry once. Failures are not cached, so a later call can retry.
    if (!mSolidResolved) {
        const auto resolved = vtableFn<IsSolidFn>(mBlockSource, kBlockSourceIsSolidSlot);
        if (resolved == nullptr)
            return false;
        mSolidFn = reinterpret_cast<void *>(resolved);
        mSolidResolved = true;
    }
    const auto fn = reinterpret_cast<IsSolidFn>(mSolidFn);
    bool solid = false;
    try {
        solid = fn(mBlockSource, BlockPos{x, y, z});
    } catch (...) {
        return false;
    }
    if (cacheable)
        mSolidCache.emplace(key, solid);
    return solid;
}

std::optional<spp::runtime::BlockHit> BedrockWorld::clipCollider(const Vec3 &from, const Vec3 &to,
                                                                  bool /*barrierAsAir*/) const {
    if (mBlockSource == nullptr || !from.finite() || !to.finite())
        return std::nullopt;

    // Amanatides & Woo voxel traversal. Each visited cell is tested with the
    // game's own isSolidBlockingBlock, so full blocks occlude exactly like the
    // engine. Partial shapes (slabs, stairs, ...) are approximated as full
    // cubes in 0.1.0 — see README "Known limitations".
    const Vec3 delta = to - from;
    const double length = delta.length();
    if (length < 1.0e-9)
        return std::nullopt;
    const Vec3 step{delta.x / length, delta.y / length, delta.z / length};

    int cx = cellOf(from.x);
    int cy = cellOf(from.y);
    int cz = cellOf(from.z);
    const int endX = cellOf(to.x);
    const int endY = cellOf(to.y);
    const int endZ = cellOf(to.z);

    const auto axisStep = [](double d) { return d > 0.0 ? 1 : (d < 0.0 ? -1 : 0); };
    const int stepX = axisStep(step.x);
    const int stepY = axisStep(step.y);
    const int stepZ = axisStep(step.z);

    const auto boundary = [](double origin, int cell, int s) {
        return s > 0 ? (static_cast<double>(cell) + 1.0 - origin)
                     : (s < 0 ? (origin - static_cast<double>(cell)) : 1.0e30);
    };
    double tMaxX = stepX != 0 ? boundary(from.x, cx, stepX) / std::abs(step.x) : 1.0e30;
    double tMaxY = stepY != 0 ? boundary(from.y, cy, stepY) / std::abs(step.y) : 1.0e30;
    double tMaxZ = stepZ != 0 ? boundary(from.z, cz, stepZ) / std::abs(step.z) : 1.0e30;
    const double tDeltaX = stepX != 0 ? 1.0 / std::abs(step.x) : 1.0e30;
    const double tDeltaY = stepY != 0 ? 1.0 / std::abs(step.y) : 1.0e30;
    const double tDeltaZ = stepZ != 0 ? 1.0 / std::abs(step.z) : 1.0e30;

    // Starting cell: a ray starting inside a solid block reports that block,
    // matching Level.clip behaviour closely enough for SPP's use.
    if (isSolidBlock(cx, cy, cz)) {
        spp::runtime::BlockHit hit;
        hit.point = from;
        hit.normal = Vec3{-step.x, -step.y, -step.z}.normalized();
        hit.cell = {cx, cy, cz};
        hit.shapeBounds = {{static_cast<double>(cx), static_cast<double>(cy), static_cast<double>(cz)},
                           {static_cast<double>(cx) + 1.0, static_cast<double>(cy) + 1.0,
                            static_cast<double>(cz) + 1.0}};
        hit.material = {false, false, 6.0};
        return hit;
    }

    for (int guard = 0; guard < 4096; ++guard) {
        double t = 0.0;
        Vec3 normal{};
        if (tMaxX <= tMaxY && tMaxX <= tMaxZ) {
            t = tMaxX;
            tMaxX += tDeltaX;
            cx += stepX;
            normal = {-static_cast<double>(stepX), 0.0, 0.0};
        } else if (tMaxY <= tMaxZ) {
            t = tMaxY;
            tMaxY += tDeltaY;
            cy += stepY;
            normal = {0.0, -static_cast<double>(stepY), 0.0};
        } else {
            t = tMaxZ;
            tMaxZ += tDeltaZ;
            cz += stepZ;
            normal = {0.0, 0.0, -static_cast<double>(stepZ)};
        }
        if (t > length)
            break;
        if (cx == endX && cy == endY && cz == endZ)
            break; // Reached the target cell without hitting.
        if (!isSolidBlock(cx, cy, cz))
            continue;

        spp::runtime::BlockHit hit;
        hit.point = from + step * t;
        hit.normal = normal;
        hit.cell = {cx, cy, cz};
        hit.shapeBounds = {{static_cast<double>(cx), static_cast<double>(cy), static_cast<double>(cz)},
                           {static_cast<double>(cx) + 1.0, static_cast<double>(cy) + 1.0,
                            static_cast<double>(cz) + 1.0}};
        hit.material = {false, false, 6.0};
        return hit;
    }
    return std::nullopt;
}

spp::runtime::MaterialSample BedrockWorld::sampleMaterialAt(const Vec3 &worldPosition) const {
    spp::runtime::MaterialSample sample;
    if (mBlockSource == nullptr || !worldPosition.finite()) {
        sample.isAir = true;
        return sample;
    }
    sample.isAir = !isSolidBlock(cellOf(worldPosition.x), cellOf(worldPosition.y), cellOf(worldPosition.z));
    // Per-block material data (explosion resistance, vibration tags) needs the
    // Block* from getBlock (slot 2) plus Block property offsets, which are not
    // yet verified for 1.26.62.1. The balanced default below keeps SPP's
    // permeation math well-defined until that mapping lands.
    sample.dampensVibrations = false;
    sample.explosionResistance = 6.0;
    return sample;
}

} // namespace spp_bedrock
