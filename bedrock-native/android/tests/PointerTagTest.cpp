// Host test for the AArch64 top-byte tag strip used by BedrockWorld.
#include "runtime/PointerTag.hpp"

#include <cstdint>
#include <cstdio>

using namespace spp_bedrock::tag;

static int fails = 0;
#define CHECK(cond, what)                                                                  \
    do {                                                                                   \
        const bool ok_ = (cond);                                                           \
        std::printf("%s %s\n", ok_ ? "PASS" : "FAIL", what);                             \
        if (!ok_)                                                                          \
            fails++;                                                                       \
    } while (0)

int main() {
    // Scudo-style tagged heap address seen in the GlossHook/Scudo notes (0xb4 tag).
    const std::uintptr_t tagged = 0xb400007312345678ULL;
    const std::uintptr_t plain = 0x00007312345678ULL;
    CHECK(kUntagMask == 0x00FFFFFFFFFFFFFFULL, "mask keeps the low 56 bits");
    CHECK((tagged & kUntagMask) == plain, "mask strips the 0xb4 top byte");
    CHECK((plain & kUntagMask) == plain, "untagged address is unchanged");
#if defined(__aarch64__)
    CHECK(untagAddress(tagged) == plain, "aarch64 untagAddress strips the tag");
#else
    CHECK(untagAddress(tagged) == tagged, "host untagAddress is identity off aarch64");
#endif
    std::printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails != 0;
}
