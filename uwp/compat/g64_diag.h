// UWP-PORT: Xbox bring-up diagnostics and live HTTP probe backend, see g64_diag.cpp. (D-07)
#pragma once

#include <cstdint>

#include "image.hpp"
#include "sampler.hpp"

namespace Vulkan {
class Device;
class Program;
}
namespace RDP {
class CommandProcessor;
struct ScanoutOptions;
}

void g64_uwp_heartbeat_frame();
// VI-distortion probe, configured from LocalState/env.txt or live HTTP /mode:
// G64_VI_DISABLE=aa,scale,serrate,dither,divot,gamma turns VI stages off; G64_VI_DUMP_FRAMES=600,1500
// writes the RDRAM framebuffer and the VI output of those frames as BMPs to G64_LOCALSTATE.
void g64_uwp_vi_note_register(uint32_t reg, uint32_t value);
void g64_uwp_vi_probe(RDP::CommandProcessor &processor, RDP::ScanoutOptions &options, const uint8_t *rdram,
                      uint32_t rdram_size);
void g64_uwp_watchdog_start();
void g64_uwp_watchdog_stop();
bool g64_uwp_r02_selftest(Vulkan::Device &device);
// Transforms the VI output according to the live blit mode (default 1 = present-copy, G64_PRESENT_COPY=0 -> 0).
// Modes: 0=direct, 1=copy_image, 2=CPU-uploaded 640x480 test pattern, 3=staging buffer roundtrip, 4=LinearClamp.
Vulkan::ImageHandle g64_uwp_present_copy(Vulkan::Device &device, const Vulkan::ImageHandle &image);
Vulkan::StockSampler g64_uwp_blit_sampler(uint32_t scaling_filter);
// Services any pending live HTTP probe request (analyze/dump/mem/micro-probe) safely on the emulator thread.
void g64_uwp_probe_tick(Vulkan::Device &device, RDP::CommandProcessor &processor,
                        const RDP::ScanoutOptions &options, const Vulkan::ImageHandle &blit_src,
                        Vulkan::Program *program, const uint8_t *rdram, uint32_t rdram_size);
void g64_uwp_note_viewport(float x, float y, float w, float h);
bool g64_uwp_osd_enabled(bool default_enabled);

struct G64UwpGfxConfig {
  uint32_t upscale = 1;
  uint32_t scaling_filter = 0;
  uint32_t rdram_size = 0;
  bool crt = false;
  bool ssaa = false;
  bool integer_scaling = false;
  bool widescreen = false;
  bool vsync = false;
  bool pal = false;
  bool subgroup_disabled = false;
  bool ubershader = false;
};

void g64_uwp_note_gfx_config(const G64UwpGfxConfig &cfg);
void g64_uwp_note_live_video(uint32_t scaling_filter, bool crt, bool integer_scaling, bool widescreen);
void g64_uwp_note_emu_fps(uint32_t fps, uint32_t vis);
uint32_t g64_uwp_effective_scaling_filter(uint32_t configured);
uint64_t g64_uwp_qpc_now();
void g64_uwp_perf_add_scanout(uint64_t start_qpc);
void g64_uwp_perf_add_blit(uint64_t start_qpc);
void g64_uwp_perf_add_present(uint64_t start_qpc);
void g64_uwp_perf_add_rdp_cmd(uint64_t start_qpc);
void g64_uwp_perf_add_rdp_sync(uint64_t start_qpc);

// C ABI consumed by uwp/host/probe_server.cpp (avoids Granite headers in the host executable).
extern "C" {
int g64_uwp_probe_get_status(char *out, int cap);
int g64_uwp_probe_get_perf(char *out, int cap, int reset);
// Pass -2 for any parameter to leave it unchanged.
int g64_uwp_probe_set_mode(int blit_mode, int blend_override, int vi_disable_mask, int osd_override);
int g64_uwp_probe_set_scaling_filter(int scaling_filter);
// Synchronous request dispatched to the emulator thread; returns 0 on success, -1 on timeout/no game.
// Caller must free *out_data with g64_uwp_probe_free.
int g64_uwp_probe_exec(const char *kind, const char *arg, uint32_t offset, uint32_t len,
                       uint8_t **out_data, uint32_t *out_size, int *out_is_binary);
void g64_uwp_probe_free(uint8_t *data);
}
