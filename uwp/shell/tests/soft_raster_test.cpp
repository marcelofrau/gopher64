#include "../soft_raster.h"

#include <cassert>
#include <cstdio>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

namespace {
constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (uint32_t(a) << 24);
}

uint32_t pixel_at(const g64shell::SoftRaster& r, int x, int y) {
    const uint8_t* p = r.pixels() + (size_t(y) * r.width() + x) * 4;
    return rgba(p[0], p[1], p[2], p[3]);
}
} // namespace

int main() {
    using namespace g64shell;

    // 1. begin() clears buffer with premultiplied dim alpha
    SoftRaster raster;
    raster.begin(8, 8, 0.5f);
    assert(raster.width() == 8 && raster.height() == 8);
    assert(pixel_at(raster, 0, 0) == rgba(0, 0, 0, 128));
    raster.begin(8, 8, 0.0f);
    assert(pixel_at(raster, 4, 4) == 0);

    // 2. Flat opaque quad made of 2 triangles (one CW, one CCW) with shared diagonal + clip rect
    ImDrawList list;
    const uint32_t red = rgba(255, 0, 0, 255);
    list.VtxBuffer = {
        {{1, 1}, {0, 0}, red},
        {{5, 1}, {0, 0}, red},
        {{5, 5}, {0, 0}, red},
        {{1, 5}, {0, 0}, red},
    };
    // Deliberately opposite windings to exercise area < 0 swap
    list.IdxBuffer = {0, 1, 2, 0, 3, 2};
    ImDrawCmd cmd;
    cmd.ClipRect = {0, 0, 4, 8}; // clips x >= 4
    cmd.ElemCount = 6;
    list.CmdBuffer = {cmd};
    ImDrawData data;
    data.CmdLists = {&list};
    raster.draw(&data);
    assert(pixel_at(raster, 2, 2) == red);
    assert(pixel_at(raster, 3, 4) == red);
    assert(pixel_at(raster, 4, 2) == 0); // clipped out
    assert(pixel_at(raster, 0, 0) == 0); // outside quad

    // 3. Shared diagonal on translucent quad: no double-blended seam!
    raster.begin(8, 8, 0.0f);
    const uint32_t half_white = rgba(255, 255, 255, 128);
    for (auto& v : list.VtxBuffer) v.col = half_white;
    list.CmdBuffer[0].ClipRect = {0, 0, 8, 8};
    raster.draw(&data);
    const uint32_t expected_half = pixel_at(raster, 2, 3);
    // Diagonal pixels (1,1), (2,2), (3,3), (4,4) must match interior pixels exactly
    assert(pixel_at(raster, 1, 1) == expected_half);
    assert(pixel_at(raster, 2, 2) == expected_half);
    assert(pixel_at(raster, 3, 3) == expected_half);
    assert(pixel_at(raster, 4, 4) == expected_half);

    // 4. Degenerate triangle & user callback command are skipped safely
    raster.begin(4, 4, 0.0f);
    ImDrawList degen;
    degen.VtxBuffer = {{{0, 0}, {0, 0}, red}, {{2, 0}, {0, 0}, red}, {{4, 0}, {0, 0}, red}};
    degen.IdxBuffer = {0, 1, 2};
    ImDrawCmd cb_cmd;
    cb_cmd.ClipRect = {0, 0, 4, 4};
    cb_cmd.ElemCount = 3;
    cb_cmd.UserCallback = reinterpret_cast<void*>(1);
    ImDrawCmd deg_cmd = cb_cmd;
    deg_cmd.UserCallback = nullptr;
    degen.CmdBuffer = {cb_cmd, deg_cmd};
    data.CmdLists = {&degen};
    raster.draw(&data);
    assert(pixel_at(raster, 1, 0) == 0);

    // 5. Gradient + textured bilinear sampling + texture lifecycle (create, update, destroy)
    ImTextureData tex_data;
    tex_data.Width = 2;
    tex_data.Height = 2;
    tex_data.Status = ImTextureStatus_WantCreate;
    tex_data.Pixels = {
        rgba(0, 255, 0, 255), rgba(0, 0, 255, 255),
        rgba(0, 255, 0, 255), rgba(0, 0, 255, 255),
    };
    ImGui::GetPlatformIO().Textures = {&tex_data};
    SoftRaster::update_textures(false);
    assert(tex_data.Status == ImTextureStatus_OK);
    assert(tex_data.GetTexID() != ImTextureID_Invalid);

    raster.begin(8, 8, 0.0f);
    ImDrawList grad;
    grad.VtxBuffer = {
        {{0, 0}, {0.0f, 0.0f}, rgba(255, 255, 255, 255)},
        {{8, 0}, {1.0f, 0.0f}, rgba(255, 255, 255, 255)},
        {{8, 8}, {1.0f, 1.0f}, rgba(255, 255, 255, 128)},
        {{0, 8}, {0.0f, 1.0f}, rgba(255, 255, 255, 128)},
    };
    grad.IdxBuffer = {0, 1, 2, 0, 2, 3};
    ImDrawCmd tcmd;
    tcmd.ClipRect = {0, 0, 8, 8};
    tcmd.TexId = tex_data.GetTexID();
    tcmd.ElemCount = 6;
    grad.CmdBuffer = {tcmd};
    data.CmdLists = {&grad};
    raster.draw(&data);
    // Left side samples green, right side samples blue
    const uint8_t* left_px = raster.pixels() + (size_t(1) * 8 + 0) * 4;
    const uint8_t* right_px = raster.pixels() + (size_t(1) * 8 + 7) * 4;
    assert(left_px[1] > left_px[2] && left_px[3] > 180);
    assert(right_px[2] > right_px[1] && right_px[3] > 180);

    // Update texture then destroy
    tex_data.Status = ImTextureStatus_WantUpdates;
    SoftRaster::update_textures(false);
    assert(tex_data.Status == ImTextureStatus_OK);
    tex_data.Status = ImTextureStatus_WantDestroy;
    tex_data.UnusedFrames = 0; // not unused yet -> stays alive
    SoftRaster::update_textures(false);
    assert(tex_data.GetTexID() != ImTextureID_Invalid);
    tex_data.UnusedFrames = 1;
    SoftRaster::update_textures(false);
    assert(tex_data.Status == ImTextureStatus_Destroyed);
    assert(tex_data.GetTexID() == ImTextureID_Invalid);

    // Shutdown cleanup
    tex_data.Status = ImTextureStatus_WantCreate;
    SoftRaster::update_textures(false);
    SoftRaster::update_textures(true);
    assert(tex_data.Status == ImTextureStatus_Destroyed);
    ImGui::GetPlatformIO().Textures.clear();

    std::puts("PASS: soft_raster");
    return 0;
}
