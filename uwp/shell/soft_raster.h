#pragma once
// Port-owned: CPU rasteriser for ImGui draw data. The pause menu uses it because the game owns the
// only swapchain while it runs; the result is uploaded as one image and blended over the frame. (D-45)

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace g64shell {

struct SoftTexture {
    int width = 0, height = 0;
    std::vector<uint32_t> rgba;  // R G B A bytes, straight alpha
};

class SoftRaster {
public:
    int width() const { return width_; }
    int height() const { return height_; }
    const uint8_t* pixels() const { return reinterpret_cast<const uint8_t*>(pixels_.data()); }  // premultiplied

    void begin(int width, int height, float dim_alpha) {
        width_ = width;
        height_ = height;
        const uint32_t dim = static_cast<uint32_t>(std::clamp(dim_alpha, 0.0f, 1.0f) * 255.0f + 0.5f) << 24;
        pixels_.assign(static_cast<size_t>(width) * height, dim);
    }

    void draw(const ImDrawData* data) {
        for (const ImDrawList* list : data->CmdLists) {
            for (const ImDrawCmd& cmd : list->CmdBuffer) {
                if (cmd.UserCallback) continue;
                const auto* texture = reinterpret_cast<const SoftTexture*>(static_cast<intptr_t>(cmd.GetTexID()));
                for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                    const ImDrawIdx* idx = &list->IdxBuffer[cmd.IdxOffset + i];
                    triangle(list->VtxBuffer[cmd.VtxOffset + idx[0]], list->VtxBuffer[cmd.VtxOffset + idx[1]],
                             list->VtxBuffer[cmd.VtxOffset + idx[2]], texture, cmd.ClipRect);
                }
            }
        }
    }

    // ImGui 1.92+ texture protocol. `shutdown` releases every texture before the context is destroyed.
    static void update_textures(bool shutdown = false) {
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            auto* soft = reinterpret_cast<SoftTexture*>(static_cast<intptr_t>(tex->GetTexID()));
            if (shutdown || (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0)) {
                delete soft;
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            } else if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
                if (tex->Status == ImTextureStatus_WantCreate) soft = new SoftTexture;
                soft->width = tex->Width;
                soft->height = tex->Height;
                soft->rgba.resize(static_cast<size_t>(tex->Width) * tex->Height);
                std::memcpy(soft->rgba.data(), tex->GetPixels(), soft->rgba.size() * 4);
                tex->SetTexID(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(soft)));
                tex->SetStatus(ImTextureStatus_OK);
            }
        }
    }

private:
    static float edge(const ImVec2& p, const ImVec2& q, float x, float y) {
        return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x);
    }
    // Pixels exactly on a shared edge belong to one triangle only, so translucent quads have no seam.
    static bool owns(const ImVec2& p, const ImVec2& q) { return q.y < p.y || (q.y == p.y && q.x > p.x); }

    static void sample(const SoftTexture& tex, float u, float v, float out[4]) {
        const float x = std::clamp(u * tex.width - 0.5f, 0.0f, static_cast<float>(tex.width - 1));
        const float y = std::clamp(v * tex.height - 0.5f, 0.0f, static_cast<float>(tex.height - 1));
        const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
        const int x1 = std::min(x0 + 1, tex.width - 1), y1 = std::min(y0 + 1, tex.height - 1);
        const float fx = x - x0, fy = y - y0;
        const uint32_t t[4] = {tex.rgba[static_cast<size_t>(y0) * tex.width + x0], tex.rgba[static_cast<size_t>(y0) * tex.width + x1],
                               tex.rgba[static_cast<size_t>(y1) * tex.width + x0], tex.rgba[static_cast<size_t>(y1) * tex.width + x1]};
        const float w[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
        for (int c = 0; c < 4; ++c) {
            out[c] = 0;
            for (int i = 0; i < 4; ++i) out[c] += ((t[i] >> (8 * c)) & 0xff) * w[i] / 255.0f;
        }
    }

    void triangle(const ImDrawVert& a, ImDrawVert b, ImDrawVert c, const SoftTexture* tex, const ImVec4& clip) {
        float area = edge(a.pos, b.pos, c.pos.x, c.pos.y);
        if (std::fabs(area) < 1e-6f) return;
        if (area < 0) {
            std::swap(b, c);
            area = -area;
        }
        const int x0 = static_cast<int>(std::max({0.0f, clip.x, std::floor(std::min({a.pos.x, b.pos.x, c.pos.x}))}));
        const int y0 = static_cast<int>(std::max({0.0f, clip.y, std::floor(std::min({a.pos.y, b.pos.y, c.pos.y}))}));
        const int x1 = static_cast<int>(std::min({static_cast<float>(width_), std::ceil(clip.z), std::ceil(std::max({a.pos.x, b.pos.x, c.pos.x}))}));
        const int y1 = static_cast<int>(std::min({static_cast<float>(height_), std::ceil(clip.w), std::ceil(std::max({a.pos.y, b.pos.y, c.pos.y}))}));
        const bool own_a = owns(b.pos, c.pos), own_b = owns(c.pos, a.pos), own_c = owns(a.pos, b.pos);
        // Most of the menu is flat colour: one texel, one vertex colour and an integer blend.
        const bool flat = a.col == b.col && a.col == c.col && a.uv.x == b.uv.x && a.uv.y == b.uv.y &&
                          a.uv.x == c.uv.x && a.uv.y == c.uv.y;
        uint32_t flat_src[4] = {}, flat_keep = 0;
        if (flat) {
            float texel[4] = {1, 1, 1, 1};
            if (tex) sample(*tex, a.uv.x, a.uv.y, texel);
            const float alpha = ((a.col >> 24) & 0xff) / 255.0f * texel[3];
            if (alpha <= 0) return;
            for (int i = 0; i < 3; ++i)
                flat_src[i] = static_cast<uint32_t>(((a.col >> (8 * i)) & 0xff) * texel[i] * alpha + 0.5f);
            flat_src[3] = static_cast<uint32_t>(alpha * 255.0f + 0.5f);
            flat_keep = 255 - flat_src[3];
        }
        const ImVec2* corners[3] = {&a.pos, &b.pos, &c.pos};
        for (int y = y0; y < y1; ++y) {
            uint32_t* row = &pixels_[static_cast<size_t>(y) * width_];
            // Narrow the scan to where the row crosses the triangle; the edge tests below stay exact.
            const float py = y + 0.5f;
            float span_min = static_cast<float>(x1), span_max = static_cast<float>(x0);
            for (int i = 0; i < 3; ++i) {
                const ImVec2 &p = *corners[i], &q = *corners[(i + 1) % 3];
                if ((p.y < py && q.y < py) || (p.y > py && q.y > py)) continue;
                const float cross = p.y == q.y ? p.x : p.x + (q.x - p.x) * (py - p.y) / (q.y - p.y);
                span_min = std::min({span_min, cross, p.y == q.y ? q.x : cross});
                span_max = std::max({span_max, cross, p.y == q.y ? q.x : cross});
            }
            const int row_x0 = std::max(x0, static_cast<int>(span_min) - 1);
            const int row_x1 = std::min(x1, static_cast<int>(span_max) + 2);
            for (int x = row_x0; x < row_x1; ++x) {
                const float px = x + 0.5f;
                const float ea = edge(b.pos, c.pos, px, py), eb = edge(c.pos, a.pos, px, py), ec = edge(a.pos, b.pos, px, py);
                if (ea < 0 || eb < 0 || ec < 0 || (ea == 0 && !own_a) || (eb == 0 && !own_b) || (ec == 0 && !own_c)) continue;
                if (flat) {
                    uint32_t out = 0;
                    for (int i = 0; i < 4; ++i) {
                        const uint32_t dst = (row[x] >> (8 * i)) & 0xff;
                        out |= std::min(255u, flat_src[i] + (dst * flat_keep + 127) / 255) << (8 * i);
                    }
                    row[x] = out;
                    continue;
                }
                const float wa = ea / area, wb = eb / area, wc = ec / area;
                float color[4];
                for (int i = 0; i < 4; ++i) {
                    const int shift = 8 * i;
                    color[i] = (((a.col >> shift) & 0xff) * wa + ((b.col >> shift) & 0xff) * wb + ((c.col >> shift) & 0xff) * wc) / 255.0f;
                }
                if (tex) {
                    float texel[4];
                    sample(*tex, a.uv.x * wa + b.uv.x * wb + c.uv.x * wc, a.uv.y * wa + b.uv.y * wb + c.uv.y * wc, texel);
                    for (int i = 0; i < 4; ++i) color[i] *= texel[i];
                }
                const float alpha = color[3];
                if (alpha <= 0) continue;
                uint32_t out = 0;
                for (int i = 0; i < 4; ++i) {
                    const float src = i == 3 ? alpha : color[i] * alpha;
                    const float dst = ((row[x] >> (8 * i)) & 0xff) / 255.0f;
                    out |= static_cast<uint32_t>(std::min(1.0f, src + dst * (1 - alpha)) * 255.0f + 0.5f) << (8 * i);
                }
                row[x] = out;
            }
        }
    }

    int width_ = 0, height_ = 0;
    std::vector<uint32_t> pixels_;
};

}  // namespace g64shell
