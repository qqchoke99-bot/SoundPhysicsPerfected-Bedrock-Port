#pragma once

// Renders dry PCM through a source's OpenAL EFX chain using an
// ALC_SOFT_loopback device. The rendered samples are the processed ("wet")
// output.
//
// Lead-block model (why the output lags by one block here):
//   OpenAL stops a source when its queue runs dry while it is rendering. A
//   stopped source feeds no effect tail. So the renderer always keeps one
//   block queued ahead of the render position. Consequences:
//     * the first call per source primes with one silence block, and reports
//       wetValid = false;
//     * every later call returns the wet of the PREVIOUS block submitted.
//   pump() wraps this and tags each wet block with the sequence it belongs to.
//
// Limits of this milestone:
//   * Single active source. The loopback device mixes every playing source into
//     one output, so one source must render at a time.
//   * Reverb and echo use the adapter's shared slots, as documented in
//     OPENAL-EFX-ADAPTER.md.
//   * Runs on one worker thread. Never call it from FMOD's mixer thread.

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <AL/al.h>

#include "audio/OpenAlEfxAdapter.hpp"
#include "audio/PcmBridge.hpp"

namespace spp_bedrock::audio {

class WetRenderer {
  public:
    WetRenderer() = default;
    ~WetRenderer();
    WetRenderer(const WetRenderer &) = delete;
    WetRenderer &operator=(const WetRenderer &) = delete;

    // Opens the loopback device (mono float32) at `sampleRate`, with blocks of
    // `blockFrames` frames. Returns false if the device or AL_EXT_FLOAT32 is missing.
    bool init(int sampleRate, std::size_t blockFrames) noexcept;
    void shutdown() noexcept;
    [[nodiscard]] bool ready() const noexcept { return mReady; }

    OpenAlEfxAdapter &adapter() noexcept { return mAdapter; }

    bool registerSource(spp::runtime::AudioSourceHandle handle) noexcept;
    void releaseSource(spp::runtime::AudioSourceHandle handle) noexcept;

    // Submits one dry block and renders one block. `wetValid` is false on the
    // priming call, and `wet` then holds silence. Otherwise `wet` is the output
    // of the previously submitted block. Returns false on failure. The source
    // is then reset, and the next call primes again.
    bool renderBlock(spp::runtime::AudioSourceHandle handle, const float *dry, float *wet,
                     bool &wetValid) noexcept;

    // Worker loop. Pops dry blocks in order and pushes wet blocks, tagged with
    // the sequence they belong to. A sequence gap resets the source. Returns the
    // number of dry blocks processed. Must not run on the mixer thread.
    std::size_t pump(spp::runtime::AudioSourceHandle handle, SpscBlockRing &dryIn,
                     SpscBlockRing &wetOut) noexcept;

    // Pauses one source. A paused source keeps its queued lead block and is not
    // mixed into the loopback output. The worker pauses each rendered source
    // before the next one plays, so only one source is audible per render.
    void pauseSource(spp::runtime::AudioSourceHandle handle) noexcept;

    // Empties the source's queue and stops it. The next call primes again.
    void resetSource(spp::runtime::AudioSourceHandle handle) noexcept;

    [[nodiscard]] std::uint64_t renderFailures() const noexcept { return mRenderFailures; }
    [[nodiscard]] std::uint64_t gapResets() const noexcept { return mGapResets; }

  private:
    struct SourceState {
        ALuint buf[2] = {0, 0};
        int next = 0;            // index of the buffer to fill next
        bool primed = false;     // the one-block lead is queued
        bool haveLast = false;   // pump(): a dry block has been submitted
        std::uint64_t last = 0;  // pump(): sequence of the last submitted block
        std::vector<float> silence;
        std::vector<float> dryScratch;
        std::vector<float> wetScratch;
    };

    void unqueueAll(ALuint source) noexcept;
    bool queueBlock(SourceState &state, ALuint source, const float *frames) noexcept;

    OpenAlEfxAdapter mAdapter;
    std::unordered_map<spp::runtime::AudioSourceHandle, SourceState> mSources;
    std::size_t mBlockFrames = 0;
    int mSampleRate = 0;
    ALenum mFormat = 0;
    bool mReady = false;
    std::uint64_t mRenderFailures = 0;
    std::uint64_t mGapResets = 0;
};

} // namespace spp_bedrock::audio
