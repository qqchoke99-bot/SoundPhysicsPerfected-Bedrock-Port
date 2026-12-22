#pragma once

#include <cstdint>
#include <string>

// FMOD custom-DSP pass-through probe (EFX variant only, SPP_FMOD_DSP_PROBE).
//
// Purpose: prove the FMOD custom-DSP ABI on the exact target runtime before any
// wet path is connected. A pass-through DSP is attached to the master channel
// group. Its read callback copies input to output unchanged and counts calls.
// Nothing else reads or writes game audio, and no OpenAL is touched.
//
// Threading:
//   noteSystem() runs on the game thread from the playSound detour (atomic store).
//   tick() and shutdown() run on the watcher thread and take a mutex.
//   The read callback runs on FMOD's mixer thread. It only copies samples and
//   updates atomics. It never logs, allocates, locks, or touches world state.
//
// The FMOD SDK headers are not in this repo, so the FMOD C ABI used here is
// declared locally. The DSP description layout is taken from the public FMOD
// docs and SPZR's check. It is unverified on device until a probe run confirms it.
namespace spp_bedrock::fmod_dsp_probe {

enum class State : std::uint8_t { Idle, Attached, Failed, Disabled };

struct Stats {
    State state = State::Idle;
    bool systemSeen = false;
    std::uint32_t fmodVersion = 0;
    std::int32_t createRc = -1;
    std::int32_t groupRc = -1;
    std::int32_t addRc = -1;
    std::int32_t membershipBefore = -1;
    std::int32_t membershipAfter = -1;
    std::uint64_t createCallbacks = 0;
    std::uint64_t resetCallbacks = 0;
    std::uint64_t releaseCallbacks = 0;
    std::uint64_t readCalls = 0;
    std::uint64_t nonSilentReads = 0;
    std::uint64_t badReads = 0;
    std::uint32_t lastLength = 0;
    std::int32_t lastInChannels = 0;
    std::int32_t lastOutChannels = 0;
    float peak = 0.0f;
};

// Records the FMOD system pointer seen by the playSound detour.
void noteSystem(void *fmodSystem) noexcept;

// Attempts the attach once when a system is known and the probe is Idle.
// Returns true when an attempt finished during this call (success or failure).
bool tick();

// Detaches and releases the DSP if attached, then blocks further attaches until
// resume(). This stops a watcher tick that raced with disable from re-attaching.
void shutdown() noexcept;
// Allows attaching again after shutdown(). Called from enable().
void resume() noexcept;

[[nodiscard]] Stats snapshot();
[[nodiscard]] std::string statusLine();

namespace detail {
// Exposed for the host test. The FMOD mixer calls this through the DSP description.
int passthroughRead(void *state, float *inBuffer, float *outBuffer, unsigned int length, int inChannels,
                    int *outChannels) noexcept;
void resetCountersForTest() noexcept;
} // namespace detail

} // namespace spp_bedrock::fmod_dsp_probe
