#include "runtime/SourceClassify.hpp"
#include <cstdio>
using namespace spp_bedrock::classify;
static int fails = 0;
#define CHECK(cond, what)                                                                  \
    do {                                                                                   \
        bool ok_ = (cond);                                                                 \
        std::printf("%s %s\n", ok_ ? "PASS" : "FAIL", what);                             \
        if (!ok_)                                                                          \
            fails++;                                                                       \
    } while (0)

int main() {
    using K = Kind;
    CHECK(classify(true, 0x10, true, "block.stone.break") == K::World3D, "3D block sound is World3D");
    CHECK(classify(true, 0x2, true, "mob.cow.say") == K::Excluded, "loop-only bits (0x2) are not 3D");
    CHECK(classify(true, 0x3, true, "mob.cow.say") == K::Excluded, "loop bits 0x1|0x2 are not 3D");
    CHECK(classify(true, 0x08, true, "block.stone.break") == K::Excluded, "2D channel excluded");
    CHECK(classify(true, 0x18, true, "block.stone.break") == K::Excluded, "2D|3D channel excluded");
    CHECK(classify(true, 0x10, true, "ui.button.click") == K::Excluded, "ui.* 3D excluded");
    CHECK(classify(true, 0x10, true, "Menu.Open") == K::Excluded, "case-insensitive menu excluded");
    CHECK(classify(true, 0x10, true, "random.click") == K::Excluded, "click segment excluded");
    CHECK(classify(true, 0x10, true, "block.wooden_button.click_on") == K::World3D, "wooden_button not UI");
    CHECK(classify(true, 0x10, true, "uigoose.honk") == K::World3D, "uigoose not UI");
    CHECK(classify(false, 0x10, true, "block.stone.break") == K::Excluded, "unknown mode fails closed");
    CHECK(classify(true, 0x10, false, "") == K::World3D, "unknown name, 3D mode -> World3D");
    CHECK(isMenuOrUiSoundId("") == false, "empty id not UI");
    CHECK(isMenuOrUiSoundId("ui") == true, "bare ui is UI");
    CHECK(isMenuOrUiSoundId("a.") == false, "trailing dot safe");
    std::printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails != 0;
}
