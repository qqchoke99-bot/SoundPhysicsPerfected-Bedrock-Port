#pragma once
#include "spp/acoustics/RoomReverb.hpp"
#include "spp/math/Vec3.hpp"
#include <cstdint>

namespace spp::runtime {
using AudioSourceHandle=std::uint64_t;

struct SpatialSourceState {
    spp::math::Vec3 position{};
    double gain=1.0;
    double pitch=1.0;
    bool relative=false;
};

// Narrow contract between SPP's portable acoustic model and the target audio
// engine. A Bedrock/FMOD implementation must translate the EAX-shaped SPP
// controls or provide a measured custom DSP equivalent; this interface itself
// does not claim FMOD compatibility or create an audio source.
class AudioBackend {
public:
    virtual ~AudioBackend()=default;
    virtual bool isValid(AudioSourceHandle source) const=0;
    virtual bool setSpatialState(AudioSourceHandle source,
                                 const SpatialSourceState& state)=0;
    virtual bool applyDirectMuffle(AudioSourceHandle source,
                                   const acoustics::MuffleFilterParameters& parameters)=0;
    virtual bool applyReverb(AudioSourceHandle source,
                             const acoustics::EaxReverbParameters& parameters)=0;
    virtual void resetEffects(AudioSourceHandle source)=0;
};

} // namespace spp::runtime
