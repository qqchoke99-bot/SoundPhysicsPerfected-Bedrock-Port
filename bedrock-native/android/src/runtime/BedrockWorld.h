#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>

#include "spp/math/Vec3.hpp"
#include "spp/runtime/WorldQuery.hpp"

namespace spp_bedrock {

// Version-locked (1.26.62.1) Bedrock world adapter.
//
// Identity facts come from the dual-binary 1.26.60/1.26.62 audit
// (research/BEDROCK_26_62_RE.md in the SPZR project):
//   ClientInstance::getRegion()      vtable slot 30
//   ClientInstance::getLocalPlayer() vtable slot 31
//   Actor::mStateVectorComponent     +0x228 (mPos at +0x00, already eye height)
//   BlockSource::isSolidBlockingBlock vtable slot 54 thunk -> slot 55 impl
//
// Everything here fails open: any null/unreadable pointer yields std::nullopt
// and the caller leaves the sound to vanilla.
class BedrockWorld final : public spp::runtime::WorldQuery {
  public:
    // Resolves the BlockSource for a ClientInstance via getRegion (slot 30).
    // Returns nullptr when the client/region is unavailable.
    static void *regionForClient(void *clientInstance);

    // Resolves the LocalPlayer for a ClientInstance via getLocalPlayer (slot 31).
    static void *localPlayerForClient(void *clientInstance);
    // Same lookup, reporting why it failed (for per-reason diagnostics).
    enum class PlayerLookup : std::uint8_t { Ok, NoGetter, CallThrew, Null, SameAsClient, Unreadable };
    static PlayerLookup lookupLocalPlayer(void *clientInstance, void **player);

    // Reads the actor eye position through StateVectorComponent (+0x228).
    // Returns std::nullopt for null/unreadable/non-finite results.
    static std::optional<spp::math::Vec3> actorEyePosition(void *actor);

    explicit BedrockWorld(void *blockSource) : mBlockSource(blockSource) {}

    std::optional<spp::runtime::BlockHit> clipCollider(const spp::math::Vec3 &from,
                                                       const spp::math::Vec3 &to,
                                                       bool barrierAsAir) const override;
    spp::runtime::MaterialSample sampleMaterialAt(const spp::math::Vec3 &worldPosition) const override;
    std::vector<spp::runtime::SoundEmitter> activeEmitters() const override { return {}; }

    [[nodiscard]] bool valid() const noexcept { return mBlockSource != nullptr; }

  private:
    // BlockSource::isSolidBlockingBlock(BlockPos const&) via vtable slot 54.
    // Resolved once per instance; results are cached for this instance's
    // lifetime (one frame's trace), since the world does not change within it.
    [[nodiscard]] bool isSolidBlock(int x, int y, int z) const;

    void *mBlockSource = nullptr;
    mutable void *mSolidFn = nullptr;
    mutable bool mSolidResolved = false;
    mutable std::unordered_map<std::uint64_t, bool> mSolidCache;
};

// True when [ptr, ptr+len) lies inside a readable mapping of this process.
// The /proc/self/maps snapshot is cached and refreshed on a miss.
bool isReadable(const void *ptr, std::size_t len);

} // namespace spp_bedrock
