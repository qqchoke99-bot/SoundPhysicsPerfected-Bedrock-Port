#pragma once

// Actor::mStateVectorComponent position layout on Bedrock 26.x (arm64).
// mPos is three 32-bit floats at +0x00 / +0x04 / +0x08. It already includes the
// 1.62 m standing eye height, so it is the listener eye position as-is.
// Reading it as doubles yields garbage and fails the finite check.
// Layout confirmed by SPZR's GamePosition and 26.62 slot-13 getPosition
// (ldp s0,s1,[x8]; ldr s2,[x8,#8]).

#include <cstddef>

namespace spp_bedrock::state {

struct StatePosition {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

static_assert(sizeof(StatePosition) == 12, "mPos must be three packed floats");
static_assert(offsetof(StatePosition, z) == 8, "mPos z must sit at +0x08");

} // namespace spp_bedrock::state
