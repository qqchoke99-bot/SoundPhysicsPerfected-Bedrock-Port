#pragma once

// Connects the per-channel FMOD DSP path to the OpenAL wet worker (EFX variant).
//
// Off unless the mod config sets efxChannelWetPath (kill switch, on in the EFX build). When
// on, each attached 3D world channel's DSP output is the OpenAL-rendered block
// for that channel (the openal_full design). FMOD's own dry for that channel is
// replaced by that block. When the rendered block is not ready, the output is
// the dry block from two blocks earlier (see ChannelBridgeSet).
//
// Threading:
//   start()/stop() run on the game thread (mod enable and disable).
//   applyFrame() runs on the game thread, once per Engine trace.
//   The lifecycle and wet callbacks run inside FMOD (lock held / mixer thread).
//   The bridge and worker are process-lifetime objects, so a callback still
//   running during stop() never touches freed memory.

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "spp/acoustics/RoomReverb.hpp"

namespace spp_bedrock::wetpath {

// Starts the OpenAL loopback renderer and worker thread, then installs the FMOD
// hooks. Returns false and installs nothing when the renderer is unavailable.
bool start(int sampleRate) noexcept;
// Removes the FMOD hooks, then stops the worker. Channels still attached pass
// their audio through unchanged afterwards.
void stop() noexcept;
[[nodiscard]] bool running() noexcept;

// Applies the shared reverb send and the direct-path muffle to each listed
// channel's OpenAL source. `muffles` pairs each FMOD channel with its muffle
// factor in [0, 1]. Channels without a bridge slot are skipped. A missing
// `reverb` leaves the send unchanged.
void applyFrame(const std::optional<spp::acoustics::EaxReverbParameters> &reverb,
                const std::vector<std::pair<void *, float>> &muffles) noexcept;

[[nodiscard]] std::string statusLine();

} // namespace spp_bedrock::wetpath
