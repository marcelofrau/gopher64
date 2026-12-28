#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <smmintrin.h>

#include "rdp_device.hpp"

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

// Reaches the private buffer without a change in the submodule: an explicit
// instantiation may name a private member.
Vulkan::BufferHandle &g64_uwp_hidden_rdram(RDP::CommandProcessor &processor);
template <Vulkan::BufferHandle RDP::CommandProcessor::*Member>
struct G64HiddenRdramAccess {
  friend Vulkan::BufferHandle &
  g64_uwp_hidden_rdram(RDP::CommandProcessor &processor) {
    return processor.*Member;
  }
};
template struct G64HiddenRdramAccess<&RDP::CommandProcessor::hidden_rdram>;

// Copies hidden RDRAM for a savestate, with the RDP idle. The CPU reads it
// directly, or the GPU first copies it to memory the CPU can cache. Which one
// is faster depends on the device (Xbox: direct reads take over 30 ms), so the
// first saves time both and the rest use the winner. (D-46)
class G64HiddenRdramReader {
public:
  void read(Vulkan::Device &device, RDP::CommandProcessor &processor,
            const void *mapped, uint8_t *dst, size_t size) {
    const auto *src = static_cast<const uint8_t *>(mapped);
    if (saves < 2) {
      const uint64_t start = SDL_GetTicksNS();
      g64_uwp_read_gpu_memory(dst, src, size);
      direct_ns = std::min(direct_ns, SDL_GetTicksNS() - start);
    } else if (saves < 5) {
      const uint64_t start = SDL_GetTicksNS();
      const bool copied = read_back(device, processor, dst, size);
      // The first one also allocates the buffer.
      if (saves > 2)
        gpu_ns = std::min(gpu_ns, SDL_GetTicksNS() - start);
      const bool same =
          copied && (saves < 4 || memcmp(dst, src, size) == 0);
      if (!same)
        g64_uwp_read_gpu_memory(dst, src, size);
      usable &= same;
      if (saves == 4) {
        use_gpu = usable && gpu_ns < direct_ns;
        char message[160];
        snprintf(message, sizeof(message),
                 "savestate: hidden RDRAM direct %llu us, through the GPU %llu "
                 "us, equal %d, using %s",
                 static_cast<unsigned long long>(direct_ns / 1000),
                 static_cast<unsigned long long>(gpu_ns / 1000), usable,
                 use_gpu ? "the GPU" : "direct");
        gopher64_uwp_log_native(message);
      }
    } else if (!use_gpu || !read_back(device, processor, dst, size)) {
      g64_uwp_read_gpu_memory(dst, src, size);
    } else if (saves == kCheck) {
      // Once more, now that the game has drawn.
      use_gpu = memcmp(dst, src, size) == 0;
      gopher64_uwp_log_native(use_gpu ? "savestate: GPU copy checked, equal"
                                      : "savestate: GPU copy differs, off");
      if (!use_gpu)
        g64_uwp_read_gpu_memory(dst, src, size);
    }
    if (saves <= kCheck)
      ++saves;
  }
  // Before the device goes away.
  void reset() { *this = {}; }

private:
  bool read_back(Vulkan::Device &device, RDP::CommandProcessor &processor,
                 uint8_t *dst, size_t size) {
    if (!buffer) {
      Vulkan::BufferCreateInfo info = {};
      info.size = size;
      info.domain = Vulkan::BufferDomain::CachedHost;
      info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      buffer = device.create_buffer(info);
      if (!buffer)
        return false;
    }
    auto cmd = device.request_command_buffer();
    cmd->barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    cmd->copy_buffer(*buffer, *g64_uwp_hidden_rdram(processor));
    cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    Vulkan::Fence fence;
    device.submit(cmd, &fence);
    fence->wait();
    const void *data =
        device.map_host_buffer(*buffer, Vulkan::MEMORY_ACCESS_READ_BIT);
    if (!data)
      return false;
    memcpy(dst, data, size);
    device.unmap_host_buffer(*buffer, Vulkan::MEMORY_ACCESS_READ_BIT);
    return true;
  }

  Vulkan::BufferHandle buffer;
  uint64_t direct_ns = UINT64_MAX, gpu_ns = UINT64_MAX;
  static constexpr int kCheck = 60;
  int saves = 0;
  bool usable = true, use_gpu = false;
};