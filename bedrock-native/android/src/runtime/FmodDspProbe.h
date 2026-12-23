#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// FMOD master-bus DSP (EFX variant only, SPP_FMOD_DSP_PROBE).
//
// The DSP is attached to the master channel group. Its mixer callback either
// copies input to output unchanged (pass-through) or runs an installed
// BlockProcessor, which adds the reverb tail. The DSP never calls OpenAL itself.
//
// Threading:
//   noteSystem() and noteUiSound() run on the game thread from the playSound
//   detour (atomic stores).
//   tick(), shutdown(), setBlockProcessor(), and snapshot() run on the watcher
//   thread and take a mutex. shutdown() also clears the processor under the
//   FMOD graph lock, so no callback is running when the processor is cleared.
//   The mixer callback runs on FMOD's mixer thread. It only copies samples,
//   updates atomics, and calls the processor. It never logs, allocates, locks,
//   or touches world state.
//
// The FMOD SDK headers are not in this repo, so the FMOD C ABI used here is
// declared locally. The DSP description layout is taken from the public FMOD
// docs and SPZR's check. The device run confirmed it on 1.26.62.1 (FMOD
// 0x00020234): createRc=0, reads and nonSilent rising, len=512, in=2.
namespace spp_bedrock::fmod_dsp_probe {

enum class State : std::uint8_t { Idle, Attached, Failed, Disabled };

// Runs on the mixer thread for each block. `in` and `out` are interleaved floats
// of `length * channels`. `gated` is true while a UI or menu sound is recent.
// The implementation must be lock-free and must not allocate, log, or block.
struct BlockProcessor {
    void (*run)(void *context, const float *in, float *out, unsigned int length, int channels,
                bool gated) noexcept;
    void *context;
};

struct Stats {
    State state = State::Idle;
    bool systemSeen = false;
    std::uint32_t fmodVersion = 0;
    std::int32_t sampleRate = 0;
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
    std::uint64_t processedReads = 0; // reads that went through the block processor
    std::uint64_t gatedReads = 0;     // processed reads while a UI sound was recent
    std::uint32_t lastLength = 0;
    std::int32_t lastInChannels = 0;
    std::int32_t lastOutChannels = 0;
    float peak = 0.0f;
};

// Records the FMOD system pointer seen by the playSound detour.
void noteSystem(void *fmodSystem) noexcept;

// Marks a UI, menu, or 2D sound as just played. The processor is gated for a
// short window after it. Called from the playSound detour.
void noteUiSound() noexcept;

// Installs (or with nullptr, clears) the block processor. The caller keeps the
// pointed-to object alive until it clears the processor.
void setBlockProcessor(const BlockProcessor *processor) noexcept;

// Attempts the attach once when a system is known and the probe is Idle.
// Returns true when an attempt finished during this call (success or failure).
bool tick();

// Clears the processor, then detaches and releases the DSP if attached. Blocks
// further attaches until resume(). This stops a watcher tick that raced with
// disable from re-attaching.
void shutdown() noexcept;

// Allows attaching again after shutdown(). Called from enable().
void resume() noexcept;

[[nodiscard]] Stats snapshot();
[[nodiscard]] std::string statusLine();

// ---- Per-channel DSPs (explicit 3D world channels only) ----
//
// A fixed pool of pass-through DSPs (kChannelSlots). attachChannel() adds one
// to a 3D channel with ChannelControl::addDSP(-1, dsp); detachChannel() removes
// it and returns the slot. Each DSP finds its slot through FMOD_DSP_STATE
// plugindata (offset 8), which the create callback sets. If that routing ever
// fails, the read counts it as unrouted and still copies audio unchanged.
//
// Pass-through unless a ChannelWetHook is installed. Off until
// setChannelTapEnabled(true); shutdown() turns it off.
//
// A slot whose removeDSP fails is kept reserved (not reused). The DSP may still
// be on the old channel, and reusing its slot would mix two channels in one
// bridge slot. Such slots are counted in removeFailed and cannot be reclaimed.
inline constexpr std::size_t kChannelSlots = 32;

struct ChannelStats {
    bool enabled = false;
    bool poolReady = false;
    bool poolFailed = false;
    std::uint32_t inUse = 0;
    std::uint64_t attached = 0;
    std::uint64_t alreadyBound = 0;
    std::uint64_t attachFailed = 0;
    std::uint64_t noSlot = 0;
    std::uint64_t detached = 0;
    std::uint64_t removeFailed = 0;
    std::uint64_t createCallbacks = 0;
    std::uint64_t reads = 0;
    std::uint64_t nonSilentReads = 0;
    std::uint64_t unroutedReads = 0;
    std::uint64_t badReads = 0;
    float peak = 0.0f;
};

void setChannelTapEnabled(bool enabled) noexcept;
// Returns the slot index, or -1 when not attached.
int attachChannel(void *fmodChannel) noexcept;
// `alive` is false when the channel has finished. Removal is still attempted,
// and any failure is counted.
void detachChannel(void *fmodChannel, bool alive) noexcept;
[[nodiscard]] ChannelStats channelSnapshot();
[[nodiscard]] std::string channelStatusLine();

// Per-channel wet path hooks (EFX variant, installed by ChannelWetPath).
//
// ChannelLifecycle: attached(slot) runs with the FMOD DSP lock held, before
// addDSP. detached(slot) runs with the lock held, before removeDSP. The mixer
// cannot be inside the wet hook while either runs, so the bridge can be
// activated and deactivated safely.
//
// ChannelWetHook: run(slot, in, out) runs on the mixer thread for each routed
// channel read. It writes `out` (length * channels floats). Lock-free.
//
// With no hooks installed the channel read is a plain copy, as before.
struct ChannelLifecycle {
    void (*attached)(void *context, int slot) noexcept;
    void (*detached)(void *context, int slot) noexcept;
    void *context;
};

struct ChannelWetHook {
    void (*run)(void *context, int slot, const float *in, float *out, unsigned int length,
                int channels) noexcept;
    void *context;
};

// The caller keeps the pointed-to object alive until it clears the hook (nullptr).
void setChannelLifecycle(const ChannelLifecycle *lifecycle) noexcept;
void setChannelWetHook(const ChannelWetHook *hook) noexcept;
// Pool slot for an attached channel, or -1.
[[nodiscard]] int slotOfChannel(void *fmodChannel) noexcept;

namespace detail {
// Exposed for the host tests. The FMOD mixer calls this through the DSP description.
// With no processor installed it copies input to output unchanged.
int mixerRead(void *state, float *inBuffer, float *outBuffer, unsigned int length, int inChannels,
              int *outChannels) noexcept;
void resetCountersForTest() noexcept;
// Per-channel read callback. Routes by FMOD_DSP_STATE plugindata to a slot.
int channelRead(void *state, float *inBuffer, float *outBuffer, unsigned int length, int inChannels,
                int *outChannels) noexcept;
void resetChannelCountersForTest() noexcept;
} // namespace detail

} // namespace spp_bedrock::fmod_dsp_probe
