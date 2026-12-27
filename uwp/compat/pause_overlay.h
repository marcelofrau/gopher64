// UWP-PORT: blends the pause menu image over the game picture (D-45). Included by interface.cpp only.
#pragma once

#include <cstdint>

#include "device.hpp"

extern "C" const uint8_t *g64_uwp_pause_pixels(int32_t *width, int32_t *height, uint64_t *generation);

// `program` must be the plain blit. The image is dropped on the first frame after the menu closes,
// which pause.rs always renders, so it never outlives the device.
inline void g64_uwp_draw_pause_overlay(Vulkan::Device &device, Vulkan::CommandBuffer &cmd,
                                       Vulkan::Program *program, int window_width, int window_height) {
  static Vulkan::ImageHandle image;
  static uint64_t uploaded = 0;
  int32_t width = 0, height = 0;
  uint64_t generation = 0;
  const uint8_t *pixels = g64_uwp_pause_pixels(&width, &height, &generation);
  if (!pixels) {
    image.reset();
    return;
  }
  if (!image || uploaded != generation) {
    Vulkan::ImageInitialData initial = {};
    initial.data = pixels;
    image = device.create_image(
        Vulkan::ImageCreateInfo::immutable_2d_image(width, height, VK_FORMAT_R8G8B8A8_UNORM, false), &initial);
    uploaded = generation;
    if (!image) return;
  }
  cmd.set_program(program);
  cmd.set_opaque_state();
  cmd.set_depth_test(false, false);
  cmd.set_cull_mode(VK_CULL_MODE_NONE);
  cmd.set_blend_enable(true);
  cmd.set_blend_factors(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
  cmd.set_texture(0, 0, image->get_view(), Vulkan::StockSampler::LinearClamp);
  cmd.set_viewport({0.0f, 0.0f, float(window_width), float(window_height), 0.0f, 1.0f});
  cmd.draw(3);
}
