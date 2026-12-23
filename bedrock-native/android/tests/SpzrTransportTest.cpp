// Host test for the SPZR transport files imported verbatim into src/spzr_audio.
// Those files carry GPL-3.0-only AND MIT notices. This test only checks that they
// compile and behave as SPZR documents. It does not establish SPP behaviour.
#include <cstdint>
#include <cstdio>
#include <string>

#include "spzr_audio/FmodDspAbi.hpp"
#include "spzr_audio/FmodLookup.hpp"
#include "spzr_audio/OpenAlEchoEligibility.hpp"

static int g_failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

namespace sa = sprbedrock::audio;

int main() {
    // ABI: the static_asserts in FmodDspAbi.hpp are compiled above. Spot-check the
    // same offsets SPP's device probe confirmed (read 72, paramdesc 104, size 216).
    CHECK(offsetof(sa::fmodabi::DspDescription, read) == 72);
    CHECK(offsetof(sa::fmodabi::DspDescription, parameterDescriptions) == 104);
    CHECK(sizeof(sa::fmodabi::DspDescription) == 216);

    // UI and menu classification is by whole dotted segment, case-insensitive.
    CHECK(sa::isMenuOrUiSoundId("ui.click"));
    CHECK(sa::isMenuOrUiSoundId("Menu.Open"));
    CHECK(!sa::isMenuOrUiSoundId("block.wooden_button.click_on"));
    CHECK(!sa::isMenuOrUiSoundId("mob.zombie.say"));

    // Echo eligibility: every condition must hold. Start from an all-true input.
    sa::OpenAlEchoEligibilityInput base;
    base.enabled = true;
    base.screenKnown = true;
    base.hudVisible = true;
    base.openArea = false;
    base.acousticTargetActive = true;
    base.channelMode = sa::kFmodMode3D;
    base.soundId = "block.stone.break";
    base.nsSinceLastUiSound = sa::kUiTailGuardNs;
    base.reflectionAmount = 0.5f;
    base.echoEnergy = 0.01f;
    base.echoWetDb = -40.0f;
    CHECK(sa::shouldApplyOpenAlEcho(base));
    CHECK(!sa::shouldParkOpenAlEcho(base));

    auto with = [&](auto mutate) {
        sa::OpenAlEchoEligibilityInput in = base;
        mutate(in);
        return sa::shouldApplyOpenAlEcho(in);
    };
    CHECK(!with([](auto &i) { i.enabled = false; }));
    CHECK(!with([](auto &i) { i.screenKnown = false; })); // unknown screen fails closed
    CHECK(!with([](auto &i) { i.openArea = true; }));
    CHECK(!with([](auto &i) { i.channelMode = sa::kFmodMode2D; }));
    CHECK(!with([](auto &i) { i.channelMode = sa::kFmodMode2D | sa::kFmodMode3D; }));
    CHECK(!with([](auto &i) { i.soundId = "ui.click"; }));
    CHECK(!with([](auto &i) { i.nsSinceLastUiSound = sa::kUiTailGuardNs - 1; }));
    CHECK(!with([](auto &i) { i.echoWetDb = -80.0f; }));

    // Lookup: no libfmod.so is loaded in this test process, so nothing resolves.
    namespace lookup = spzr::audio::fmod_lookup;
    CHECK(!lookup::isModuleLoaded("libfmod.so"));
    CHECK(lookup::resolveModuleSymbol("FMOD_System_Create", "libfmod.so") == nullptr);

    if (g_failures != 0) {
        std::printf("SpzrTransportTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("SpzrTransportTest: all checks passed\n");
    return 0;
}
