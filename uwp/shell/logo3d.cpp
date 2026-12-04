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

enum class Paint { Top, SideX, SideZ, Slant };

struct Quad {
    std::array<V3, 4> p;
    V3 normal;  // outward, object space
    Paint paint;
};

// Object space: four square pillars on the corners of a 2x2 footprint and one slanted bar per
// side, running from the top of one pillar to the foot of the next (counter-clockwise from
// above), so every side of the solid reads as an "N".
constexpr float kSide = 2.0f;
constexpr float kThick = 0.56f;  // pillar and bar thickness
constexpr float kHalfH = 0.93f;  // half height
constexpr float kBar = 0.52f;    // horizontal width of a slanted bar
constexpr int kStrips = 4;       // painter's-sort subdivision of long faces

struct SideFrame {
    V3 origin, along, inward;
};
constexpr std::array<SideFrame, 4> kSides = {{
    {{-1, 0, -1}, {1, 0, 0}, {0, 0, 1}},
    {{1, 0, -1}, {0, 0, 1}, {-1, 0, 0}},
    {{1, 0, 1}, {-1, 0, 0}, {0, 0, -1}},
    {{-1, 0, 1}, {0, 0, -1}, {1, 0, 0}},
}};

V3 side_point(const SideFrame& side, float t, float y, float s) {
    return side.origin + side.along * t + side.inward * s + V3{0, y, 0};
}

void add_quad(std::vector<Quad>& out, std::array<V3, 4> p, V3 solid_center) {
    V3 normal = normalize(cross(p[1] - p[0], p[3] - p[0]));
    const V3 face_center = (p[0] + p[1] + p[2] + p[3]) * 0.25f;
    if (dot(normal, face_center - solid_center) < 0.0f) {
        normal = normal * -1.0f;
        std::swap(p[1], p[3]);
    }
    Paint paint = Paint::Slant;
    if (std::fabs(normal.y) > 0.99f) paint = Paint::Top;
    else if (std::fabs(normal.y) < 0.05f) paint = std::fabs(normal.x) > std::fabs(normal.z) ? Paint::SideX : Paint::SideZ;
    // Split the face into strips along its longer direction so the per-face depth sort holds.
    const bool split_01 = dot(p[1] - p[0], p[1] - p[0]) > dot(p[3] - p[0], p[3] - p[0]);
    for (int i = 0; i < kStrips; ++i) {
        const float a = static_cast<float>(i) / kStrips;
        const float b = static_cast<float>(i + 1) / kStrips;
        Quad quad;
        quad.normal = normal;
        quad.paint = paint;
        if (split_01) quad.p = {lerp(p[0], p[1], a), lerp(p[0], p[1], b), lerp(p[3], p[2], b), lerp(p[3], p[2], a)};
        else quad.p = {lerp(p[0], p[3], a), lerp(p[1], p[2], a), lerp(p[1], p[2], b), lerp(p[0], p[3], b)};
        out.push_back(quad);
    }
}

// A prism whose cross-section `ring` (t, y) lies in the side plane, extruded inward by kThick.
void add_prism(std::vector<Quad>& out, const SideFrame& side, const std::array<ImVec2, 4>& ring) {
    std::array<V3, 4> outer;
    std::array<V3, 4> inner;
    V3 center{0, 0, 0};
    for (size_t i = 0; i < 4; ++i) {
        outer[i] = side_point(side, ring[i].x, ring[i].y, 0.0f);
        inner[i] = side_point(side, ring[i].x, ring[i].y, kThick);
        center = center + (outer[i] + inner[i]) * 0.125f;
    }
    add_quad(out, outer, center);
    add_quad(out, {inner[3], inner[2], inner[1], inner[0]}, center);
    for (size_t i = 0; i < 4; ++i) {
        const size_t j = (i + 1) % 4;
        add_quad(out, {outer[i], outer[j], inner[j], inner[i]}, center);
    }
}

const std::vector<Quad>& logo_mesh() {
    static const std::vector<Quad> mesh = [] {
        std::vector<Quad> quads;
        for (const SideFrame& side : kSides) {
            add_prism(quads, side, {{{0, kHalfH}, {kThick, kHalfH}, {kThick, -kHalfH}, {0, -kHalfH}}});
            add_prism(quads, side,
                      {{{kThick, kHalfH}, {kThick + kBar, kHalfH}, {kSide - kThick, -kHalfH}, {kSide - kThick - kBar, -kHalfH}}});
        }
        return quads;
    }();
    return mesh;
}

ImU32 shade(Paint paint, float light, ImU32 tint_color, float tint) {
    // Colours sampled from the concept art (docs/assets/concept-design.png).
    static constexpr int kColors[4][3] = {{248, 184, 0}, {16, 140, 56}, {0, 40, 160}, {232, 32, 24}};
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
    const float pixels = size / 2.9f;
    const V3 light = normalize({-0.4f, 0.6f, -1.0f});

    struct Visible {
        ImVec2 p[4];
        float depth;
        ImU32 color;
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
        faces.push_back(face);
    }
    std::sort(faces.begin(), faces.end(), [](const Visible& a, const Visible& b) { return a.depth > b.depth; });
    // Anti-aliased fill leaves faint seams between adjacent faces; hard edges look cleaner here.
    const ImDrawListFlags saved = draw_list->Flags;
    draw_list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (const Visible& face : faces) draw_list->AddQuadFilled(face.p[0], face.p[1], face.p[2], face.p[3], face.color);
    draw_list->Flags = saved;
}

}  // namespace g64shell
