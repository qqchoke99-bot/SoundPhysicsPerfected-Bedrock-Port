// Host test for the per-channel DSP slot pool. Pure logic, no FMOD.
#include <cstdio>

#include "runtime/ChannelDspPool.h"

namespace {
int g_failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)
} // namespace

int main() {
    using Pool = spp_bedrock::ChannelDspPool<3>;
    Pool pool;
    CHECK(Pool::capacity() == 3);
    CHECK(pool.inUse() == 0);

    // Acquire fills slots in order and find() returns the bound slot.
    const int a = pool.acquire(0x1000);
    const int b = pool.acquire(0x2000);
    CHECK(a == 0 && b == 1);
    CHECK(pool.find(0x1000) == 0 && pool.find(0x2000) == 1);
    CHECK(pool.find(0x3000) == Pool::kNone);
    CHECK(pool.inUse() == 2);

    // Zero key is never bound (it means "no channel" to the probe).
    CHECK(pool.acquire(0) == Pool::kNone);
    CHECK(pool.inUse() == 2);

    // Third slot fills the pool; the fourth acquire is refused, not overwritten.
    const int c = pool.acquire(0x4000);
    CHECK(c == 2);
    CHECK(pool.acquire(0x5000) == Pool::kNone);
    CHECK(pool.find(0x1000) == 0 && pool.find(0x4000) == 2);
    CHECK(pool.inUse() == 3);

    // Release frees the slot and the key no longer resolves.
    pool.release(1);
    CHECK(!pool.used(1));
    CHECK(pool.find(0x2000) == Pool::kNone);
    CHECK(pool.inUse() == 2);

    // A freed slot is reused by the next acquire.
    const int d = pool.acquire(0x5000);
    CHECK(d == 1);
    CHECK(pool.find(0x5000) == 1);

    // Releasing twice, or out of range, changes nothing.
    pool.release(1);
    pool.release(1);
    pool.release(-1);
    pool.release(99);
    CHECK(pool.inUse() == 2);
    CHECK(pool.used(0) && pool.used(2) && !pool.used(1));
    CHECK(!pool.used(-1) && !pool.used(99));

    // Same key released and re-acquired gets a slot again, with no double binding.
    pool.release(0);
    const int e = pool.acquire(0x1000);
    CHECK(e == 0);
    CHECK(pool.find(0x1000) == 0);
    CHECK(pool.inUse() == 2);

    if (g_failures != 0) {
        std::printf("ChannelDspPoolTest: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ChannelDspPoolTest: all checks passed\n");
    return 0;
}
