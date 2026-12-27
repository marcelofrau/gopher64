#pragma once

#include <cstdint>
#include <cstring>
#include <smmintrin.h>

// UWP-PORT: hidden RDRAM can be uncached for the CPU, where memcpy reads a few
// bytes at a time. Netplay saves a state every few frames. (D-46)
__attribute__((target("sse4.1"))) static inline void
g64_uwp_read_gpu_memory(uint8_t *dst, const uint8_t *src, size_t size) {
  size_t i = 0;
  if ((reinterpret_cast<uintptr_t>(src) & 15) == 0) {
    for (; i + 64 <= size; i += 64) {
      auto *line = reinterpret_cast<__m128i *>(const_cast<uint8_t *>(src + i));
      const __m128i a = _mm_stream_load_si128(line);
      const __m128i b = _mm_stream_load_si128(line + 1);
      const __m128i c = _mm_stream_load_si128(line + 2);
      const __m128i d = _mm_stream_load_si128(line + 3);
      auto *out = reinterpret_cast<__m128i *>(dst + i);
      _mm_storeu_si128(out, a);
      _mm_storeu_si128(out + 1, b);
      _mm_storeu_si128(out + 2, c);
      _mm_storeu_si128(out + 3, d);
    }
  }
  memcpy(dst + i, src + i, size - i);
}
