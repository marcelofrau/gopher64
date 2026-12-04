// Port-owned desktop preview: rasterises draw_n_logo() frames into a BMP strip so the logo can be
// checked without a console. Build (from the repo root, desktop clang-cl):
//   clang-cl /std:c++17 /EHsc /O2 /I out/uwp-deps/imgui uwp/shell/tests/logo3d_preview.cpp
//     uwp/shell/logo3d.cpp out/uwp-deps/imgui/imgui.cpp out/uwp-deps/imgui/imgui_draw.cpp
//     out/uwp-deps/imgui/imgui_tables.cpp out/uwp-deps/imgui/imgui_widgets.cpp /Fe:out/scratch/logo3d_preview.exe
//   out/scratch/logo3d_preview.exe out/scratch/logo3d_preview.bmp
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../logo3d.h"

namespace {
constexpr int kCell = 320;
constexpr int kFrames = 6;
constexpr int kWidth = kCell * kFrames;
constexpr int kHeight = kCell * 2;

struct Canvas {
    std::vector<uint32_t> pixels = std::vector<uint32_t>(kWidth * kHeight, 0xffd8e4f6u);
    void triangle(const ImDrawVert& a, const ImDrawVert& b, const ImDrawVert& c) {
        const float area = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x);
        if (std::fabs(area) < 1e-6f) return;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.pos.x, b.pos.x, c.pos.x}))));
        const int x1 = std::min(kWidth - 1, static_cast<int>(std::ceil(std::max({a.pos.x, b.pos.x, c.pos.x}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.pos.y, b.pos.y, c.pos.y}))));
        const int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(std::max({a.pos.y, b.pos.y, c.pos.y}))));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float px = x + 0.5f, py = y + 0.5f;
                const float w0 = ((b.pos.x - px) * (c.pos.y - py) - (b.pos.y - py) * (c.pos.x - px)) / area;
                const float w1 = ((c.pos.x - px) * (a.pos.y - py) - (c.pos.y - py) * (a.pos.x - px)) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                const ImU32 col = a.col;  // flat faces: one colour per triangle
                const float alpha = ((col >> IM_COL32_A_SHIFT) & 0xff) / 255.0f;
                uint32_t& dst = pixels[y * kWidth + x];
                auto channel = [&](int shift_src, int shift_dst) {
                    const float s = ((col >> shift_src) & 0xff), d = ((dst >> shift_dst) & 0xff);
                    return static_cast<uint32_t>(d + (s - d) * alpha) << shift_dst;
                };
                dst = 0xff000000u | channel(IM_COL32_R_SHIFT, 16) | channel(IM_COL32_G_SHIFT, 8) | channel(IM_COL32_B_SHIFT, 0);
            }
        }
    }
    bool save_bmp(const char* path) const {
        FILE* file = std::fopen(path, "wb");
        if (!file) return false;
        const uint32_t data_size = kWidth * kHeight * 4;
        uint8_t header[54] = {'B', 'M'};
        auto put32 = [&](int offset, uint32_t value) {
            for (int i = 0; i < 4; ++i) header[offset + i] = static_cast<uint8_t>(value >> (8 * i));
        };
        put32(2, 54 + data_size);
        put32(10, 54);
        put32(14, 40);
        put32(18, kWidth);
        put32(22, static_cast<uint32_t>(-kHeight));  // top-down
        header[26] = 1;
        header[28] = 32;
        put32(34, data_size);
        std::fwrite(header, 1, sizeof(header), file);
        std::fwrite(pixels.data(), 4, pixels.size(), file);
        return std::fclose(file) == 0;
    }
};
}  // namespace

int main(int argc, char** argv) {
    const char* out = argc > 1 ? argv[1] : "logo3d_preview.bmp";
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(kWidth, kHeight);
    io.IniFilename = nullptr;
    io.Fonts->Build();
    ImGui::NewFrame();
    ImDrawList* draw_list = ImGui::GetForegroundDrawList();
    for (int i = 0; i < kFrames; ++i) {
        const float yaw = g64shell::kLogoFrontYaw + i * (3.14159265f / 2.0f / kFrames) * 2.0f;
        const ImVec2 top_center(kCell * (i + 0.5f), kCell * 0.5f);
        const float logo_size = kCell * 0.8f;
        const int before = draw_list->VtxBuffer.Size;
        g64shell::draw_n_logo(draw_list, top_center, logo_size, yaw, g64shell::kLogoFrontPitch);
        if (draw_list->VtxBuffer.Size == before) {
            std::fprintf(stderr, "frame %d emitted no vertices\n", i);
            return 1;
        }
        for (int v = before; v < draw_list->VtxBuffer.Size; ++v) {
            const ImVec2 p = draw_list->VtxBuffer[v].pos;
            if (std::fabs(p.x - top_center.x) > logo_size * 0.5f + 1.0f ||
                std::fabs(p.y - top_center.y) > logo_size * 0.5f + 1.0f) {
                std::fprintf(stderr, "frame %d vertex (%.1f, %.1f) exceeds size %.1f\n", i, p.x, p.y, logo_size);
                return 1;
            }
        }
        // Second row: the watermark tint and a half fade to black.
        g64shell::draw_n_logo(draw_list, ImVec2(kCell * (i + 0.5f), kCell * 1.5f), logo_size, yaw,
                              g64shell::kLogoFrontPitch, i % 2 ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 255),
                              i % 2 ? 0.9f : 0.5f);
    }
    ImGui::Render();
    Canvas canvas;
    const ImDrawData* data = ImGui::GetDrawData();
    for (const ImDrawList* list : data->CmdLists) {
        for (int i = 0; i + 2 < list->IdxBuffer.Size; i += 3) {
            canvas.triangle(list->VtxBuffer[list->IdxBuffer[i]], list->VtxBuffer[list->IdxBuffer[i + 1]],
                            list->VtxBuffer[list->IdxBuffer[i + 2]]);
        }
    }
    ImGui::DestroyContext();
    if (!canvas.save_bmp(out)) {
        std::fprintf(stderr, "cannot write %s\n", out);
        return 1;
    }
    std::printf("wrote %s\n", out);
    return 0;
}
