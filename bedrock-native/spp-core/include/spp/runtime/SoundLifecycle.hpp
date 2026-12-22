#pragma once
#include "spp/config/SppConfig.hpp"
#include "spp/math/Vec3.hpp"
#include <cstdint>
#include <cstddef>
#include <string>
#include <unordered_map>

namespace spp::runtime {
using spp::math::Vec3;

struct WrappedSoundFrame {
    Vec3 position{};
    double volume=1.0;
    double pitch=1.0;
    bool tickable=false;
    bool stopped=false;
};

struct SoundLifecycleState {
    Vec3 position{}, originalPosition{}, targetPosition{};
    Vec3 emitterVelocity{};
    double volume=1.0, targetVolume=1.0, originalVolume=1.0;
    double pitch=1.0, attenuationMultiplier=1.0;
    double permeationIndex=1.0, targetMuffle=1.0;
    std::uint64_t tickCount=1;
    std::uint64_t permeatedTickCount=0;
    bool stopped=false, blacklisted=false, emitterSampled=false;
};

struct SoundTickResult {
    bool enqueueForRaytrace=false;
    bool active=false;
};

// Mirrors RedTickableInstance and RedPermeatedSoundInstance smoothing/lifecycle
// behaviour. The game adapter is responsible for ticking the wrapped Bedrock
// sound first and supplying its current frame here.
class SoundLifecycle {
public:
    explicit SoundLifecycle(SoundLifecycleState initial={}) : state_(initial) {}

    SoundTickResult tick(const WrappedSoundFrame& wrapped, bool permeated,
                         const config::SppConfig& cfg);
    void setTarget(const Vec3& position, double volume, double muffle,
                   double attenuationMultiplier);
    void setTickBlacklistStatus(const std::string& soundName,
                                const config::SppConfig& cfg);
    double reportedVolume(const config::SppConfig& cfg) const;
    bool usesLinearVanillaAttenuation(const config::SppConfig& cfg) const noexcept;
    void updatePitch(double wrappedPitch, const Vec3& listenerPosition,
                     const Vec3& listenerVelocity, bool relative,
                     bool masterCategory, const config::SppConfig& cfg);
    const SoundLifecycleState& state() const noexcept { return state_; }
    SoundLifecycleState& state() noexcept { return state_; }

    static bool matchesBlacklist(const std::string& name,
                                 const std::vector<std::string>& entries);

private:
    void updateWrapped(const WrappedSoundFrame& wrapped,
                       const config::SppConfig& cfg);
    void updatePosition(int tickRate);
    void updateVolume(int tickRate);
    void updateMuffle(int tickRate);
    SoundLifecycleState state_{};
};

enum class CaptureDecision { PassThrough, InterceptAndQueue, QueuePermeatedFilter };
struct SoundCaptureRequest {
    std::string soundId;
    Vec3 position{};
    bool isSppWrapper=false;
    bool isPermeatedWrapper=false;
    bool attenuationNone=false;
    bool masterCategory=false;
    std::size_t currentQueueSize=0;
};
CaptureDecision decideSoundCapture(const SoundCaptureRequest& request,
                                   const Vec3& listenerEye,
                                   const config::SppConfig& cfg);

class EmitterVelocityTracker {
public:
    Vec3 sample(const std::string& key, const Vec3& position,
                std::uint64_t gameTick, const config::SppConfig& cfg);
    void reset();
private:
    struct Sample { Vec3 position{}; std::uint64_t tick=0; };
    std::unordered_map<std::string,Sample> samples_;
};

} // namespace spp::runtime
