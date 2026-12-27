// UWP-PORT: Xbox bring-up diagnostics: frame heartbeat, hang watchdog, R-02 self-test,
// VI-distortion probe, and live HTTP probe backend (docs/xbox-port/04-vulkan-dozen.md M-01,
// 09-risks.md R-02, 23-xbox-visual-distortion-plan.md). (D-07)
#define NOMINMAX
#include "g64_diag.h"
#include "video_timing.h"
#include "g64_probe_shaders.h"

#include "device.hpp"
#include "vi_cache.h"
#include "rdp_device.hpp"
#include "../../parallel-rdp/interface.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" void gopher64_uwp_log_native(const char *message);
// UWP-PORT: VI counter maintained by the Rust side (src/ui/uwp/diag.rs). (D-07)
extern "C" uint64_t g64_uwp_vi_pulses();
extern "C" uint64_t g64_uwp_rsp_timing();
extern "C" uint64_t g64_uwp_rsp_calls();
extern "C" bool g64_uwp_record_nested_rdp(uint64_t ns);
extern "C" void g64_uwp_take_frame_timing(uint64_t *out);
extern "C" uint64_t g64_uwp_pace_timing();
extern "C" uint64_t g64_uwp_pace_calls();
extern "C" void g64_uwp_reset_timing();
extern "C" void g64_uwp_dynarec_set_enabled(uint8_t enabled);
extern "C" uint8_t g64_uwp_dynarec_enabled();
extern "C" uint64_t g64_uwp_dynarec_native_calls();
extern "C" uint64_t g64_uwp_dynarec_fallback_calls();
extern "C" uint64_t g64_uwp_dynarec_block_calls();
extern "C" uint64_t g64_uwp_dynarec_compiled_blocks();
extern "C" uint64_t g64_uwp_dynarec_superloop_entries();
extern "C" uint64_t g64_uwp_dynarec_miss_exits();
extern "C" size_t g64_uwp_event_timing(uint64_t *ns, uint64_t *calls, size_t cap);
extern "C" void g64_uwp_rsp_jit_counters(uint64_t *out);
extern "C" void g64_uwp_cpu_jit_counters(uint64_t *out);
extern "C" uint64_t g64_uwp_dynarec_cached_blocks();
extern "C" uint64_t g64_uwp_dynarec_arena_kb();
extern "C" uint64_t g64_uwp_dynarec_arena_flushes();
extern "C" uint64_t g64_uwp_dynarec_rx_to_rw();

namespace {
std::atomic<uint64_t> frame_count{0};
std::atomic<uint64_t> last_frame_ms{0};
std::atomic<bool> watchdog_running{false};
std::thread watchdog_thread;
// Emulator-thread only; reset per game in g64_uwp_watchdog_start.
uint64_t report_ms = 0;
uint64_t report_frames = 0;
uint64_t report_vi = 0;

// Cached telemetry for /status (updated on emulator thread, read under probe_state_mutex).
std::mutex probe_state_mutex;
double last_fps = 0.0;
double last_vis = 0.0;
uint32_t last_emu_fps = 0;
uint32_t last_emu_vis = 0;
G64UwpGfxConfig last_gfx_cfg{};
bool has_gfx_cfg = false;
uint32_t last_img_w = 0, last_img_h = 0, last_img_fmt = 0, last_img_usage = 0, last_img_flags = 0;
float last_vp[4] = {};
int last_r02_result = -1; // -1=untested, 0=fail, 1=ok

// Rolling per-frame QPC telemetry for /perf and /status (zero heap allocs on hot path).
struct PerfFrameSample {
  uint32_t origin = 0;
  G64Video::Sample video{};
  int present_mode = -1;
  double frame_ms = 0.0;
  double scanout_ms = 0.0;
  double blit_ms = 0.0;
  double present_ms = 0.0;
  double rdp_cmd_ms = 0.0;
  double rdp_sync_ms = 0.0;
  double rsp_exclusive_ms = 0.0;
  double rsp_rdp_cmd_ms = 0.0;
  double rsp_rdp_sync_ms = 0.0;
  double pace_ms = 0.0;
  uint64_t rsp_calls = 0;
  uint32_t rdp_cmds = 0;
  uint32_t rdp_syncs = 0;
};
constexpr size_t kPerfWindow = 120;
uint32_t vi_regs[unsigned(RDP::VIRegister::Count)] = {};
PerfFrameSample perf_ring[kPerfWindow];
size_t perf_head = 0;
size_t perf_count = 0;
uint64_t perf_total_frames = 0;
uint64_t perf_total_slow_gt20 = 0;
uint64_t perf_total_slow_gt33 = 0;
// Emulator-thread-only current-frame accumulators (QPC ticks).
uint64_t cur_frame_start_qpc = 0;
uint64_t cur_scanout_qpc = 0;
uint64_t cur_blit_qpc = 0;
uint64_t cur_present_qpc = 0;
uint64_t cur_rdp_cmd_qpc = 0;
uint64_t cur_rdp_sync_qpc = 0;
uint64_t cur_rsp_cmd_qpc = 0, cur_rsp_sync_qpc = 0;
uint32_t cur_rdp_cmds = 0;
uint32_t cur_rdp_syncs = 0;

double qpc_ticks_to_ms(uint64_t ticks) {
  static const double inv_freq_ms = [] {
    LARGE_INTEGER f = {};
    QueryPerformanceFrequency(&f);
    return f.QuadPart > 0 ? (1000.0 / double(f.QuadPart)) : 0.0;
  }();
  return double(ticks) * inv_freq_ms;
}

const char *scaling_filter_name(uint32_t f) {
  switch (f) {
  case 1: return "bilinear";
  case 2: return "sharp_bilinear";
  default: return "nearest";
  }
}

struct PerfStats {
  double avg = 0.0, min_v = 0.0, p50 = 0.0, p95 = 0.0, max_v = 0.0;
};

PerfStats compute_stats(const double *vals, size_t n) {
  PerfStats s{};
  if (n == 0) return s;
  double tmp[kPerfWindow];
  const size_t count = std::min(n, kPerfWindow);
  double sum = 0.0;
  for (size_t i = 0; i < count; ++i) {
    tmp[i] = vals[i];
    sum += vals[i];
  }
  std::sort(tmp, tmp + count);
  s.avg = sum / double(count);
  s.min_v = tmp[0];
  s.p50 = tmp[count / 2];
  s.p95 = tmp[std::min(count - 1, (count * 95) / 100)];
  s.max_v = tmp[count - 1];
  return s;
}

void reset_perf_locked() {
  perf_head = 0;
  perf_count = 0;
  perf_total_frames = 0;
  perf_total_slow_gt20 = 0;
  perf_total_slow_gt33 = 0;
}

// Live-toggleable diagnostic controls (atomics; read on emulator thread, written by /mode).
std::atomic<int> live_blit_mode{-1};      // -1=uninitialized; 0=direct, 1=copy, 2=pattern, 3=staging, 4=linear
std::atomic<int> live_blend_override{-1}; // -1=default, 0=false, 1=true
std::atomic<int> live_osd_override{-1};   // -1=default, 0=off, 1=on
std::atomic<int> live_scaling_filter{-1}; // -1=config default, 0=nearest, 1=bilinear, 2=sharp_bilinear
std::atomic<uint32_t> live_vi_disable{0};
std::atomic<bool> live_vi_disable_set{false};

// Cached CPU-uploaded synthetic pattern image for blit_mode == 2.
Vulkan::ImageHandle cached_pattern;
uint32_t cached_pattern_w = 0, cached_pattern_h = 0;

// Synchronous 1-slot request channel from HTTP probe thread -> emulator thread.
struct ProbeRequest {
  bool active = false;
  bool done = false;
  std::string kind;
  std::string arg;
  uint32_t offset = 0;
  uint32_t len = 0;
  std::vector<uint8_t> response;
  bool is_binary = false;
};
std::mutex req_mutex;
std::condition_variable req_cv;
std::atomic<bool> req_pending{false};
ProbeRequest pending_req;

void log_fmt(const char *format, unsigned long long a, unsigned long long b) {
  char message[160];
  std::snprintf(message, sizeof(message), format, a, b);
  gopher64_uwp_log_native(message);
}

int get_blit_mode() {
  int mode = live_blit_mode.load();
  if (mode >= 0) return mode;
  char val[16] = {};
  const DWORD n = GetEnvironmentVariableA("G64_PRESENT_COPY", val, sizeof(val));
  // Default 0 (direct): 2026-12-03 live probe proved RTV->SRV blit is clean (0 mismatches).
  const int initial = (n == 1 && val[0] == '1') ? 1 : 0;
  int expected = -1;
  if (live_blit_mode.compare_exchange_strong(expected, initial)) {
    gopher64_uwp_log_native(initial ? "present-copy: on (G64_PRESENT_COPY=1)"
                                    : "present-copy: off (default; RTV->SRV proven clean)");
    return initial;
  }
  return expected;
}
} // namespace

void g64_uwp_heartbeat_frame() {
  // Called only from the emulator thread (rdp_update_screen).
  const uint64_t now = GetTickCount64();
  const uint64_t now_qpc = g64_uwp_qpc_now();
  uint64_t timing[3] = {};
  g64_uwp_take_frame_timing(timing);
  if (cur_frame_start_qpc != 0 && now_qpc >= cur_frame_start_qpc) {
    PerfFrameSample sample{};
    sample.origin = vi_regs[unsigned(RDP::VIRegister::Origin)] & 0xffffffu;
    sample.video = G64Video::current;
    sample.present_mode = G64Video::present_mode;
    sample.frame_ms = qpc_ticks_to_ms(now_qpc - cur_frame_start_qpc);
    sample.scanout_ms = qpc_ticks_to_ms(cur_scanout_qpc);
    sample.blit_ms = qpc_ticks_to_ms(cur_blit_qpc);
    sample.present_ms = qpc_ticks_to_ms(cur_present_qpc);
    sample.rdp_cmd_ms = qpc_ticks_to_ms(cur_rdp_cmd_qpc);
    sample.rdp_sync_ms = qpc_ticks_to_ms(cur_rdp_sync_qpc);
    sample.rsp_exclusive_ms = double(timing[0]) / 1e6;
    sample.rsp_calls = timing[1];
    sample.pace_ms = double(timing[2]) / 1e6;
    sample.rsp_rdp_cmd_ms = qpc_ticks_to_ms(cur_rsp_cmd_qpc);
    sample.rsp_rdp_sync_ms = qpc_ticks_to_ms(cur_rsp_sync_qpc);
    sample.rdp_cmds = cur_rdp_cmds;
    sample.rdp_syncs = cur_rdp_syncs;
    std::lock_guard<std::mutex> lock(probe_state_mutex);
    perf_ring[perf_head] = sample;
    perf_head = (perf_head + 1) % kPerfWindow;
    if (perf_count < kPerfWindow) ++perf_count;
    ++perf_total_frames;
    if (sample.frame_ms > 20.0) ++perf_total_slow_gt20;
    if (sample.frame_ms > 33.33) ++perf_total_slow_gt33;
  }
  cur_frame_start_qpc = now_qpc;
  G64Video::current = {};
  cur_rsp_cmd_qpc = cur_rsp_sync_qpc = 0;
  cur_scanout_qpc = cur_blit_qpc = cur_present_qpc = cur_rdp_cmd_qpc = cur_rdp_sync_qpc = 0;
  cur_rdp_cmds = cur_rdp_syncs = 0;

  const uint64_t frames = frame_count.fetch_add(1) + 1;
  last_frame_ms.store(now);
  if (report_ms == 0) {
    report_ms = now;
    report_frames = frames;
    report_vi = g64_uwp_vi_pulses();
    gopher64_uwp_log_native("heartbeat: first frame presented");
  } else if (now - report_ms >= 2000) {
    const uint64_t elapsed_ms = now - report_ms;
    const uint64_t vi = g64_uwp_vi_pulses();
    const double fps =
        static_cast<double>(frames - report_frames) * 1000.0 / static_cast<double>(elapsed_ms);
    const double vis =
        static_cast<double>(vi - report_vi) * 1000.0 / static_cast<double>(elapsed_ms);
    {
      std::lock_guard<std::mutex> lock(probe_state_mutex);
      last_fps = fps;
      last_vis = vis;
    }
    char message[160];
    std::snprintf(message, sizeof(message), "heartbeat: frames=%llu fps=%.1f vi/s=%.1f",
                  static_cast<unsigned long long>(frames), fps, vis);
    gopher64_uwp_log_native(message);
    report_ms = now;
    report_frames = frames;
    report_vi = vi;
  }
}

void g64_uwp_watchdog_start() {
  if (watchdog_running.exchange(true)) return;
  frame_count.store(0);
  last_frame_ms.store(0);
  report_ms = 0;
  report_frames = 0;
  report_vi = g64_uwp_vi_pulses();
  cached_pattern.reset();
  cached_pattern_w = cached_pattern_h = 0;
  {
    std::lock_guard<std::mutex> lock(probe_state_mutex);
    last_fps = 0.0;
    last_vis = 0.0;
    last_emu_fps = 0;
    last_emu_vis = 0;
    reset_perf_locked();
  }
  cur_frame_start_qpc = 0;
  cur_scanout_qpc = cur_blit_qpc = cur_present_qpc = cur_rdp_cmd_qpc = cur_rdp_sync_qpc = 0;
  cur_rdp_cmds = cur_rdp_syncs = 0;
  const uint64_t start_ms = GetTickCount64();
  watchdog_thread = std::thread([start_ms] {
    uint64_t warned_ms = 0;
    while (watchdog_running.load()) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
      const uint64_t now = GetTickCount64();
      const uint64_t last = last_frame_ms.load();
      const uint64_t idle = now - (last ? last : start_ms);
      if (idle >= 5000 && now - warned_ms >= 5000) {
        warned_ms = now;
        log_fmt(last ? "watchdog: no frame presented for %llu s (frames=%llu)"
                     : "watchdog: no frame presented yet after %llu s (frames=%llu)",
                idle / 1000, frame_count.load());
      }
    }
  });
}

void g64_uwp_watchdog_stop() {
  G64Video::vi_cache = {};
  cached_pattern.reset();
  cached_pattern_w = cached_pattern_h = 0;
  if (!watchdog_running.exchange(false)) return;
  if (watchdog_thread.joinable()) watchdog_thread.join();
}

// Forward declarations for startup Stage-A probes run inside g64_uwp_r02_selftest.
namespace {
std::string run_ssbo16_probe(Vulkan::Device &device);
std::string run_single_u16_probe(Vulkan::Device &device, const char *name,
                                 const uint32_t *spv, size_t spv_bytes);
}

bool g64_uwp_r02_selftest(Vulkan::Device &device) {
  constexpr VkDeviceSize size = 64 * 1024;
  constexpr uint32_t words = size / sizeof(uint32_t);

  Vulkan::BufferCreateInfo info = {};
  info.size = size;
  info.domain = Vulkan::BufferDomain::Host; // same domain the RDP uploads RDRAM through
  info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  auto upload = device.create_buffer(info);
  info.domain = Vulkan::BufferDomain::Device;
  info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  auto gpu = device.create_buffer(info);
  info.domain = Vulkan::BufferDomain::CachedHost;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  auto readback = device.create_buffer(info);
  if (!upload || !gpu || !readback) {
    gopher64_uwp_log_native("R-02 cpu-write visibility: SKIPPED (buffer allocation failed)");
    return false;
  }

  // CPU writes through the host mapping: the pattern Xbox Series loses with WRITE_BACK memory.
  auto *dst = static_cast<uint32_t *>(device.map_host_buffer(*upload, Vulkan::MEMORY_ACCESS_WRITE_BIT));
  if (!dst) {
    gopher64_uwp_log_native("R-02 cpu-write visibility: SKIPPED (map failed)");
    return false;
  }
  for (uint32_t i = 0; i < words; i++) dst[i] = 0x9E3779B9u * (i + 1);
  device.unmap_host_buffer(*upload, Vulkan::MEMORY_ACCESS_WRITE_BIT);

  auto cmd = device.request_command_buffer();
  cmd->copy_buffer(*gpu, *upload);
  cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
  cmd->copy_buffer(*readback, *gpu);
  cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  Vulkan::Fence fence;
  device.submit(cmd, &fence);
  if (!fence || !fence->wait_timeout(5000000000ull)) {
    gopher64_uwp_log_native("R-02 cpu-write visibility: FAIL (GPU copy did not finish within 5 s)");
    device.wait_idle(); // don't release buffers the GPU may still be copying
    {
      std::lock_guard<std::mutex> lock(probe_state_mutex);
      last_r02_result = 0;
    }
    return false;
  }

  auto *src = static_cast<const uint32_t *>(device.map_host_buffer(*readback, Vulkan::MEMORY_ACCESS_READ_BIT));
  if (!src) {
    gopher64_uwp_log_native("R-02 cpu-write visibility: SKIPPED (readback map failed)");
    return false;
  }
  uint32_t mismatches = 0, first = 0, got = 0;
  for (uint32_t i = 0; i < words; i++) {
    if (src[i] != 0x9E3779B9u * (i + 1)) {
      if (!mismatches++) {
        first = i;
        got = src[i];
      }
    }
  }
  device.unmap_host_buffer(*readback, Vulkan::MEMORY_ACCESS_READ_BIT);

  char message[192];
  if (!mismatches) {
    std::snprintf(message, sizeof(message), "R-02 cpu-write visibility: ok (%u words)", words);
  } else {
    std::snprintf(message, sizeof(message),
                  "R-02 cpu-write visibility: FAIL (%u/%u words differ; first at %u got 0x%08x expected 0x%08x)",
                  mismatches, words, first, got, 0x9E3779B9u * (first + 1));
  }
  gopher64_uwp_log_native(message);
  {
    std::lock_guard<std::mutex> lock(probe_state_mutex);
    last_r02_result = mismatches == 0 ? 1 : 0;
  }
  // Run Stage-A atomic/16-bit SSBO probes at startup (before RDP ubershader dispatches) so
  // any D3D12 device removal is immediately localized in the host log.
  auto log_startup_probe = [&](const char *tag, const std::string &json) {
    gopher64_uwp_log_native((std::string("startup-probe ") + tag + ": " + json).c_str());
  };
  log_startup_probe("ssbo32_atomic",
                    run_single_u16_probe(device, "ssbo32_atomic", g64_probe_atomic32_spv, sizeof(g64_probe_atomic32_spv)));
  log_startup_probe("ssbo16_plain",
                    run_single_u16_probe(device, "ssbo16_plain", g64_probe_plain16_spv, sizeof(g64_probe_plain16_spv)));
  log_startup_probe("ssbo16", run_ssbo16_probe(device));
  return mismatches == 0;
}

// ---- VI-distortion probe & live HTTP probe helpers ----
namespace {
uint64_t vi_frame = 0;
bool vi_config_read = false;
unsigned vi_disable = 0; // bit per G64_VI_DISABLE token
std::vector<uint64_t> vi_dump_frames;

const char *const vi_tokens[] = {"aa", "scale", "serrate", "dither", "divot", "gamma"};

std::string env_utf8(const char *name) {
  char value[512] = {};
  const DWORD length = GetEnvironmentVariableA(name, value, sizeof(value));
  return length && length < sizeof(value) ? std::string(value) : std::string();
}

void vi_read_config() {
  vi_config_read = true;
  const std::string disable = env_utf8("G64_VI_DISABLE");
  for (unsigned i = 0; i < 6; i++)
    if (disable == "all" || ("," + disable + ",").find(std::string(",") + vi_tokens[i] + ",") != std::string::npos)
      vi_disable |= 1u << i;
  if (!live_vi_disable_set.load()) live_vi_disable.store(vi_disable);
  const std::string frames = env_utf8("G64_VI_DUMP_FRAMES");
  for (const char *p = frames.c_str(); *p;) {
    char *end = nullptr;
    const unsigned long long frame = std::strtoull(p, &end, 10);
    if (end == p) break;
    if (frame) vi_dump_frames.push_back(frame);
    p = *end ? end + 1 : end;
  }
  char message[256];
  std::snprintf(message, sizeof(message), "vi-probe: G64_VI_DISABLE=\"%s\" (mask=0x%x) G64_VI_DUMP_FRAMES=\"%s\" (%zu frames)",
                disable.c_str(), vi_disable, frames.c_str(), vi_dump_frames.size());
  gopher64_uwp_log_native(message);
}

// 24-bit bottom-up BMP into memory; pixels are 0x00RRGGBB.
std::vector<uint8_t> encode_bmp(unsigned width, unsigned height, const std::vector<uint32_t> &pixels) {
  const unsigned stride = (width * 3 + 3) & ~3u;
  const uint32_t data_size = stride * height, file_size = 54 + data_size;
  std::vector<uint8_t> out(file_size, 0);
  out[0] = 'B';
  out[1] = 'M';
  auto put32 = [&](size_t at, uint32_t v) { std::memcpy(out.data() + at, &v, 4); };
  put32(2, file_size);
  put32(10, 54);
  put32(14, 40);
  put32(18, width);
  put32(22, height);
  out[26] = 1;
  out[28] = 24;
  put32(34, data_size);
  uint8_t *dst = out.data() + 54;
  for (unsigned y = height; y-- > 0;) {
    for (unsigned x = 0; x < width; x++) {
      const uint32_t p = pixels[size_t(y) * width + x];
      dst[x * 3 + 0] = uint8_t(p);
      dst[x * 3 + 1] = uint8_t(p >> 8);
      dst[x * 3 + 2] = uint8_t(p >> 16);
    }
    dst += stride;
  }
  return out;
}

bool write_bmp(const std::string &path, unsigned width, unsigned height, const std::vector<uint32_t> &pixels) {
  FILE *file = nullptr;
  if (fopen_s(&file, path.c_str(), "wb") || !file) return false;
  const auto data = encode_bmp(width, height, pixels);
  const bool ok = std::fwrite(data.data(), 1, data.size(), file) == data.size();
  return std::fclose(file) == 0 && ok;
}

uint32_t fnv1a(const std::vector<uint32_t> &pixels) {
  uint32_t h = 2166136261u;
  for (uint32_t p : pixels) h = (h ^ p) * 16777619u;
  return h;
}

std::string analyze_pixels_json(const char *stage, unsigned width, unsigned height, uint32_t fmt,
                                const std::vector<uint32_t> &pixels) {
  if (!width || !height || pixels.size() < size_t(width) * height) {
    return std::string("{\"stage\":\"") + stage + "\",\"error\":\"empty image\"}";
  }
  double h_diff = 0.0, v_diff = 0.0;
  uint64_t h_cnt = 0, v_cnt = 0, non_black = 0;
  auto rgb_diff = [](uint32_t a, uint32_t b) -> int {
    int dr = std::abs(int((a >> 16) & 255) - int((b >> 16) & 255));
    int dg = std::abs(int((a >> 8) & 255) - int((b >> 8) & 255));
    int db = std::abs(int(a & 255) - int(b & 255));
    return (dr + dg + db) / 3;
  };
  for (unsigned y = 0; y < height; y++) {
    for (unsigned x = 0; x < width; x++) {
      const uint32_t p = pixels[size_t(y) * width + x];
      if ((p & 0xffffffu) != 0) non_black++;
      if (x + 1 < width) {
        h_diff += rgb_diff(p, pixels[size_t(y) * width + x + 1]);
        h_cnt++;
      }
      if (y + 1 < height) {
        v_diff += rgb_diff(p, pixels[size_t(y + 1) * width + x]);
        v_cnt++;
      }
    }
  }
  const double total = double(width) * double(height);
  const double h_avg = h_cnt ? h_diff / double(h_cnt) : 0.0;
  const double v_avg = v_cnt ? v_diff / double(v_cnt) : 0.0;
  const double non_black_pct = total > 0.0 ? (100.0 * double(non_black) / total) : 0.0;

  // Sample 8 evenly-spaced pixels on 3 rows (25%, 50%, 75%) to spot column/stripe patterns.
  std::string rows = "[";
  const unsigned sample_y[3] = {height / 4, height / 2, (height * 3) / 4};
  for (int r = 0; r < 3; r++) {
    if (r) rows += ",";
    rows += "{\"y\":" + std::to_string(sample_y[r]) + ",\"px\":[";
    for (int k = 0; k < 8; k++) {
      if (k) rows += ",";
      const unsigned x = (width * unsigned(k)) / 8;
      char hex[16];
      std::snprintf(hex, sizeof(hex), "\"%06x\"", pixels[size_t(sample_y[r]) * width + x] & 0xffffffu);
      rows += hex;
    }
    rows += "]}";
  }
  rows += "]";

  char buf[512];
  std::snprintf(buf, sizeof(buf),
                "{\"stage\":\"%s\",\"width\":%u,\"height\":%u,\"format\":%u,\"fnv1a\":\"0x%08x\","
                "\"h_diff_avg\":%.2f,\"v_diff_avg\":%.2f,\"non_black_pct\":%.2f,\"sample_rows\":",
                stage, width, height, fmt, fnv1a(pixels), h_avg, v_avg, non_black_pct);
  return std::string(buf) + rows + "}";
}

bool decode_rdram_frame(RDP::CommandProcessor &processor, const uint8_t *rdram, uint32_t rdram_size,
                        unsigned &out_w, unsigned &out_h, std::vector<uint32_t> &out_pixels) {
  processor.idle();
  const uint32_t control = vi_regs[unsigned(RDP::VIRegister::Control)];
  const uint32_t origin = vi_regs[unsigned(RDP::VIRegister::Origin)] & 0xffffff;
  const uint32_t width = vi_regs[unsigned(RDP::VIRegister::Width)] & 0xfff;
  const uint32_t v_start = vi_regs[unsigned(RDP::VIRegister::VStart)];
  const uint32_t y_scale = vi_regs[unsigned(RDP::VIRegister::YScale)] & 0xfff;
  const unsigned type = control & 3, bpp = type == 3 ? 4 : 2;
  uint32_t height = ((((v_start & 0x3ff) - ((v_start >> 16) & 0x3ff)) >> 1) * y_scale) >> 10;
  if (!height || height > 576) height = 240;
  if (width && type >= 2 && origin < rdram_size)
    height = std::min<uint32_t>(height, (rdram_size - origin) / (width * bpp));
  if (!rdram || !width || !height || type < 2) return false;
  out_w = width;
  out_h = height;
  out_pixels.resize(size_t(width) * height);
  const auto *words = reinterpret_cast<const uint32_t *>(rdram);
  const auto *halves = reinterpret_cast<const uint16_t *>(rdram);
  for (uint32_t i = 0; i < width * height; i++) {
    if (type == 3) {
      const uint32_t w = words[(origin >> 2) + i];
      out_pixels[i] = (w >> 8) & 0xffffff;
    } else {
      const uint16_t p = halves[((origin >> 1) + i) ^ 1];
      out_pixels[i] = (((p >> 11) & 31u) << 19) | (((p >> 6) & 31u) << 11) | (((p >> 1) & 31u) << 3);
    }
  }
  return true;
}

// Reads back an R8G8B8A8_UNORM (or B8G8R8A8_UNORM) image currently in SHADER_READ_ONLY_OPTIMAL,
// returning pixels as 0x00RRGGBB and restoring SHADER_READ_ONLY_OPTIMAL afterwards.
bool readback_rgba_image(Vulkan::Device &device, const Vulkan::Image &image,
                         VkImageLayout current_layout, VkImageLayout restore_layout,
                         std::vector<uint32_t> &out_pixels) {
  const uint32_t w = image.get_width();
  const uint32_t h = image.get_height();
  if (!w || !h) return false;
  Vulkan::BufferCreateInfo binfo = {};
  binfo.size = VkDeviceSize(w) * h * 4;
  binfo.domain = Vulkan::BufferDomain::CachedHost;
  binfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  auto buf = device.create_buffer(binfo);
  if (!buf) return false;

  auto cmd = device.request_command_buffer();
  cmd->image_barrier(image, current_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
  cmd->copy_image_to_buffer(*buf, image, 0, {0, 0, 0}, {w, h, 1}, 0, 0,
                            {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1});
  cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  if (restore_layout != VK_IMAGE_LAYOUT_UNDEFINED) {
    cmd->image_barrier(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, restore_layout,
                       VK_PIPELINE_STAGE_2_COPY_BIT, 0,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  }
  Vulkan::Fence fence;
  device.submit(cmd, &fence);
  if (!fence || !fence->wait_timeout(5000000000ull)) {
    device.wait_idle();
    return false;
  }

  const auto *raw = static_cast<const uint8_t *>(device.map_host_buffer(*buf, Vulkan::MEMORY_ACCESS_READ_BIT));
  if (!raw) return false;
  const bool bgra = (image.get_format() == VK_FORMAT_B8G8R8A8_UNORM || image.get_format() == VK_FORMAT_B8G8R8A8_SRGB);
  out_pixels.resize(size_t(w) * h);
  for (size_t i = 0; i < size_t(w) * h; i++) {
    const uint8_t c0 = raw[i * 4 + 0];
    const uint8_t c1 = raw[i * 4 + 1];
    const uint8_t c2 = raw[i * 4 + 2];
    const uint8_t r = bgra ? c2 : c0;
    const uint8_t g = c1;
    const uint8_t b = bgra ? c0 : c2;
    out_pixels[i] = (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
  }
  device.unmap_host_buffer(*buf, Vulkan::MEMORY_ACCESS_READ_BIT);
  return true;
}

// Builds a deterministic RGBA8888 test pattern: smooth horizontal R gradient, vertical G gradient,
// crisp diagonal white line, and 8 vertical color-bar markers on the top 16 rows.
std::vector<uint32_t> make_test_pattern_rgba(uint32_t w, uint32_t h) {
  std::vector<uint32_t> rgba(size_t(w) * h);
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      uint8_t r = uint8_t((x * 255u) / std::max(1u, w - 1u));
      uint8_t g = uint8_t((y * 255u) / std::max(1u, h - 1u));
      uint8_t b = uint8_t(((x / 32u) & 1u) ? 180u : 40u);
      if (y < 24) {
        const unsigned bar = (x * 8u) / std::max(1u, w);
        r = (bar & 4u) ? 255u : 0u;
        g = (bar & 2u) ? 255u : 0u;
        b = (bar & 1u) ? 255u : 0u;
      } else if (std::abs(int(x * h) - int(y * w)) < int(w)) {
        r = g = b = 255u;
      }
      rgba[size_t(y) * w + x] = uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | 0xff000000u;
    }
  }
  return rgba;
}

std::string run_rtv_to_srv_probe(Vulkan::Device &device, Vulkan::Program *program) {
  if (!program) return "{\"test\":\"rtv_to_srv\",\"error\":\"no blit program\"}";
  constexpr uint32_t w = 640, h = 480;
  const auto pattern_rgba = make_test_pattern_rgba(w, h);
  std::vector<uint32_t> expected_rgb(size_t(w) * h);
  for (size_t i = 0; i < expected_rgb.size(); i++) {
    const uint32_t p = pattern_rgba[i];
    expected_rgb[i] = ((p & 0xffu) << 16) | (p & 0xff00u) | ((p >> 16) & 0xffu);
  }

  // 1) CPU-uploaded immutable image (same history as OSD).
  auto up_info = Vulkan::ImageCreateInfo::immutable_2d_image(w, h, VK_FORMAT_R8G8B8A8_UNORM, false);
  Vulkan::ImageInitialData init = {pattern_rgba.data(), w, h};
  auto uploaded = device.create_image(up_info, &init);

  // 2) Intermediate RTV (same role as VI scale_image: rendered via RTV, then transitioned to SRV).
  auto rt_info = Vulkan::ImageCreateInfo::render_target(w, h, VK_FORMAT_R8G8B8A8_UNORM);
  rt_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  rt_info.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  auto src_rt = device.create_image(rt_info);
  auto dst_rt = device.create_image(rt_info);
  if (!uploaded || !src_rt || !dst_rt) {
    return "{\"test\":\"rtv_to_srv\",\"error\":\"image allocation failed\"}";
  }

  auto cmd = device.request_command_buffer();
  // Pass 1: uploaded -> src_rt (tests sampling an uploaded 640x480 image).
  cmd->image_barrier(*src_rt, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     0, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
  {
    Vulkan::RenderPassInfo rp = {};
    rp.color_attachments[0] = &src_rt->get_view();
    rp.num_color_attachments = 1;
    rp.store_attachments = 1;
    cmd->begin_render_pass(rp);
    cmd->set_program(program);
    cmd->set_opaque_state();
    cmd->set_depth_test(false, false);
    cmd->set_cull_mode(VK_CULL_MODE_NONE);
    cmd->set_texture(0, 0, uploaded->get_view(), Vulkan::StockSampler::NearestClamp);
    cmd->draw(3);
    cmd->end_render_pass();
  }
  // Transition src_rt: RTV -> SHADER_READ_ONLY (the suspect Xbox transition!).
  cmd->image_barrier(*src_rt, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

  // Pass 2: src_rt (RTV->SRV) -> dst_rt.
  cmd->image_barrier(*dst_rt, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     0, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
  {
    Vulkan::RenderPassInfo rp = {};
    rp.color_attachments[0] = &dst_rt->get_view();
    rp.num_color_attachments = 1;
    rp.store_attachments = 1;
    cmd->begin_render_pass(rp);
    cmd->set_program(program);
    cmd->set_opaque_state();
    cmd->set_depth_test(false, false);
    cmd->set_cull_mode(VK_CULL_MODE_NONE);
    cmd->set_texture(0, 0, src_rt->get_view(), Vulkan::StockSampler::NearestClamp);
    cmd->draw(3);
    cmd->end_render_pass();
  }
  Vulkan::Fence fence;
  device.submit(cmd, &fence);
  if (!fence || !fence->wait_timeout(5000000000ull)) {
    device.wait_idle();
    return "{\"test\":\"rtv_to_srv\",\"error\":\"gpu timeout\"}";
  }

  std::vector<uint32_t> src_px, dst_px;
  const bool ok1 = readback_rgba_image(device, *src_rt, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                       VK_IMAGE_LAYOUT_UNDEFINED, src_px);
  const bool ok2 = readback_rgba_image(device, *dst_rt, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                       VK_IMAGE_LAYOUT_UNDEFINED, dst_px);
  if (!ok1 || !ok2) {
    return "{\"test\":\"rtv_to_srv\",\"error\":\"readback failed\"}";
  }

  auto compare_json = [&](const std::vector<uint32_t> &got) {
    uint32_t mismatches = 0, fx = 0, fy = 0, fexp = 0, fgot = 0;
    for (uint32_t y = 0; y < h; y++) {
      for (uint32_t x = 0; x < w; x++) {
        const size_t idx = size_t(y) * w + x;
        if (got[idx] != expected_rgb[idx]) {
          if (!mismatches++) {
            fx = x;
            fy = y;
            fexp = expected_rgb[idx];
            fgot = got[idx];
          }
        }
      }
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "{\"pass\":%s,\"mismatches\":%u,\"total\":%u,\"first_x\":%u,\"first_y\":%u,"
                  "\"expected\":\"0x%06x\",\"got\":\"0x%06x\"}",
                  mismatches == 0 ? "true" : "false", mismatches, w * h, fx, fy, fexp, fgot);
    return std::string(buf);
  };

  return std::string("{\"test\":\"rtv_to_srv\",\"pass1_uploaded_to_rt\":") + compare_json(src_px) +
         ",\"pass2_rtv_to_srv\":" + compare_json(dst_px) + "}";
}

// Stage-A compute probe: tests 8-bit & 16-bit SSBO read/write + barrier (Dozen lower_int16 on Xbox wave64).
std::string run_ssbo16_probe(Vulkan::Device &device) {
  Vulkan::ResourceLayout layout = {};
  layout.sets[0].storage_buffer_mask = (1u << 0) | (1u << 1) | (1u << 2);
  auto *prog = device.request_program(g64_probe_storage_spv, sizeof(g64_probe_storage_spv), &layout);
  if (!prog) return "{\"test\":\"ssbo16\",\"error\":\"compute program creation failed\"}";

  Vulkan::BufferCreateInfo di = {};
  di.domain = Vulkan::BufferDomain::Device;
  di.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  di.size = 64;
  auto b_bytes = device.create_buffer(di);
  di.size = 128;
  auto b_halves = device.create_buffer(di);
  di.size = 256;
  auto b_results = device.create_buffer(di);

  Vulkan::BufferCreateInfo ri = {};
  ri.domain = Vulkan::BufferDomain::CachedHost;
  ri.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  ri.size = 64;
  auto r_bytes = device.create_buffer(ri);
  ri.size = 128;
  auto r_halves = device.create_buffer(ri);
  ri.size = 256;
  auto r_results = device.create_buffer(ri);
  if (!b_bytes || !b_halves || !b_results || !r_bytes || !r_halves || !r_results)
    return "{\"test\":\"ssbo16\",\"error\":\"buffer alloc failed\"}";

  auto cmd = device.request_command_buffer();
  cmd->fill_buffer(*b_bytes, 0);
  cmd->fill_buffer(*b_halves, 0);
  cmd->fill_buffer(*b_results, 0);
  cmd->barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
               VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  cmd->set_program(prog);
  cmd->set_storage_buffer(0, 0, *b_bytes);
  cmd->set_storage_buffer(0, 1, *b_halves);
  cmd->set_storage_buffer(0, 2, *b_results);
  cmd->dispatch(1, 1, 1);
  cmd->barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
  cmd->copy_buffer(*r_bytes, *b_bytes);
  cmd->copy_buffer(*r_halves, *b_halves);
  cmd->copy_buffer(*r_results, *b_results);
  cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  Vulkan::Fence fence;
  device.submit(cmd, &fence);
  if (!fence || !fence->wait_timeout(5000000000ull)) {
    device.wait_idle();
    return "{\"test\":\"ssbo16\",\"error\":\"gpu timeout\"}";
  }

  const auto *got_b = static_cast<const uint8_t *>(device.map_host_buffer(*r_bytes, Vulkan::MEMORY_ACCESS_READ_BIT));
  const auto *got_h = static_cast<const uint16_t *>(device.map_host_buffer(*r_halves, Vulkan::MEMORY_ACCESS_READ_BIT));
  const auto *got_r = static_cast<const uint32_t *>(device.map_host_buffer(*r_results, Vulkan::MEMORY_ACCESS_READ_BIT));
  if (!got_b || !got_h || !got_r) return "{\"test\":\"ssbo16\",\"error\":\"readback map failed\"}";

  uint32_t mb = 0, mh = 0, mr = 0;
  uint32_t fb_i = 0, fb_e = 0, fb_g = 0, fh_i = 0, fh_e = 0, fh_g = 0, fr_i = 0, fr_e = 0, fr_g = 0;
  for (uint32_t i = 0; i < 64; i++) {
    const uint8_t eb = uint8_t((i * 17u + 3u) & 255u);
    const uint16_t eh = uint16_t((i * 1009u + 7u) & 65535u);
    const uint32_t peer = (i + 1u) & 63u;
    const uint32_t er = 0xCA000000u | uint32_t((peer * 17u + 3u) & 255u) | (uint32_t((peer * 1009u + 7u) & 65535u) << 8);
    if (got_b[i] != eb && !mb++) { fb_i = i; fb_e = eb; fb_g = got_b[i]; }
    if (got_h[i] != eh && !mh++) { fh_i = i; fh_e = eh; fh_g = got_h[i]; }
    if (got_r[i] != er && !mr++) { fr_i = i; fr_e = er; fr_g = got_r[i]; }
  }
  device.unmap_host_buffer(*r_bytes, Vulkan::MEMORY_ACCESS_READ_BIT);
  device.unmap_host_buffer(*r_halves, Vulkan::MEMORY_ACCESS_READ_BIT);
  device.unmap_host_buffer(*r_results, Vulkan::MEMORY_ACCESS_READ_BIT);

  char out[512];
  std::snprintf(out, sizeof(out),
                "{\"test\":\"ssbo16\",\"pass\":%s,"
                "\"bytes\":{\"mismatches\":%u,\"first\":%u,\"exp\":\"0x%02x\",\"got\":\"0x%02x\"},"
                "\"halves\":{\"mismatches\":%u,\"first\":%u,\"exp\":\"0x%04x\",\"got\":\"0x%04x\"},"
                "\"results\":{\"mismatches\":%u,\"first\":%u,\"exp\":\"0x%08x\",\"got\":\"0x%08x\"}}",
                (mb == 0 && mh == 0 && mr == 0) ? "true" : "false",
                mb, fb_i, fb_e, fb_g, mh, fh_i, fh_e, fh_g, mr, fr_i, fr_e, fr_g);
  return std::string(out);
}

// Helper for single-buffer 64x uint16_t compute probes (ssbo32_atomic & ssbo16_plain).
std::string run_single_u16_probe(Vulkan::Device &device, const char *name,
                                 const uint32_t *spv, size_t spv_bytes) {
  Vulkan::ResourceLayout layout = {};
  layout.sets[0].storage_buffer_mask = (1u << 0);
  auto *prog = device.request_program(spv, spv_bytes, &layout);
  if (!prog) return std::string("{\"test\":\"") + name + "\",\"error\":\"program creation failed\"}";

  Vulkan::BufferCreateInfo di = {};
  di.domain = Vulkan::BufferDomain::Device;
  di.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  di.size = 128;
  auto dev_buf = device.create_buffer(di);

  Vulkan::BufferCreateInfo ri = {};
  ri.domain = Vulkan::BufferDomain::CachedHost;
  ri.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  ri.size = 128;
  auto read_buf = device.create_buffer(ri);
  if (!dev_buf || !read_buf) return std::string("{\"test\":\"") + name + "\",\"error\":\"alloc failed\"}";

  auto cmd = device.request_command_buffer();
  cmd->fill_buffer(*dev_buf, 0);
  cmd->barrier(VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
               VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  cmd->set_program(prog);
  cmd->set_storage_buffer(0, 0, *dev_buf);
  cmd->dispatch(1, 1, 1);
  cmd->barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
  cmd->copy_buffer(*read_buf, *dev_buf);
  cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  Vulkan::Fence fence;
  device.submit(cmd, &fence);
  if (!fence || !fence->wait_timeout(5000000000ull)) {
    device.wait_idle();
    return std::string("{\"test\":\"") + name + "\",\"error\":\"gpu timeout\"}";
  }

  const auto *got = static_cast<const uint16_t *>(device.map_host_buffer(*read_buf, Vulkan::MEMORY_ACCESS_READ_BIT));
  if (!got) return std::string("{\"test\":\"") + name + "\",\"error\":\"map failed\"}";
  uint32_t mismatches = 0, fi = 0, fexp = 0, fgot = 0;
  for (uint32_t i = 0; i < 64; i++) {
    const uint16_t exp = uint16_t((i * 1009u + 7u) & 65535u);
    if (got[i] != exp && !mismatches++) { fi = i; fexp = exp; fgot = got[i]; }
  }
  device.unmap_host_buffer(*read_buf, Vulkan::MEMORY_ACCESS_READ_BIT);

  char out[256];
  std::snprintf(out, sizeof(out),
                "{\"test\":\"%s\",\"pass\":%s,\"mismatches\":%u,\"total\":64,"
                "\"first\":%u,\"exp\":\"0x%04x\",\"got\":\"0x%04x\"}",
                name, mismatches == 0 ? "true" : "false", mismatches, fi, fexp, fgot);
  return std::string(out);
}

// Stage-A compute probe: tests local_size_x=32 + shared memory + barrier on AMD wave64.
std::string run_shared32_probe(Vulkan::Device &device) {
  Vulkan::ResourceLayout layout = {};
  layout.sets[0].storage_buffer_mask = (1u << 0);
  auto *prog = device.request_program(g64_probe_shared32_spv, sizeof(g64_probe_shared32_spv), &layout);
  if (!prog) return "{\"test\":\"shared32\",\"error\":\"compute program creation failed\"}";

  constexpr uint32_t groups = 8, count = groups * 32;
  Vulkan::BufferCreateInfo bi = {};
  bi.domain = Vulkan::BufferDomain::CachedHost;
  bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  bi.size = count * sizeof(uint32_t);
  auto out_buf = device.create_buffer(bi);
  if (!out_buf) return "{\"test\":\"shared32\",\"error\":\"buffer alloc failed\"}";

  auto cmd = device.request_command_buffer();
  cmd->set_program(prog);
  cmd->set_storage_buffer(0, 0, *out_buf);
  cmd->dispatch(groups, 1, 1);
  cmd->barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  Vulkan::Fence fence;
  device.submit(cmd, &fence);
  if (!fence || !fence->wait_timeout(5000000000ull)) {
    device.wait_idle();
    return "{\"test\":\"shared32\",\"error\":\"gpu timeout\"}";
  }

  const auto *got = static_cast<const uint32_t *>(device.map_host_buffer(*out_buf, Vulkan::MEMORY_ACCESS_READ_BIT));
  if (!got) return "{\"test\":\"shared32\",\"error\":\"readback map failed\"}";

  uint32_t mismatches = 0, fi = 0, fexp = 0, fgot = 0;
  for (uint32_t g = 0; g < groups; g++) {
    uint32_t sum = 0;
    for (uint32_t k = 0; k < 32; k++) sum += ((g << 8) | (k ^ 0x15u));
    for (uint32_t i = 0; i < 32; i++) {
      const uint32_t idx = g * 32u + i;
      const uint32_t peer_val = (g << 8) | (((i + 7u) & 31u) ^ 0x15u);
      const uint32_t exp = (peer_val << 16) ^ sum;
      if (got[idx] != exp && !mismatches++) { fi = idx; fexp = exp; fgot = got[idx]; }
    }
  }
  device.unmap_host_buffer(*out_buf, Vulkan::MEMORY_ACCESS_READ_BIT);

  char out[256];
  std::snprintf(out, sizeof(out),
                "{\"test\":\"shared32\",\"pass\":%s,\"mismatches\":%u,\"total\":%u,"
                "\"first\":%u,\"exp\":\"0x%08x\",\"got\":\"0x%08x\"}",
                mismatches == 0 ? "true" : "false", mismatches, count, fi, fexp, fgot);
  return std::string(out);
}

void vi_dump(RDP::CommandProcessor &processor, const RDP::ScanoutOptions &options, const uint8_t *rdram,
             uint32_t rdram_size) {
  std::string dir = env_utf8("G64_LOCALSTATE");
  if (dir.empty()) {
    gopher64_uwp_log_native("vi-probe: G64_LOCALSTATE not set, dump skipped");
    return;
  }
  if (dir.back() != '\\' && dir.back() != '/') dir += '\\';
  const std::string prefix = dir + "g64-vi-f" + std::to_string(vi_frame);
  char message[512];

  unsigned width = 0, height = 0;
  std::vector<uint32_t> pixels;
  const uint32_t control = vi_regs[unsigned(RDP::VIRegister::Control)];
  const uint32_t origin = vi_regs[unsigned(RDP::VIRegister::Origin)] & 0xffffff;
  const unsigned type = control & 3;
  if (decode_rdram_frame(processor, rdram, rdram_size, width, height, pixels)) {
    std::snprintf(message, sizeof(message),
                  "vi-probe: frame %llu VI control=0x%08x origin=0x%06x width=%u v_start=0x%08x x_scale=0x%08x "
                  "y_scale=0x%08x h_start=0x%08x -> %ux%u %s",
                  (unsigned long long)vi_frame, control, origin, width,
                  vi_regs[unsigned(RDP::VIRegister::VStart)],
                  vi_regs[unsigned(RDP::VIRegister::XScale)], vi_regs[unsigned(RDP::VIRegister::YScale)],
                  vi_regs[unsigned(RDP::VIRegister::HStart)], width, height,
                  type == 3 ? "RGBA8888" : type == 2 ? "RGBA5551" : "blank");
    gopher64_uwp_log_native(message);
    const bool ok = write_bmp(prefix + "-rdram.bmp", width, height, pixels);
    std::snprintf(message, sizeof(message), "vi-probe: %s-rdram.bmp %ux%u fnv=0x%08x %s", prefix.c_str(), width,
                  height, fnv1a(pixels), ok ? "written" : "WRITE FAILED");
    gopher64_uwp_log_native(message);
  }

  // Stage 2: the full VI pipeline output (extract_vram -> fetch -> divot -> scale), read back to the CPU.
  std::vector<RDP::RGBA> colors;
  unsigned out_width = 0, out_height = 0;
  processor.scanout_sync(colors, out_width, out_height, options);
  if (out_width && out_height) {
    std::vector<uint32_t> scan_pixels(colors.size());
    for (size_t i = 0; i < colors.size(); i++)
      scan_pixels[i] = (uint32_t(colors[i].r) << 16) | (uint32_t(colors[i].g) << 8) | colors[i].b;
    const bool ok = write_bmp(prefix + "-scanout.bmp", out_width, out_height, scan_pixels);
    std::snprintf(message, sizeof(message), "vi-probe: %s-scanout.bmp %ux%u fnv=0x%08x %s", prefix.c_str(),
                  out_width, out_height, fnv1a(scan_pixels), ok ? "written" : "WRITE FAILED");
  } else {
    std::snprintf(message, sizeof(message), "vi-probe: frame %llu scanout_sync returned no image",
                  (unsigned long long)vi_frame);
  }
  gopher64_uwp_log_native(message);
}
} // namespace

void g64_uwp_vi_note_register(uint32_t reg, uint32_t value) {
  if (reg < unsigned(RDP::VIRegister::Count)) vi_regs[reg] = value;
}

void g64_uwp_vi_probe(RDP::CommandProcessor &processor, RDP::ScanoutOptions &options, const uint8_t *rdram,
                      uint32_t rdram_size) {
  if (!vi_config_read) vi_read_config();
  vi_frame++;
  const uint32_t mask = live_vi_disable.load();
  if (mask & 1) options.vi.aa = false;
  if (mask & 2) options.vi.scale = false;
  if (mask & 4) options.vi.serrate = false;
  if (mask & 8) options.vi.dither_filter = false;
  if (mask & 16) options.vi.divot_filter = false;
  if (mask & 32) options.vi.gamma_dither = false;
  const int blend = live_blend_override.load();
  if (blend == 0) options.blend_previous_frame = false;
  else if (blend == 1) options.blend_previous_frame = true;
  for (uint64_t frame : vi_dump_frames)
    if (frame == vi_frame) vi_dump(processor, options, rdram, rdram_size);
}

Vulkan::ImageHandle g64_uwp_present_copy(Vulkan::Device &device, const Vulkan::ImageHandle &image) {
  if (image) {
    const auto &ci = image->get_create_info();
    std::lock_guard<std::mutex> lock(probe_state_mutex);
    last_img_w = image->get_width();
    last_img_h = image->get_height();
    last_img_fmt = uint32_t(image->get_format());
    last_img_usage = uint32_t(ci.usage);
    last_img_flags = uint32_t(ci.flags);
  }
  const int mode = get_blit_mode();
  if (!image || mode == 0 || mode == 4) return image;

  if (mode == 2) {
    const uint32_t w = image->get_width(), h = image->get_height();
    if (!cached_pattern || cached_pattern_w != w || cached_pattern_h != h) {
      const auto rgba = make_test_pattern_rgba(w, h);
      auto info = Vulkan::ImageCreateInfo::immutable_2d_image(w, h, VK_FORMAT_R8G8B8A8_UNORM, false);
      Vulkan::ImageInitialData init = {rgba.data(), w, h};
      cached_pattern = device.create_image(info, &init);
      cached_pattern_w = w;
      cached_pattern_h = h;
    }
    return cached_pattern ? cached_pattern : image;
  }

  if (mode == 3) {
    // Staging-buffer roundtrip: image -> buffer -> fresh image (forces linear detile).
    const uint32_t w = image->get_width(), h = image->get_height();
    Vulkan::BufferCreateInfo binfo = {};
    binfo.size = VkDeviceSize(w) * h * 4;
    binfo.domain = Vulkan::BufferDomain::Device;
    binfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    auto staging = device.create_buffer(binfo);
    auto info = Vulkan::ImageCreateInfo::immutable_2d_image(w, h, image->get_format());
    info.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    auto copy = device.create_image(info);
    if (!staging || !copy) return image;

    auto cmd = device.request_command_buffer();
    cmd->image_barrier(*image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_COPY_BIT,
                       VK_ACCESS_2_TRANSFER_READ_BIT);
    cmd->copy_image_to_buffer(*staging, *image, 0, {0, 0, 0}, {w, h, 1}, 0, 0,
                              {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1});
    cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    cmd->image_barrier(*copy, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_NONE, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    cmd->copy_buffer_to_image(*copy, *staging, 0, {0, 0, 0}, {w, h, 1}, 0, 0,
                              {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1});
    cmd->image_barrier(*copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    cmd->image_barrier(*image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    device.submit(cmd);
    return copy;
  }

  // mode == 1: GPU-to-GPU copy_image into a fresh SAMPLED|TRANSFER_DST image.
  auto info = Vulkan::ImageCreateInfo::immutable_2d_image(image->get_width(), image->get_height(),
                                                          image->get_format());
  info.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  info.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  auto copy = device.create_image(info);
  if (!copy) return image;

  // The VI left `image` in SHADER_READ_ONLY; it must return there because the next scanout samples it
  // as the previous frame (blend_previous_frame).
  auto cmd = device.request_command_buffer();
  cmd->image_barrier(*image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_COPY_BIT,
                     VK_ACCESS_2_TRANSFER_READ_BIT);
  cmd->image_barrier(*copy, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_NONE, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  cmd->copy_image(*copy, *image);
  cmd->image_barrier(*copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  cmd->image_barrier(*image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COPY_BIT, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  device.submit(cmd);
  return copy;
}

Vulkan::StockSampler g64_uwp_blit_sampler(uint32_t scaling_filter) {
  const int mode = get_blit_mode();
  return mode == 4 || (mode == 0 && scaling_filter != 0)
             ? Vulkan::StockSampler::LinearClamp
             : Vulkan::StockSampler::NearestClamp;
}

void g64_uwp_note_viewport(float x, float y, float w, float h) {
  std::lock_guard<std::mutex> lock(probe_state_mutex);
  last_vp[0] = x;
  last_vp[1] = y;
  last_vp[2] = w;
  last_vp[3] = h;
}

bool g64_uwp_osd_enabled(bool default_enabled) {
  const int v = live_osd_override.load();
  if (v == 0) return false;
  if (v == 1) return true;
  return default_enabled;
}

void g64_uwp_note_gfx_config(const G64UwpGfxConfig &cfg) {
  std::lock_guard<std::mutex> lock(probe_state_mutex);
  last_gfx_cfg = cfg;
  has_gfx_cfg = true;
}

void g64_uwp_note_live_video(uint32_t scaling_filter, bool crt, bool integer_scaling, bool widescreen) {
  std::lock_guard<std::mutex> lock(probe_state_mutex);
  last_gfx_cfg.scaling_filter = scaling_filter;
  last_gfx_cfg.crt = crt;
  last_gfx_cfg.integer_scaling = integer_scaling;
  last_gfx_cfg.widescreen = widescreen;
}

void g64_uwp_note_emu_fps(uint32_t fps, uint32_t vis) {
  std::lock_guard<std::mutex> lock(probe_state_mutex);
  last_emu_fps = fps;
  last_emu_vis = vis;
}

uint32_t g64_uwp_effective_scaling_filter(uint32_t configured) {
  const int ov = live_scaling_filter.load();
  return (ov >= 0 && ov <= 2) ? uint32_t(ov) : configured;
}

uint64_t g64_uwp_qpc_now() {
  LARGE_INTEGER t = {};
  QueryPerformanceCounter(&t);
  return uint64_t(t.QuadPart);
}

void g64_uwp_perf_add_scanout(uint64_t start_qpc) {
  const uint64_t end = g64_uwp_qpc_now();
  if (end >= start_qpc) cur_scanout_qpc += (end - start_qpc);
}

void g64_uwp_perf_add_blit(uint64_t start_qpc) {
  const uint64_t end = g64_uwp_qpc_now();
  if (end >= start_qpc) cur_blit_qpc += (end - start_qpc);
}

void g64_uwp_perf_add_present(uint64_t start_qpc) {
  const uint64_t end = g64_uwp_qpc_now();
  if (end < start_qpc) return;
  cur_present_qpc += end - start_qpc;
  if (G64Video::stage == G64Video::Begin) {
    G64Video::current.begin += end - start_qpc;
    // WSI begin_frame has waited for this frame context's previous submissions.
    G64Video::vi_cache.used = 0;
  }
  if (G64Video::stage == G64Video::End) G64Video::current.end += end - start_qpc;
}

static void add_rdp_interval(uint64_t start_qpc, uint64_t &total, uint64_t &nested) {
  const uint64_t end = g64_uwp_qpc_now();
  if (end < start_qpc) return;
  const uint64_t ticks = end - start_qpc;
  total += ticks;
  if (g64_uwp_record_nested_rdp(uint64_t(qpc_ticks_to_ms(ticks) * 1e6 + 0.5))) nested += ticks;
}

void g64_uwp_perf_add_rdp_cmd(uint64_t start_qpc) {
  add_rdp_interval(start_qpc, cur_rdp_cmd_qpc, cur_rsp_cmd_qpc);
  ++cur_rdp_cmds;
}

void g64_uwp_perf_add_rdp_sync(uint64_t start_qpc) {
  add_rdp_interval(start_qpc, cur_rdp_sync_qpc, cur_rsp_sync_qpc);
  ++cur_rdp_syncs;
}

void g64_uwp_probe_tick(Vulkan::Device &device, RDP::CommandProcessor &processor,
                        const RDP::ScanoutOptions &options, const Vulkan::ImageHandle &blit_src,
                        Vulkan::Program *program, const uint8_t *rdram, uint32_t rdram_size) {
  if (!req_pending.load(std::memory_order_acquire)) return;
  std::unique_lock<std::mutex> lock(req_mutex);
  if (!pending_req.active || pending_req.done) return;
  const std::string kind = pending_req.kind;
  const std::string arg = pending_req.arg;
  const uint32_t offset = pending_req.offset;
  const uint32_t len = pending_req.len;
  lock.unlock();

  std::vector<uint8_t> resp;
  bool is_bin = false;
  auto set_str = [&](const std::string &s) {
    resp.assign(s.begin(), s.end());
    is_bin = false;
  };

  if (kind == "mem") {
    if (!rdram || !rdram_size) {
      set_str("{\"error\":\"no rdram\"}");
    } else {
      const uint32_t clamped_off = std::min(offset, rdram_size);
      const uint32_t clamped_len = std::min<uint32_t>(len ? len : 256, std::min<uint32_t>(4096, rdram_size - clamped_off));
      processor.idle();
      std::string hex;
      hex.reserve(clamped_len * 2);
      static const char lut[] = "0123456789abcdef";
      for (uint32_t i = 0; i < clamped_len; i++) {
        const uint8_t b = rdram[clamped_off + i];
        hex.push_back(lut[b >> 4]);
        hex.push_back(lut[b & 15]);
      }
      unsigned w = 0, h = 0;
      std::vector<uint32_t> fb;
      uint32_t fb_fnv = 0;
      if (decode_rdram_frame(processor, rdram, rdram_size, w, h, fb)) fb_fnv = fnv1a(fb);
      char hdr[256];
      std::snprintf(hdr, sizeof(hdr),
                    "{\"rdram_size\":%u,\"offset\":%u,\"len\":%u,\"fb_w\":%u,\"fb_h\":%u,\"fb_fnv\":\"0x%08x\",\"hex\":\"",
                    rdram_size, clamped_off, clamped_len, w, h, fb_fnv);
      set_str(std::string(hdr) + hex + "\"}");
    }
  } else if (kind == "probe") {
    if (arg == "r02") {
      const bool ok = g64_uwp_r02_selftest(device);
      set_str(std::string("{\"test\":\"r02\",\"pass\":") + (ok ? "true}" : "false}"));
    } else if (arg == "rtv_to_srv") {
      set_str(run_rtv_to_srv_probe(device, program));
    } else if (arg == "ssbo16") {
      set_str(run_ssbo16_probe(device));
    } else if (arg == "ssbo32_atomic") {
      set_str(run_single_u16_probe(device, "ssbo32_atomic", g64_probe_atomic32_spv, sizeof(g64_probe_atomic32_spv)));
    } else if (arg == "ssbo16_plain") {
      set_str(run_single_u16_probe(device, "ssbo16_plain", g64_probe_plain16_spv, sizeof(g64_probe_plain16_spv)));
    } else if (arg == "shared32") {
      set_str(run_shared32_probe(device));
    } else {
      set_str("{\"error\":\"unknown probe test (use rtv_to_srv, ssbo16, ssbo32_atomic, ssbo16_plain, shared32, or r02)\"}");
    }
  } else if (kind == "analyze" || kind == "dump") {
    const bool want_bmp = (kind == "dump");
    unsigned w = 0, h = 0;
    uint32_t fmt = 0;
    std::vector<uint32_t> pixels;
    bool ok = false;

    if (arg == "rdram") {
      ok = decode_rdram_frame(processor, rdram, rdram_size, w, h, pixels);
    } else if (arg == "scanout") {
      std::vector<RDP::RGBA> colors;
      processor.scanout_sync(colors, w, h, options);
      if (w && h) {
        pixels.resize(colors.size());
        for (size_t i = 0; i < colors.size(); i++)
          pixels[i] = (uint32_t(colors[i].r) << 16) | (uint32_t(colors[i].g) << 8) | colors[i].b;
        ok = true;
      }
    } else if (arg == "blit_src") {
      if (blit_src) {
        w = blit_src->get_width();
        h = blit_src->get_height();
        fmt = uint32_t(blit_src->get_format());
        ok = readback_rgba_image(device, *blit_src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, pixels);
      }
    } else if (arg == "post_blit") {
      if (blit_src && program) {
        w = blit_src->get_width();
        h = blit_src->get_height();
        fmt = uint32_t(VK_FORMAT_R8G8B8A8_UNORM);
        auto rt_info = Vulkan::ImageCreateInfo::render_target(w, h, VK_FORMAT_R8G8B8A8_UNORM);
        rt_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        rt_info.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        auto rt = device.create_image(rt_info);
        if (rt) {
          auto cmd = device.request_command_buffer();
          cmd->image_barrier(*rt, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             0, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
          Vulkan::RenderPassInfo rp = {};
          rp.color_attachments[0] = &rt->get_view();
          rp.num_color_attachments = 1;
          rp.store_attachments = 1;
          cmd->begin_render_pass(rp);
          cmd->set_program(program);
          cmd->set_opaque_state();
          cmd->set_depth_test(false, false);
          cmd->set_cull_mode(VK_CULL_MODE_NONE);
          cmd->set_texture(0, 0, blit_src->get_view(), g64_uwp_blit_sampler(0));
          cmd->draw(3);
          cmd->end_render_pass();
          Vulkan::Fence fence;
          device.submit(cmd, &fence);
          if (fence && fence->wait_timeout(5000000000ull)) {
            ok = readback_rgba_image(device, *rt, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                     VK_IMAGE_LAYOUT_UNDEFINED, pixels);
          } else {
            device.wait_idle();
          }
        }
      }
    }

    if (!ok) {
      set_str(std::string("{\"error\":\"capture failed for stage ") + arg + "\"}");
    } else if (want_bmp) {
      resp = encode_bmp(w, h, pixels);
      is_bin = true;
    } else {
      set_str(analyze_pixels_json(arg.c_str(), w, h, fmt, pixels));
    }
  } else {
    set_str("{\"error\":\"unknown request kind\"}");
  }

  lock.lock();
  pending_req.response = std::move(resp);
  pending_req.is_binary = is_bin;
  pending_req.done = true;
  lock.unlock();
  req_cv.notify_all();
}

extern "C" {
int g64_uwp_probe_get_status(char *out, int cap) {
  if (!out || cap <= 0) return -1;
  double fps = 0.0, vis = 0.0;
  uint32_t emu_fps = 0, emu_vis = 0;
  G64UwpGfxConfig cfg{};
  bool cfg_valid = false;
  uint32_t iw = 0, ih = 0, ifmt = 0, iusage = 0, iflags = 0;
  float vp[4] = {};
  int r02 = -1;
  double f_vals[kPerfWindow], s_vals[kPerfWindow], b_vals[kPerfWindow], p_vals[kPerfWindow],
         c_vals[kPerfWindow], y_vals[kPerfWindow], o_vals[kPerfWindow];
  size_t n_samples = 0;
  uint32_t slow20 = 0, slow33 = 0;
  {
    std::lock_guard<std::mutex> lock(probe_state_mutex);
    fps = last_fps;
    vis = last_vis;
    emu_fps = last_emu_fps;
    emu_vis = last_emu_vis;
    cfg = last_gfx_cfg;
    cfg_valid = has_gfx_cfg;
    iw = last_img_w;
    ih = last_img_h;
    ifmt = last_img_fmt;
    iusage = last_img_usage;
    iflags = last_img_flags;
    std::memcpy(vp, last_vp, sizeof(vp));
    r02 = last_r02_result;
    n_samples = perf_count;
    for (size_t i = 0; i < n_samples; ++i) {
      const PerfFrameSample &s = perf_ring[i];
      f_vals[i] = s.frame_ms;
      s_vals[i] = s.scanout_ms;
      b_vals[i] = s.blit_ms;
      p_vals[i] = s.present_ms;
      c_vals[i] = s.rdp_cmd_ms;
      y_vals[i] = s.rdp_sync_ms;
      const double accounted = s.scanout_ms + s.blit_ms + s.present_ms + s.rdp_cmd_ms + s.rdp_sync_ms;
      o_vals[i] = std::max(0.0, s.frame_ms - accounted);
      if (s.frame_ms > 20.0) ++slow20;
      if (s.frame_ms > 33.33) ++slow33;
    }
  }
  const PerfStats st_f = compute_stats(f_vals, n_samples);
  const PerfStats st_s = compute_stats(s_vals, n_samples);
  const PerfStats st_b = compute_stats(b_vals, n_samples);
  const PerfStats st_p = compute_stats(p_vals, n_samples);
  const PerfStats st_c = compute_stats(c_vals, n_samples);
  const PerfStats st_y = compute_stats(y_vals, n_samples);
  const PerfStats st_o = compute_stats(o_vals, n_samples);
  const uint32_t eff_filter = g64_uwp_effective_scaling_filter(cfg.scaling_filter);

  const uint64_t now = GetTickCount64();
  const uint64_t last = last_frame_ms.load();
  const uint64_t age = last ? (now - last) : 0;
  const int n = std::snprintf(
      out, size_t(cap),
      "{\"frames\":%llu,\"vi_pulses\":%llu,\"fps\":%.1f,\"vi_per_sec\":%.1f,"
      "\"emu_fps\":%u,\"emu_vi_per_sec\":%u,\"last_frame_age_ms\":%llu,"
      "\"r02\":%d,\"dynarec_enabled\":%s,\"blit_mode\":%d,\"blend_override\":%d,\"vi_disable_mask\":%u,"
      "\"osd_override\":%d,\"scaling_filter_override\":%d,"
      "\"gfx\":{\"active\":%s,\"upscale\":%u,\"scaling_filter\":%u,\"scaling_filter_name\":\"%s\","
      "\"crt\":%s,\"ssaa\":%s,\"integer_scaling\":%s,\"widescreen\":%s,\"vsync\":%s,\"pal\":%s,"
      "\"rdram_mb\":%.1f,\"subgroup_disabled\":%s,\"ubershader\":%s},"
      "\"perf\":{\"samples\":%zu,\"frame_ms_avg\":%.2f,\"frame_ms_p95\":%.2f,\"frame_ms_max\":%.2f,"
      "\"scanout_ms_avg\":%.2f,\"blit_ms_avg\":%.2f,\"present_ms_avg\":%.2f,"
      "\"rdp_cmd_ms_avg\":%.2f,\"rdp_sync_ms_avg\":%.2f,\"other_ms_avg\":%.2f,"
      "\"slow_gt20\":%u,\"slow_gt33\":%u},"
      "\"vi_frame\":%llu,\"vi_regs\":{\"control\":\"0x%08x\",\"origin\":\"0x%06x\",\"width\":%u,"
      "\"h_start\":\"0x%08x\",\"v_start\":\"0x%08x\",\"x_scale\":\"0x%08x\",\"y_scale\":\"0x%08x\"},"
      "\"scale_image\":{\"width\":%u,\"height\":%u,\"format\":%u,\"usage\":\"0x%x\",\"flags\":\"0x%x\"},"
      "\"viewport\":[%.1f,%.1f,%.1f,%.1f]}",
      (unsigned long long)frame_count.load(), (unsigned long long)g64_uwp_vi_pulses(), fps, vis,
      emu_fps, emu_vis, (unsigned long long)age, r02, g64_uwp_dynarec_enabled() ? "true" : "false",
      get_blit_mode(), live_blend_override.load(),
      live_vi_disable.load(), live_osd_override.load(), live_scaling_filter.load(),
      cfg_valid ? "true" : "false", cfg.upscale, eff_filter, scaling_filter_name(eff_filter),
      cfg.crt ? "true" : "false", cfg.ssaa ? "true" : "false",
      cfg.integer_scaling ? "true" : "false", cfg.widescreen ? "true" : "false",
      cfg.vsync ? "true" : "false", cfg.pal ? "true" : "false",
      double(cfg.rdram_size) / (1024.0 * 1024.0), cfg.subgroup_disabled ? "true" : "false",
      cfg.ubershader ? "true" : "false",
      n_samples, st_f.avg, st_f.p95, st_f.max_v, st_s.avg, st_b.avg, st_p.avg, st_c.avg, st_y.avg,
      st_o.avg, slow20, slow33,
      (unsigned long long)vi_frame,
      vi_regs[unsigned(RDP::VIRegister::Control)], vi_regs[unsigned(RDP::VIRegister::Origin)] & 0xffffffu,
      vi_regs[unsigned(RDP::VIRegister::Width)] & 0xfffu, vi_regs[unsigned(RDP::VIRegister::HStart)],
      vi_regs[unsigned(RDP::VIRegister::VStart)], vi_regs[unsigned(RDP::VIRegister::XScale)],
      vi_regs[unsigned(RDP::VIRegister::YScale)], iw, ih, ifmt, iusage, iflags, vp[0], vp[1], vp[2], vp[3]);
  return (n > 0 && n < cap) ? n : -1;
}

int g64_uwp_probe_get_perf(char *out, int cap, int reset) {
  if (!out || cap <= 0) return -1;
  G64Video::Cadence cadence;
  G64Video::Sample video{};
  int present_mode = -1;
  double rsp_only = 0, rsp_cmd = 0, rsp_sync = 0, pace = 0, calls = 0;
  double f_vals[kPerfWindow], s_vals[kPerfWindow], b_vals[kPerfWindow], p_vals[kPerfWindow],
         c_vals[kPerfWindow], y_vals[kPerfWindow], o_vals[kPerfWindow];
  size_t n_samples = 0;
  uint64_t total_frames = 0, total_gt20 = 0, total_gt33 = 0;
  double cmds_sum = 0.0, syncs_sum = 0.0;
  uint32_t slow20 = 0, slow33 = 0;
  {
    std::lock_guard<std::mutex> lock(probe_state_mutex);
    n_samples = perf_count;
    total_frames = perf_total_frames;
    total_gt20 = perf_total_slow_gt20;
    total_gt33 = perf_total_slow_gt33;
    if (n_samples) present_mode = perf_ring[(perf_head + kPerfWindow - 1) % kPerfWindow].present_mode;
    for (size_t i = 0; i < n_samples; ++i) {
      const auto &s = perf_ring[(perf_head + kPerfWindow - n_samples + i) % kPerfWindow];
      cadence.add(s.frame_ms, s.origin);
      f_vals[i] = s.frame_ms;
      s_vals[i] = s.scanout_ms;
      b_vals[i] = s.blit_ms;
      p_vals[i] = s.present_ms;
      c_vals[i] = s.rdp_cmd_ms;
      y_vals[i] = s.rdp_sync_ms;
      const double accounted = s.scanout_ms + s.blit_ms + s.present_ms + s.rdp_cmd_ms + s.rdp_sync_ms;
      o_vals[i] = std::max(0.0, s.frame_ms - accounted);
      cmds_sum += double(s.rdp_cmds);
      syncs_sum += double(s.rdp_syncs);
      rsp_only += s.rsp_exclusive_ms;
      rsp_cmd += s.rsp_rdp_cmd_ms;
      rsp_sync += s.rsp_rdp_sync_ms;
      pace += s.pace_ms;
      calls += double(s.rsp_calls);
      for (size_t j = 0; j < std::size(video.waits); ++j) video.waits[j] += s.video.waits[j];
      video.begin += s.video.begin;
      video.context += s.video.context;
      video.recycle += s.video.recycle;
      video.pools += s.video.pools;
      video.command_pools += s.video.command_pools;
      video.query_pools += s.video.query_pools;
      video.indirect += s.video.indirect;
      video.views += s.video.views;
      video.images_freed += s.video.images_freed;
      video.memory += s.video.memory;
      video.cmd_submit += s.video.cmd_submit;
      video.cmd_submissions += s.video.cmd_submissions;
      video.input += s.video.input;
      video.end += s.video.end;
      video.acquire += s.video.acquire;
      video.present += s.video.present;
      video.images += s.video.images;
      video.reused += s.video.reused;
      video.image_ticks += s.video.image_ticks;
      video.words += s.video.words;
      video.single += s.video.single;
      if (s.frame_ms > 20.0) ++slow20;
      if (s.frame_ms > 33.33) ++slow33;
    }
    if (reset) {
      reset_perf_locked();
      g64_uwp_reset_timing();
    }
  }
  const PerfStats st_f = compute_stats(f_vals, n_samples);
  const PerfStats st_s = compute_stats(s_vals, n_samples);
  const PerfStats st_b = compute_stats(b_vals, n_samples);
  const PerfStats st_p = compute_stats(p_vals, n_samples);
  const PerfStats st_c = compute_stats(c_vals, n_samples);
  const PerfStats st_y = compute_stats(y_vals, n_samples);
  const PerfStats st_o = compute_stats(o_vals, n_samples);
  const double avg_cmds = n_samples ? (cmds_sum / double(n_samples)) : 0.0;
  const double avg_syncs = n_samples ? (syncs_sum / double(n_samples)) : 0.0;
  const uint64_t rsp_ns = g64_uwp_rsp_timing();
  const uint64_t rsp_calls = g64_uwp_rsp_calls();
  const uint64_t pace_ns = g64_uwp_pace_timing();
  const uint64_t pace_calls = g64_uwp_pace_calls();
  const uint64_t dynarec_native_calls = g64_uwp_dynarec_native_calls();
  const uint64_t dynarec_fallback_calls = g64_uwp_dynarec_fallback_calls();
  const uint64_t dynarec_block_calls = g64_uwp_dynarec_block_calls();
  const uint64_t dynarec_compiled_blocks = g64_uwp_dynarec_compiled_blocks();
  const uint64_t dynarec_superloop_entries = g64_uwp_dynarec_superloop_entries();
  const uint64_t dynarec_miss_exits = g64_uwp_dynarec_miss_exits();
  const uint64_t dynarec_cached_blocks = g64_uwp_dynarec_cached_blocks();
  const uint64_t dynarec_arena_kb = g64_uwp_dynarec_arena_kb();
  const uint64_t dynarec_arena_flushes = g64_uwp_dynarec_arena_flushes();
  const uint64_t dynarec_rx_to_rw = g64_uwp_dynarec_rx_to_rw();
  const double rsp_ms = double(rsp_ns) / 1000000.0;
  const double frames = n_samples ? double(n_samples) : 1.0;
  const auto avg_ms = [frames](uint64_t ticks) { return qpc_ticks_to_ms(ticks) / frames; };
  const double pace_ms = double(pace_ns) / 1000000.0;

  static const char *const kEventNames[] = {"none", "ai", "si", "vi_field", "pi", "dp", "sp", "int",
                                            "spdma", "compare", "vru", "pak", "save", "nmi", "vi_interrupt",
                                            "update_screen"};
  uint64_t ev_ns[16] = {}, ev_calls[16] = {};
  const size_t ev_n = g64_uwp_event_timing(ev_ns, ev_calls, 16);
  char events[1536];
  int ev_len = std::snprintf(events, sizeof(events), "{");
  for (size_t i = 0; i < ev_n && ev_len > 0 && ev_len < int(sizeof(events)); ++i) {
    if (ev_calls[i] == 0) {
      continue;
    }
    ev_len += std::snprintf(events + ev_len, sizeof(events) - size_t(ev_len), "%s\"%s\":[%.3f,%llu]",
                            ev_len > 1 ? "," : "", kEventNames[i], double(ev_ns[i]) / 1000000.0,
                            (unsigned long long)ev_calls[i]);
  }
  if (ev_len > 0 && ev_len < int(sizeof(events)) - 480) {
    // rsp_jit: [runs, compiles, imem_epoch, interp_steps, rcp_cycles, tsc_total, tsc_native, enters, table_resets]
    uint64_t rj[9] = {};
    g64_uwp_rsp_jit_counters(rj);
    // cpu_jit: [tlb_writes, flat_rebuilds, slow_loads, slow_stores, slow_exceptions, tlb_exceptions,
    //           superloop_tsc, native_tsc, chain_entries, line_fills]
    uint64_t cj[10] = {};
    g64_uwp_cpu_jit_counters(cj);
    std::snprintf(events + ev_len, sizeof(events) - size_t(ev_len),
                  "%s\"rsp_jit\":[%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu],\"cpu_jit\":[%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu]}",
                  ev_len > 1 ? "," : "",
                  (unsigned long long)rj[0], (unsigned long long)rj[1], (unsigned long long)rj[2],
                  (unsigned long long)rj[3], (unsigned long long)rj[4], (unsigned long long)rj[5],
                  (unsigned long long)rj[6], (unsigned long long)rj[7], (unsigned long long)rj[8], (unsigned long long)cj[0],
                  (unsigned long long)cj[1], (unsigned long long)cj[2], (unsigned long long)cj[3],
                  (unsigned long long)cj[4], (unsigned long long)cj[5], (unsigned long long)cj[6],
                  (unsigned long long)cj[7], (unsigned long long)cj[8], (unsigned long long)cj[9]);
  } else {
    std::snprintf(events, sizeof(events), "{}");
  }

  const char *dominant = "none";
  if (n_samples > 0) {
    double best = st_y.avg;
    dominant = "rdp_sync";
    if (st_s.avg > best) { best = st_s.avg; dominant = "scanout"; }
    if (st_p.avg > best) { best = st_p.avg; dominant = "present"; }
    if (st_c.avg > best) { best = st_c.avg; dominant = "rdp_cmd"; }
    if (st_b.avg > best) { best = st_b.avg; dominant = "blit"; }
    if (st_o.avg > best) { dominant = "cpu_or_pacing"; }
  }

  const int n = std::snprintf(
      out, size_t(cap),
      "{\"window_samples\":%zu,\"window_cap\":%zu,\"total_frames\":%llu,"
      "\"slow_gt20_window\":%u,\"slow_gt33_window\":%u,"
      "\"slow_gt20_total\":%llu,\"slow_gt33_total\":%llu,"
      "\"rdp_cmds_per_frame_avg\":%.1f,\"rdp_syncs_per_frame_avg\":%.1f,"
      "\"dominant_stage\":\"%s\","
      "\"cadence\":{\"long_short\":%u,\"origin_changes\":%u,\"max_origin_ms\":%.2f},"
      "\"video_avg\":{\"batch_words64\":%.2f,\"single_word_batches\":%.2f,\"swapchain_mode\":%d,"
      "\"cmd_wait_ms\":%.4f,\"scanout_wait_ms\":%.4f,\"begin_wait_ms\":%.4f,\"end_wait_ms\":%.4f,"
      "\"begin_ms\":%.4f,\"end_ms\":%.4f,"
      "\"context_ms\":%.4f,\"recycle_ms\":%.4f,\"input_ms\":%.4f,"
      "\"pools_ms\":%.4f,\"views_ms\":%.4f,\"destroy_images_ms\":%.4f,\"free_memory_ms\":%.4f,"
      "\"cmd_submit_ms\":%.4f,\"cmd_submissions\":%.2f,"
      "\"command_pools_ms\":%.4f,\"query_pools_ms\":%.4f,\"dispatch_indirect\":%.2f,"
      "\"acquire_ms\":%.4f,\"queue_present_ms\":%.4f,\"scanout_images\":%.2f,\"create_bind_ms\":%.4f,"
      "\"reused_images\":%.2f},"
      "\"window_avg\":{\"rsp_exclusive_ms\":%.4f,\"rsp_rdp_cmd_ms\":%.4f,\"rsp_rdp_sync_ms\":%.4f,"
      "\"pace_ms\":%.4f,\"rsp_calls\":%.1f},"
      "\"timing\":{\"rsp_ms\":%.3f,\"rsp_calls\":%llu,\"pace_ms\":%.3f,\"pace_calls\":%llu,"
      "\"dynarec_native_calls\":%llu,\"dynarec_fallback_calls\":%llu,\"dynarec_block_calls\":%llu,\"dynarec_compiled_blocks\":%llu,"
      "\"dynarec_superloop_entries\":%llu,\"dynarec_miss_exits\":%llu,\"dynarec_cached_blocks\":%llu,"
      "\"dynarec_arena_kb\":%llu,\"dynarec_arena_flushes\":%llu,\"dynarec_rx_to_rw\":%llu},"
      "\"events_ms_calls\":%s,"
      "\"frame_ms\":{\"avg\":%.2f,\"min\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f},"
      "\"scanout_ms\":{\"avg\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f},"
      "\"blit_ms\":{\"avg\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f},"
      "\"present_ms\":{\"avg\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f},"
      "\"rdp_cmd_ms\":{\"avg\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f},"
      "\"rdp_sync_ms\":{\"avg\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f},"
      "\"other_ms\":{\"avg\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f}}",
      n_samples, kPerfWindow, (unsigned long long)total_frames, slow20, slow33,
      (unsigned long long)total_gt20, (unsigned long long)total_gt33,
      avg_cmds, avg_syncs, dominant,
      cadence.long_short, cadence.changes, cadence.max_change_ms,
      cmds_sum ? double(video.words) / cmds_sum : 0.0, double(video.single) / frames, present_mode,
      avg_ms(video.waits[G64Video::Commands]), avg_ms(video.waits[G64Video::Scanout]),
      avg_ms(video.waits[G64Video::Begin]), avg_ms(video.waits[G64Video::End]),
      avg_ms(video.begin), avg_ms(video.end),
      avg_ms(video.context), avg_ms(video.recycle), avg_ms(video.input),
      avg_ms(video.pools), avg_ms(video.views), avg_ms(video.images_freed), avg_ms(video.memory),
      avg_ms(video.cmd_submit), double(video.cmd_submissions) / frames,
      avg_ms(video.command_pools), avg_ms(video.query_pools), double(video.indirect) / frames,
      avg_ms(video.acquire), avg_ms(video.present), double(video.images) / frames, avg_ms(video.image_ticks),
      double(video.reused) / frames,
      rsp_only / frames, rsp_cmd / frames, rsp_sync / frames, pace / frames, calls / frames,
      rsp_ms, (unsigned long long)rsp_calls, pace_ms, (unsigned long long)pace_calls,
      (unsigned long long)dynarec_native_calls, (unsigned long long)dynarec_fallback_calls,
      (unsigned long long)dynarec_block_calls, (unsigned long long)dynarec_compiled_blocks,
      (unsigned long long)dynarec_superloop_entries, (unsigned long long)dynarec_miss_exits,
      (unsigned long long)dynarec_cached_blocks, (unsigned long long)dynarec_arena_kb,
      (unsigned long long)dynarec_arena_flushes, (unsigned long long)dynarec_rx_to_rw, events,
      st_f.avg, st_f.min_v, st_f.p50, st_f.p95, st_f.max_v,
      st_s.avg, st_s.p50, st_s.p95, st_s.max_v,
      st_b.avg, st_b.p50, st_b.p95, st_b.max_v,
      st_p.avg, st_p.p50, st_p.p95, st_p.max_v,
      st_c.avg, st_c.p50, st_c.p95, st_c.max_v,
      st_y.avg, st_y.p50, st_y.p95, st_y.max_v,
      st_o.avg, st_o.p50, st_o.p95, st_o.max_v);
  return (n > 0 && n < cap) ? n : -1;
}

int g64_uwp_probe_set_scaling_filter(int scaling_filter) {
  if (scaling_filter >= -1 && scaling_filter <= 2) {
    live_scaling_filter.store(scaling_filter);
    char msg[128];
    std::snprintf(msg, sizeof(msg), "live-probe scaling_filter=%d", scaling_filter);
    gopher64_uwp_log_native(msg);
  }
  return 0;
}

int g64_uwp_probe_set_dynarec(int enabled) {
  if (enabled >= 0 && enabled <= 2) { // 2: on, with the pre-D-44 code layout
    g64_uwp_dynarec_set_enabled(uint8_t(enabled));
    char msg[96];
    std::snprintf(msg, sizeof(msg), "live-probe dynarec=%d", enabled);
    gopher64_uwp_log_native(msg);
  }
  return 0;
}

int g64_uwp_probe_set_mode(int blit_mode, int blend_override, int vi_disable_mask, int osd_override) {
  if (blit_mode >= 0 && blit_mode <= 4) live_blit_mode.store(blit_mode);
  if (blend_override >= -1 && blend_override <= 1) live_blend_override.store(blend_override);
  if (vi_disable_mask >= 0) {
    live_vi_disable.store(uint32_t(vi_disable_mask));
    live_vi_disable_set.store(true);
  }
  if (osd_override >= -1 && osd_override <= 1) live_osd_override.store(osd_override);
  char msg[160];
  std::snprintf(msg, sizeof(msg), "live-probe mode: blit=%d blend=%d vi_disable=0x%x osd=%d",
                get_blit_mode(), live_blend_override.load(), live_vi_disable.load(), live_osd_override.load());
  gopher64_uwp_log_native(msg);
  return 0;
}

// Shows remote-control text over the running game (D-42).
void g64_uwp_probe_message(const char *text) {
    rdp_onscreen_message(text, MESSAGE_LONG);
}

int g64_uwp_probe_exec(const char *kind, const char *arg, uint32_t offset, uint32_t len,
                       uint8_t **out_data, uint32_t *out_size, int *out_is_binary) {
  if (!kind || !out_data || !out_size || !out_is_binary) return -1;
  *out_data = nullptr;
  *out_size = 0;
  *out_is_binary = 0;

  std::unique_lock<std::mutex> lock(req_mutex);
  if (pending_req.active) return -2; // busy
  pending_req = ProbeRequest{};
  pending_req.active = true;
  pending_req.kind = kind;
  pending_req.arg = arg ? arg : "";
  pending_req.offset = offset;
  pending_req.len = len;
  req_pending.store(true, std::memory_order_release);

  const bool finished = req_cv.wait_for(lock, std::chrono::milliseconds(3000),
                                        [] { return pending_req.done; });
  req_pending.store(false, std::memory_order_release);
  if (!finished) {
    pending_req.active = false;
    return -1; // timeout / no active game frame
  }
  const uint32_t sz = uint32_t(pending_req.response.size());
  uint8_t *buf = static_cast<uint8_t *>(std::malloc(sz + 1));
  if (!buf) {
    pending_req.active = false;
    return -3;
  }
  if (sz) std::memcpy(buf, pending_req.response.data(), sz);
  buf[sz] = 0;
  *out_data = buf;
  *out_size = sz;
  *out_is_binary = pending_req.is_binary ? 1 : 0;
  pending_req.active = false;
  pending_req.response.clear();
  return 0;
}

void g64_uwp_probe_free(uint8_t *data) { std::free(data); }
}
