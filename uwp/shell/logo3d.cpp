// Port-owned (P5 shell). See logo3d.h.
#include "logo3d.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace g64shell {
namespace {

struct V3 {
    float x, y, z;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 normalize(V3 a) {
    const float length = std::sqrt(dot(a, a));
    return length > 0.0f ? a * (1.0f / length) : a;
}
V3 lerp(V3 a, V3 b, float t) { return a + (b - a) * t; }

enum class Paint { Green, Blue, Yellow, Red };

struct Quad {
    std::array<V3, 4> p;
    V3 normal;  // outward, object space
    Paint paint;
    bool hull;  // lies on one of the 6 outer planes of the bounding box (never occluded)
};

// Proportions and 48-quad topology from the N64 3D emblem (Zurich Extra Black stems,
// four corner pillars of width kThick on a 2x2 footprint, diagonal bars joining the
// inner pillar walls from [0, +kHalfH] to [-kHalfH, 0] with no horizontal shelf on top).
constexpr float kOuter = 1.0f;
constexpr float kInner = 0.35793f;              // 1.02633 / 2.86736
constexpr float kThick = kOuter - kInner;       // ~0.321 of full width (Zurich Extra Black stem)
constexpr float kHalfH = 1.05164f;              // 3.01542 / 2.86736
constexpr float kSpan = 2.0f * kOuter - kThick;
constexpr int kSubU = 6;                        // painter's-sort subdivision (no Z-buffer in ImDrawList)
constexpr int kSubV = 3;

struct SideFrame {
    V3 origin, along, inward;
};
constexpr std::array<SideFrame, 4> kSides = {{
    {{-kOuter, 0, -kOuter}, {1, 0, 0}, {0, 0, 1}},
    {{kOuter, 0, -kOuter}, {0, 0, 1}, {-1, 0, 0}},
    {{kOuter, 0, kOuter}, {-1, 0, 0}, {0, 0, -1}},
    {{-kOuter, 0, kOuter}, {0, 0, -1}, {1, 0, 0}},
}};

V3 side_point(const SideFrame& side, float t, float y, float s) {
    return side.origin + side.along * t + side.inward * s + V3{0, y, 0};
}

void add_quad(std::vector<Quad>& out, std::array<V3, 4> p, V3 solid_center, Paint paint, bool hull) {
    V3 normal = normalize(cross(p[1] - p[0], p[3] - p[0]));
    const V3 face_center = (p[0] + p[1] + p[2] + p[3]) * 0.25f;
    if (dot(normal, face_center - solid_center) < 0.0f) {
        normal = normal * -1.0f;
        std::swap(p[1], p[3]);
    }
    const bool long_01 = dot(p[1] - p[0], p[1] - p[0]) >= dot(p[3] - p[0], p[3] - p[0]);
    const int nu = long_01 ? kSubU : kSubV;
    const int nv = long_01 ? kSubV : kSubU;
    auto bilerp = [&](float u, float v) { return lerp(lerp(p[0], p[1], u), lerp(p[3], p[2], u), v); };
    for (int iu = 0; iu < nu; ++iu) {
        const float u0 = static_cast<float>(iu) / nu, u1 = static_cast<float>(iu + 1) / nu;
        for (int iv = 0; iv < nv; ++iv) {
            const float v0 = static_cast<float>(iv) / nv, v1 = static_cast<float>(iv + 1) / nv;
            out.push_back(Quad{{bilerp(u0, v0), bilerp(u1, v0), bilerp(u1, v1), bilerp(u0, v1)}, normal, paint, hull});
        }
    }
}

const std::vector<Quad>& logo_mesh() {
    static const std::vector<Quad> mesh = [] {
        std::vector<Quad> quads;
        for (size_t i = 0; i < kSides.size(); ++i) {
            const SideFrame& side = kSides[i];
            // At kLogoFrontYaw (+pi/4), side 3 (x = -kOuter) is front-left (Green) and
            // side 0 (z = -kOuter) is front-right (Blue), matching the official emblem.
            const Paint pri = (i % 2 == 1) ? Paint::Green : Paint::Blue;
            const Paint sec = (pri == Paint::Green) ? Paint::Blue : Paint::Green;
            const Paint top_slant = (pri == Paint::Green) ? Paint::Red : Paint::Green;
            const Paint bot_slant = (pri == Paint::Green) ? Paint::Blue : Paint::Red;
            auto pt = [&](float t, float y, float s) { return side_point(side, t, y, s); };

            const V3 pillar_c = pt(kThick * 0.5f, 0.0f, kThick * 0.5f);
            add_quad(quads, {pt(0, kHalfH, 0), pt(kThick, kHalfH, 0), pt(kThick, kHalfH, kThick), pt(0, kHalfH, kThick)}, pillar_c, Paint::Yellow, true);
            add_quad(quads, {pt(0, -kHalfH, 0), pt(kThick, -kHalfH, 0), pt(kThick, -kHalfH, kThick), pt(0, -kHalfH, kThick)}, pillar_c, Paint::Yellow, true);
            add_quad(quads, {pt(0, 0, 0), pt(kThick, 0, 0), pt(kThick, kHalfH, 0), pt(0, kHalfH, 0)}, pillar_c, pri, true);
            add_quad(quads, {pt(0, -kHalfH, 0), pt(kThick, -kHalfH, 0), pt(kThick, 0, 0), pt(0, 0, 0)}, pillar_c, pri, true);
            add_quad(quads, {pt(0, 0, 0), pt(0, 0, kThick), pt(0, kHalfH, kThick), pt(0, kHalfH, 0)}, pillar_c, sec, true);
            add_quad(quads, {pt(0, -kHalfH, 0), pt(0, -kHalfH, kThick), pt(0, 0, kThick), pt(0, 0, 0)}, pillar_c, sec, true);
            add_quad(quads, {pt(0, 0, kThick), pt(kThick, 0, kThick), pt(kThick, kHalfH, kThick), pt(0, kHalfH, kThick)}, pillar_c, pri, false);
            add_quad(quads, {pt(kThick, -kHalfH, 0), pt(kThick, -kHalfH, kThick), pt(kThick, 0, kThick), pt(kThick, 0, 0)}, pillar_c, sec, false);

            const V3 bar_c = pt(kOuter, 0.0f, kThick * 0.5f);
            add_quad(quads, {pt(kThick, kHalfH, 0), pt(kSpan, 0, 0), pt(kSpan, -kHalfH, 0), pt(kThick, 0, 0)}, bar_c, pri, true);
            add_quad(quads, {pt(kThick, kHalfH, kThick), pt(kSpan, 0, kThick), pt(kSpan, -kHalfH, kThick), pt(kThick, 0, kThick)}, bar_c, pri, false);
            add_quad(quads, {pt(kThick, kHalfH, 0), pt(kThick, kHalfH, kThick), pt(kSpan, 0, kThick), pt(kSpan, 0, 0)}, bar_c, top_slant, false);
            add_quad(quads, {pt(kThick, 0, 0), pt(kThick, 0, kThick), pt(kSpan, -kHalfH, kThick), pt(kSpan, -kHalfH, 0)}, bar_c, bot_slant, false);
        }
        return quads;
    }();
    return mesh;
}

ImU32 shade(Paint paint, float light, ImU32 tint_color, float tint) {
    // N64 emblem palette (Green, Blue, Yellow, Red) matched to the 3D reference and concept art.
    static constexpr int kColors[4][3] = {{8, 148, 48}, {4, 38, 172}, {255, 190, 0}, {244, 32, 22}};
    const int* c = kColors[static_cast<int>(paint)];
    const float tr = static_cast<float>((tint_color >> IM_COL32_R_SHIFT) & 0xff);
    const float tg = static_cast<float>((tint_color >> IM_COL32_G_SHIFT) & 0xff);
    const float tb = static_cast<float>((tint_color >> IM_COL32_B_SHIFT) & 0xff);
    auto mix = [&](int base, float target) {
        const float lit = std::min(255.0f, base * light);
        return static_cast<int>(lit + (target - lit) * tint);
    };
    return IM_COL32(mix(c[0], tr), mix(c[1], tg), mix(c[2], tb), 255);
}

}  // namespace

void draw_n_logo(ImDrawList* draw_list, ImVec2 center, float size, float yaw, float pitch, ImU32 tint_color,
                 float tint) {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    auto to_view = [&](V3 v) {
        const float x = v.x * cy - v.z * sy;
        const float z = v.x * sy + v.z * cy;
        return V3{x, v.y * cp + z * sp, z * cp - v.y * sp};
    };
    constexpr float kCamera = 7.0f;  // camera at (0, 0, -kCamera) in view space, looking +z
    const float pixels = size / 3.5f;
    const V3 light = normalize({-0.4f, 0.6f, -1.0f});

    struct Visible {
        ImVec2 p[4];
        float depth;
        ImU32 color;
        bool hull;
    };
    std::vector<Visible> faces;
    faces.reserve(logo_mesh().size() / 2);
    for (const Quad& quad : logo_mesh()) {
        V3 view[4];
        V3 face_center{0, 0, 0};
        for (int i = 0; i < 4; ++i) {
            view[i] = to_view(quad.p[i]);
            face_center = face_center + view[i] * 0.25f;
        }
        const V3 normal = to_view(quad.normal);
        const V3 to_camera = V3{0, 0, -kCamera} - face_center;
        if (dot(normal, to_camera) <= 0.0f) continue;
        Visible face;
        for (int i = 0; i < 4; ++i) {
            const float perspective = kCamera / (kCamera + view[i].z);
            face.p[i] = ImVec2(center.x + view[i].x * pixels * perspective, center.y - view[i].y * pixels * perspective);
        }
        face.depth = dot(to_camera, to_camera);
        face.color = shade(quad.paint, 0.85f + 0.2f * std::max(0.0f, dot(normal, light)), tint_color, tint);
        face.hull = quad.hull;
        faces.push_back(face);
    }
    std::sort(faces.begin(), faces.end(), [](const Visible& a, const Visible& b) {
        if (a.hull != b.hull) return !a.hull;
        return a.depth > b.depth;
    });
    // Anti-aliased fill leaves faint seams between adjacent faces; hard edges look cleaner here.
    const ImDrawListFlags saved = draw_list->Flags;
    draw_list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (const Visible& face : faces) draw_list->AddQuadFilled(face.p[0], face.p[1], face.p[2], face.p[3], face.color);
    draw_list->Flags = saved;
}

}  // namespace g64shell
