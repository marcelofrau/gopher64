#pragma once
#include <cstdint>
#include <cstring>

// The caller checks capacity. Multi-pair copies that cross the RAM boundary fall back to the loop.
inline bool g64_copy_rdp_batch(uint32_t *words, int &cursor, const uint8_t *ram,
                               uint32_t size, uint32_t address, unsigned pairs) {
    const uint32_t offset = address & (size - 1);
    auto *dst = words + 2 * cursor;
    // DPC addresses and RDRAM sizes are 8-byte aligned, so a single pair always fits.
    if (pairs == 1 || pairs == 2) {
        std::memcpy(dst, ram + offset, 8);
        if (pairs == 2) std::memcpy(dst + 2, ram + ((offset + 8) & (size - 1)), 8);
    } else if (pairs > (size - offset) / 8) return false;
    else if (pairs == 6) std::memcpy(dst, ram + offset, 48);
    else if (pairs == 12) std::memcpy(dst, ram + offset, 96);
    else std::memcpy(dst, ram + offset, pairs * 8);
    cursor += int(pairs);
    return true;
}
