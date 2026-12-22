#include "spp/runtime/ExternalAudioBridge.hpp"

namespace spp::runtime {

ExternalAudioBridgeBackend::ExternalAudioBridgeBackend(ExternalAudioBridgeV1 bridge) noexcept
    : bridge_(bridge) {}

bool ExternalAudioBridgeBackend::isValid(AudioSourceHandle source) const {
    return bridge_.abiVersion == ExternalAudioBridgeV1::kAbiVersion &&
           bridge_.isValid != nullptr && bridge_.isValid(bridge_.context, source);
}

bool ExternalAudioBridgeBackend::setSpatialState(AudioSourceHandle source,
                                                  const SpatialSourceState& state) {
    return isValid(source) && bridge_.setSpatialState != nullptr &&
           bridge_.setSpatialState(bridge_.context, source, state);
}

bool ExternalAudioBridgeBackend::applyDirectMuffle(
    AudioSourceHandle source, const acoustics::MuffleFilterParameters& parameters) {
    return isValid(source) && bridge_.applyDirectMuffle != nullptr &&
           bridge_.applyDirectMuffle(bridge_.context, source, parameters);
}

bool ExternalAudioBridgeBackend::applyReverb(
    AudioSourceHandle source, const acoustics::EaxReverbParameters& parameters) {
    return isValid(source) && bridge_.applyReverb != nullptr &&
           bridge_.applyReverb(bridge_.context, source, parameters);
}

void ExternalAudioBridgeBackend::resetEffects(AudioSourceHandle source) {
    if (isValid(source) && bridge_.resetEffects != nullptr)
        bridge_.resetEffects(bridge_.context, source);
}

bool ExternalAudioBridgeBackend::applyEcho(AudioSourceHandle source,
                                            const EchoParameters& parameters) {
    return isValid(source) && bridge_.applyEcho != nullptr &&
           bridge_.applyEcho(bridge_.context, source, parameters);
}

bool ExternalAudioBridgeBackend::applyLowPass(AudioSourceHandle source,
                                               const LowPassParameters& parameters) {
    return isValid(source) && bridge_.applyLowPass != nullptr &&
           bridge_.applyLowPass(bridge_.context, source, parameters);
}

bool ExternalAudioBridgeBackend::setEfxRouting(AudioSourceHandle source,
                                                const EfxGraphState& state) {
    return isValid(source) && bridge_.setEfxRouting != nullptr &&
           bridge_.setEfxRouting(bridge_.context, source, state);
}

ExternalAudioBridgeCapabilities ExternalAudioBridgeBackend::capabilities() const noexcept {
    const bool abi = bridge_.abiVersion == ExternalAudioBridgeV1::kAbiVersion;
    return {abi && bridge_.isValid != nullptr,
            abi && bridge_.setSpatialState != nullptr,
            abi && bridge_.applyDirectMuffle != nullptr,
            abi && bridge_.applyReverb != nullptr,
            abi && bridge_.resetEffects != nullptr,
            abi && bridge_.applyEcho != nullptr,
            abi && bridge_.applyLowPass != nullptr,
            abi && bridge_.setEfxRouting != nullptr};
}

bool ExternalAudioBridgeBackend::readyForSPP() const noexcept {
    const auto c = capabilities();
    return c.valid && c.spatialState && c.directMuffle && c.reverb && c.reset;
}

bool ExternalAudioBridgeBackend::readyForFullEfx() const noexcept {
    const auto c = capabilities();
    return readyForSPP() && c.echo && c.lowPass && c.efxRouting;
}

} // namespace spp::runtime
