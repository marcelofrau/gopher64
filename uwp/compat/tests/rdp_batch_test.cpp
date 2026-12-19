#include "../rdp_batch.h"
#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>

#ifdef NDEBUG
#error This test requires assertions.
#endif

using Buffer = std::array<uint32_t, 65536>;
static Buffer ram, result, expected;

template<bool fast>
static int append(Buffer &out, int cursor, unsigned start, unsigned pairs) {
    if (fast && g64_copy_rdp_batch(out.data(), cursor, reinterpret_cast<const uint8_t *>(ram.data()),
                                  sizeof(ram), start, pairs)) return cursor;
    do {
        start &= (sizeof(ram) - 1) & ~7u;
        out[2 * cursor] = ram[start / 4];
        out[2 * cursor + 1] = ram[start / 4 + 1];
        start += 8;
        cursor++;
    } while (--pairs);
    return cursor;
}

template<bool fast>
static void bench(unsigned pairs) {
    auto start = std::chrono::steady_clock::now();
    int cursor = 0;
    for (unsigned i = 0; i < 3000000; ++i) {
        const unsigned n = pairs ? pairs : (i % 5 == 0 ? 12 : 1);
        if (cursor + n >= 32768) cursor = 0;
        cursor = append<fast>(result, cursor, i * 248, n);
    }
    auto elapsed = std::chrono::steady_clock::now() - start;
    printf("pairs=%u fast=%d ms=%.3f check=%u\n", pairs, fast,
           std::chrono::duration<double, std::milli>(elapsed).count(), result[cursor]);
}

int main() {
    for (unsigned i = 0; i < ram.size(); i++) ram[i] = i * 1234567u;
    for (unsigned n : {1u, 2u, 4u, 6u, 12u, 14u, 20u, 22u, 32u, 32764u}) {
        for (unsigned addr : {0u, 8u, 0x3fff0u, 0x3fff8u, 0x40008u, 0xfffff8u}) {
            result.fill(0xdeadbeef);
            expected = result;
            assert(append<true>(result, 3, addr, n) == append<false>(expected, 3, addr, n));
            assert(result == expected);
        }
    }
    // Zero selects the approximate 80:20 mix of one and twelve pairs observed in Cruis'n USA.
    for (unsigned n : {0u, 1u, 2u, 6u, 12u, 22u, 32u}) {
        bench<false>(n); bench<true>(n); bench<true>(n); bench<false>(n);
    }
}
