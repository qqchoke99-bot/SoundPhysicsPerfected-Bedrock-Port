// Device gate for the OpenAL EFX path. Built only with SPP_ENABLE_OPENAL_EFX.
//
// This is a separate shared library, spp_openal_probe. The mod dlopen()s it at
// load time, so a missing or unloadable libopenal.so disables only this probe.
// The mod itself never links OpenAL. The probe does not touch FMOD and does not
// change any game audio. It runs the renderer's passthrough check on an
// ALC_SOFT_loopback device and reports what the loader actually found.
#include <cmath>
#include <cstddef>
#include <cstdarg>
#include <cstdio>

#include <AL/al.h>

#include "audio/WetRenderer.hpp"

namespace {

constexpr int kRate = 48000;
constexpr std::size_t kBlock = 480;
constexpr int kBlocks = 16;
constexpr float kDc = 0.25f;
constexpr spp::runtime::AudioSourceHandle kHandle = 1;

// Appends to the report without overrunning `cap`.
struct Report {
    char *buf;
    std::size_t cap;
    std::size_t used = 0;

    void add(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
};

void Report::add(const char *fmt, ...) {
    if (buf == nullptr || cap == 0 || used + 1 >= cap) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(buf + used, cap - used, fmt, args);
    va_end(args);
    if (n > 0) {
        used = (static_cast<std::size_t>(n) < cap - used) ? used + static_cast<std::size_t>(n) : cap - 1;
    }
}

} // namespace

extern "C" __attribute__((visibility("default"))) int spp_openal_probe(char *report, std::size_t cap) noexcept {
    Report out{report, cap};
    if (report != nullptr && cap > 0) {
        report[0] = '\0';
    }

    spp_bedrock::audio::WetRenderer renderer;
    if (!renderer.init(kRate, kBlock)) {
        out.add("FAIL init: ALC_SOFT_loopback, mono float32, or AL_EXT_FLOAT32 unavailable\n");
        return 1;
    }
    out.add("OpenAL version: %s\n", reinterpret_cast<const char *>(alGetString(AL_VERSION)));
    out.add("OpenAL renderer: %s\n", reinterpret_cast<const char *>(alGetString(AL_RENDERER)));
    out.add("loopback: %d Hz, block %zu frames\n", kRate, kBlock);

    if (!renderer.registerSource(kHandle)) {
        out.add("FAIL registerSource\n");
        renderer.shutdown();
        return 1;
    }
    renderer.adapter().applyLowPass(kHandle, spp::runtime::LowPassParameters{1.0f, 1.0f});

    // Passthrough: a DC block is rendered with direct gain 1. The wet output lags
    // by one block, so the last valid block must carry the same DC value.
    float dry[kBlock];
    float wet[kBlock];
    float lastWet = 0.0f;
    bool haveWet = false;
    for (int b = 0; b < kBlocks; ++b) {
        for (auto &v : dry) {
            v = kDc;
        }
        bool valid = false;
        if (!renderer.renderBlock(kHandle, dry, wet, valid)) {
            out.add("FAIL renderBlock at block %d\n", b);
            renderer.releaseSource(kHandle);
            renderer.shutdown();
            return 3;
        }
        if (valid) {
            lastWet = wet[kBlock / 2];
            haveWet = true;
        }
    }
    const unsigned long long alErrors = static_cast<unsigned long long>(renderer.adapter().stats().alErrors);
    const unsigned long long renderFailures = static_cast<unsigned long long>(renderer.renderFailures());
    out.add("passthrough: wet=%.6f expected=%.6f al_errors=%llu render_failures=%llu\n",
            static_cast<double>(lastWet), static_cast<double>(kDc), alErrors, renderFailures);

    renderer.releaseSource(kHandle);
    renderer.shutdown();

    if (!haveWet || alErrors != 0 || renderFailures != 0) {
        out.add("FAIL: AL errors or render failures\n");
        return 3;
    }
    if (std::fabs(lastWet - kDc) > 1e-3f) {
        out.add("FAIL: passthrough level differs from the DC input\n");
        return 2;
    }
    out.add("PASS\n");
    return 0;
}
