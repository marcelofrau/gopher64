#pragma once
// Port-owned (P5 shell): the spinning N64 "N" drawn as CPU-transformed, flat-shaded solids.
// Geometry only, no shaders (docs/xbox-port/20-gui-design-vision.md section 2).

#include <imgui.h>

namespace g64shell {

// Draws the logo centred on `center`; `size` is roughly its on-screen width in pixels.
// `yaw`/`pitch` are radians. `tint` in [0,1] blends every face toward `tint_color`
// (used for fades and the faint watermark without the overdraw artefacts of alpha).
void draw_n_logo(ImDrawList* draw_list, ImVec2 center, float size, float yaw, float pitch,
                 ImU32 tint_color = IM_COL32(0, 0, 0, 255), float tint = 0.0f);

// Draws the 3D low-poly Gopher64 mascot bust centred on `center` (flat-shaded, no shaders).
void draw_gopher_logo(ImDrawList* draw_list, ImVec2 center, float size, float yaw, float pitch,
                      ImU32 tint_color = IM_COL32(0, 0, 0, 255), float tint = 0.0f);

// Yaw that shows the logo in its classic front-corner pose.
constexpr float kLogoFrontYaw = 0.785398163f;
constexpr float kLogoFrontPitch = 0.38f;

}  // namespace g64shell
