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

namespace {

struct RGB {
    int r, g, b;
};

struct Tri {
    V3 p[3];
    V3 normal;
    RGB color;
    float bias;  // subtle view-Z layer bias for coplanar surface features (glint, teeth)
};

void add_gopher_tri(std::vector<Tri>& out, V3 p0, V3 p1, V3 p2, RGB col, V3 center, float bias = 0.0f) {
    V3 n = normalize(cross(p1 - p0, p2 - p0));
    const V3 fc = (p0 + p1 + p2) * (1.0f / 3.0f);
    if (dot(n, fc - center) < 0.0f) {
        std::swap(p1, p2);
        n = n * -1.0f;
    }
    out.push_back(Tri{{p0, p1, p2}, n, col, bias});
}

void add_gopher_quad(std::vector<Tri>& out, V3 p0, V3 p1, V3 p2, V3 p3, RGB col, V3 center, float bias = 0.0f) {
    add_gopher_tri(out, p0, p1, p2, col, center, bias);
    add_gopher_tri(out, p0, p2, p3, col, center, bias);
}

const std::vector<Tri>& gopher_mesh() {
    static const std::vector<Tri> mesh = [] {
        constexpr float kPi = 3.14159265358979323846f;
        // Palette matched directly to data/icon/gopher64.png.
        constexpr RGB kBlueTop{4, 152, 206};
        constexpr RGB kBlueBright{6, 134, 214};
        constexpr RGB kBlueMid{8, 108, 198};
        constexpr RGB kBlueDeep{18, 76, 178};
        constexpr RGB kBlueDark{38, 56, 156};
        constexpr RGB kCyan{0, 148, 186};
        constexpr RGB kEarOut{28, 60, 168};
        constexpr RGB kEarInner{216, 74, 26};
        constexpr RGB kEarDeep{74, 34, 78};
        constexpr RGB kEyeCream{252, 238, 192};
        constexpr RGB kEyeWarm{244, 222, 164};
        constexpr RGB kEyeShade{224, 188, 114};
        constexpr RGB kNavy{26, 35, 82};
        constexpr RGB kHighlight{255, 248, 222};
        constexpr RGB kNoseTop{226, 70, 32};
        constexpr RGB kNoseSide{136, 30, 74};
        constexpr RGB kNoseBot{36, 32, 82};
        constexpr RGB kMuzzleHi{252, 184, 34};
        constexpr RGB kMuzzleMid{236, 142, 20};
        constexpr RGB kTooth{244, 224, 166};
        constexpr RGB kToothShade{224, 196, 132};
        constexpr RGB kGreenHi{48, 178, 52};
        constexpr RGB kGreenMid{20, 148, 66};
        constexpr RGB kGreenTeal{8, 126, 114};
        constexpr RGB kGreenDark{14, 114, 62};

        std::vector<Tri> tris;
        tris.reserve(440);

        // 1. 12-sided symmetric low-poly head + green shirt bust.
        constexpr int kSegs = 12;
        struct RingSpec {
            float y, rx, rz, zs;
        };
        constexpr RingSpec kRings[] = {
            {-0.98f, 0.56f, 0.40f, -0.02f},  // 0: flat bottom
            {-0.82f, 0.90f, 0.54f,  0.00f},  // 1: widest lower shoulders
            {-0.52f, 0.80f, 0.52f,  0.00f},  // 2: upper shoulders
            {-0.28f, 0.64f, 0.50f,  0.01f},  // 3: collar / chin
            {-0.04f, 0.72f, 0.54f,  0.02f},  // 4: lower cheeks
            { 0.26f, 0.75f, 0.56f,  0.01f},  // 5: mid-face
            { 0.60f, 0.68f, 0.54f,  0.00f},  // 6: forehead
            { 0.84f, 0.44f, 0.38f, -0.02f},  // 7: crown bevel
            { 0.91f, 0.22f, 0.20f, -0.02f},  // 8: flat N64 crown
        };
        constexpr int kRingCount = static_cast<int>(sizeof(kRings) / sizeof(kRings[0]));

        V3 pts[kRingCount][kSegs];
        for (int r = 0; r < kRingCount; ++r) {
            for (int i = 0; i < kSegs; ++i) {
                const float a = (static_cast<float>(i) + 0.5f) * (2.0f * kPi / kSegs);
                pts[r][i] = {std::sin(a) * kRings[r].rx, kRings[r].y, std::cos(a) * kRings[r].rz + kRings[r].zs};
            }
        }

        const V3 bot_c{0.0f, -0.98f, -0.02f};
        const V3 top_c{0.0f, 0.92f, -0.02f};
        for (int i = 0; i < kSegs; ++i) {
            const int j = (i + 1) % kSegs;
            add_gopher_tri(tris, bot_c, pts[0][j], pts[0][i], kGreenDark, {0.0f, -0.5f, 0.0f});
            add_gopher_tri(tris, top_c, pts[kRingCount - 1][i], pts[kRingCount - 1][j], kBlueTop, {0.0f, 0.4f, 0.0f});
        }

        constexpr RGB kGreens[4] = {kGreenHi, kGreenMid, kGreenTeal, kGreenDark};
        constexpr RGB kBlues[6] = {kBlueBright, kBlueMid, kBlueDeep, kCyan, kBlueMid, kBlueDark};
        for (int r = 0; r < kRingCount - 1; ++r) {
            for (int i = 0; i < kSegs; ++i) {
                const int j = (i + 1) % kSegs;
                const V3 p00 = pts[r][i], p01 = pts[r][j];
                const V3 p10 = pts[r + 1][i], p11 = pts[r + 1][j];
                const float mid_x = 0.25f * (p00.x + p01.x + p10.x + p11.x);
                const float mid_z = 0.25f * (p00.z + p01.z + p10.z + p11.z);
                const bool front_facing = mid_z > 0.22f;
                const bool center_front = front_facing && std::fabs(mid_x) < 0.30f;

                RGB col_a = kBlueMid, col_b = kBlueDeep;
                if (r <= 2) {
                    if (r == 2 && center_front) {
                        col_a = kMuzzleHi;
                        col_b = kMuzzleMid;
                    } else {
                        col_a = kGreens[(i + r) % 4];
                        col_b = kGreens[(i + r + 1) % 4];
                    }
                } else if (r == 3) {
                    if (center_front) {
                        col_a = kMuzzleHi;
                        col_b = kMuzzleMid;
                    } else if (front_facing && std::fabs(mid_x) < 0.52f) {
                        col_a = kBlueMid;
                        col_b = kBlueDeep;
                    } else {
                        col_a = kBlueDeep;
                        col_b = kBlueDark;
                    }
                } else if (r >= 6) {
                    col_a = ((i + r) % 2 == 0) ? kBlueTop : kBlueBright;
                    col_b = ((i + r) % 2 == 0) ? kBlueMid : kBlueTop;
                } else {
                    col_a = kBlues[(i * 2 + r) % 6];
                    col_b = kBlues[(i * 2 + r + 1) % 6];
                }

                const V3 c_ref{0.0f, 0.5f * (kRings[r].y + kRings[r + 1].y), 0.0f};
                if (r == 1 && center_front) {
                    // Golden V-neck chest triangle.
                    const V3 mid_bot = (p00 + p01) * 0.5f;
                    add_gopher_tri(tris, p10, p11, mid_bot, kMuzzleHi, c_ref);
                    add_gopher_tri(tris, p00, mid_bot, p10, kGreenHi, c_ref);
                    add_gopher_tri(tris, mid_bot, p01, p11, kGreenMid, c_ref);
                } else if ((i + r) % 2 == 0) {
                    add_gopher_tri(tris, p00, p01, p11, col_a, c_ref);
                    add_gopher_tri(tris, p00, p11, p10, col_b, c_ref);
                } else {
                    add_gopher_tri(tris, p00, p01, p10, col_a, c_ref);
                    add_gopher_tri(tris, p01, p11, p10, col_b, c_ref);
                }
            }
        }

        // 2. Faceted ears (angled outward with vibrant orange/plum inner recess).
        for (float side : {-1.0f, 1.0f}) {
            const float ex = side * 0.65f, ey = 0.70f, ez = -0.02f;
            const float ang = -side * 0.44f;
            const float ca = std::cos(ang), sa = std::sin(ang);
            auto ep = [&](float lx, float ly, float lz) -> V3 {
                return {ex + (lx * ca - ly * sa) * side, ey + (lx * sa + ly * ca), ez + lz};
            };
            const V3 ring_f[5] = {ep(-0.18f, -0.15f, 0.11f), ep(0.16f, -0.17f, 0.09f), ep(0.26f, 0.07f, 0.07f),
                                  ep(0.09f, 0.24f, 0.07f), ep(-0.15f, 0.17f, 0.09f)};
            const V3 ring_b[5] = {ep(-0.18f, -0.15f, -0.14f), ep(0.16f, -0.17f, -0.12f), ep(0.26f, 0.07f, -0.10f),
                                  ep(0.09f, 0.24f, -0.10f), ep(-0.15f, 0.17f, -0.12f)};
            const V3 inner_f[5] = {ep(-0.08f, -0.08f, 0.122f), ep(0.10f, -0.09f, 0.105f), ep(0.17f, 0.05f, 0.092f),
                                   ep(0.04f, 0.14f, 0.092f), ep(-0.07f, 0.10f, 0.105f)};
            const V3 ear_c{ex, ey, ez - 0.02f};
            const V3 bc = ep(0.02f, 0.02f, -0.15f);
            const V3 ic = ep(0.03f, 0.01f, 0.105f);
            for (int k = 0; k < 5; ++k) {
                const int kn = (k + 1) % 5;
                add_gopher_quad(tris, ring_f[k], ring_f[kn], ring_b[kn], ring_b[k],
                                (k % 2 == 0) ? kEarOut : kBlueDark, ear_c);
                add_gopher_quad(tris, ring_f[k], ring_f[kn], inner_f[kn], inner_f[k],
                                (k < 3) ? kEarOut : kBlueDeep, ear_c, 0.01f);
                add_gopher_tri(tris, bc, ring_b[kn], ring_b[k], (k % 2 == 0) ? kBlueDeep : kBlueDark, ear_c);
                add_gopher_tri(tris, ic, inner_f[k], inner_f[kn],
                               (k == 0 || k == 1 || k == 4) ? kEarInner : kEarDeep, ear_c, 0.02f);
            }
        }

        // 3. Big octagonal eyes (annular eye-white ring + zero-overlap navy pupil + square glint).
        for (float side : {-1.0f, 1.0f}) {
            const float cx = side * 0.30f, cy = 0.34f, cz = 0.48f;
            const float yaw_e = side * 0.22f;
            const float cyw = std::cos(yaw_e), syw = std::sin(yaw_e);
            auto ept = [&](float lx, float ly, float lz) -> V3 {
                return {cx + lx * cyw + lz * syw, cy + ly, cz - lx * syw + lz * cyw};
            };
            const float px_off = -side * 0.022f, py_off = -0.012f;
            V3 oct_back[8], oct_front[8], pup_pts[8];
            for (int k = 0; k < 8; ++k) {
                const float a = (static_cast<float>(k) + 0.5f) * (2.0f * kPi / 8.0f);
                oct_back[k] = ept(std::cos(a) * 0.248f, std::sin(a) * 0.248f, 0.01f);
                oct_front[k] = ept(std::cos(a) * 0.218f, std::sin(a) * 0.218f, 0.12f);
                pup_pts[k] = ept(px_off + std::cos(a) * 0.104f, py_off + std::sin(a) * 0.126f, 0.124f);
            }
            const V3 eye_c = ept(0.0f, 0.0f, 0.0f);
            const V3 pc = ept(px_off, py_off, 0.126f);
            for (int k = 0; k < 8; ++k) {
                const int kn = (k + 1) % 8;
                const RGB side_col = (std::sin((k + 1) * kPi * 0.25f) < 0.0f) ? kEyeShade : kEyeCream;
                add_gopher_quad(tris, oct_back[k], oct_back[kn], oct_front[kn], oct_front[k], side_col, eye_c, 0.03f);
                add_gopher_quad(tris, oct_front[k], oct_front[kn], pup_pts[kn], pup_pts[k],
                                (k < 4) ? kEyeCream : kEyeWarm, eye_c, 0.04f);
                add_gopher_tri(tris, pc, pup_pts[k], pup_pts[kn], kNavy, eye_c, 0.05f);
            }
            const float hx = px_off - 0.026f, hy = py_off + 0.036f, hs = 0.037f;
            add_gopher_quad(tris, ept(hx - hs, hy - hs, 0.132f), ept(hx + hs, hy - hs, 0.132f),
                            ept(hx + hs, hy + hs, 0.132f), ept(hx - hs, hy + hs, 0.132f), kHighlight, eye_c, 0.14f);
        }

        // 4. Faceted golden-amber muzzle & chin.
        const V3 mz_b[8] = {{-0.36f, 0.02f, 0.50f}, {-0.24f, 0.17f, 0.54f}, {0.00f, 0.20f, 0.56f},
                            {0.24f, 0.17f, 0.54f},  {0.36f, 0.02f, 0.50f},  {0.28f, -0.28f, 0.50f},
                            {0.00f, -0.40f, 0.52f}, {-0.28f, -0.28f, 0.50f}};
        const V3 mz_f[8] = {{-0.26f, -0.02f, 0.67f}, {-0.17f, 0.11f, 0.69f}, {0.00f, 0.13f, 0.72f},
                            {0.17f, 0.11f, 0.69f},   {0.26f, -0.02f, 0.67f}, {0.19f, -0.25f, 0.63f},
                            {0.00f, -0.34f, 0.63f},  {-0.19f, -0.25f, 0.63f}};
        const V3 mz_c{0.0f, -0.06f, 0.45f};
        const V3 mfc{0.0f, -0.06f, 0.71f};
        for (int k = 0; k < 8; ++k) {
            const int kn = (k + 1) % 8;
            add_gopher_quad(tris, mz_b[k], mz_b[kn], mz_f[kn], mz_f[k], (k < 4) ? kMuzzleHi : kMuzzleMid, mz_c, 0.03f);
            add_gopher_tri(tris, mfc, mz_f[k], mz_f[kn],
                           (k == 1 || k == 2 || k == 6 || k == 7) ? kMuzzleHi : kMuzzleMid, mz_c, 0.04f);
        }

        // 5. Faceted red-orange / plum gemstone nose.
        const V3 n_b[6] = {{-0.18f, 0.08f, 0.67f}, {-0.13f, 0.20f, 0.66f}, {0.13f, 0.20f, 0.66f},
                           {0.18f, 0.08f, 0.67f},  {0.09f, 0.00f, 0.69f},  {-0.09f, 0.00f, 0.69f}};
        const V3 n_f[6] = {{-0.12f, 0.09f, 0.80f}, {-0.09f, 0.18f, 0.79f}, {0.09f, 0.18f, 0.79f},
                           {0.12f, 0.09f, 0.80f},  {0.06f, 0.03f, 0.79f},  {-0.06f, 0.03f, 0.79f}};
        const RGB n_side[6] = {kNoseSide, kNoseTop, kNoseSide, kNoseBot, kNoseBot, kNoseBot};
        const RGB n_face[6] = {kNoseSide, kNoseTop, kNoseSide, kNoseBot, kNoseBot, kNoseSide};
        const V3 nc{0.0f, 0.10f, 0.60f};
        const V3 nfc{0.0f, 0.11f, 0.83f};
        for (int k = 0; k < 6; ++k) {
            const int kn = (k + 1) % 6;
            add_gopher_quad(tris, n_b[k], n_b[kn], n_f[kn], n_f[k], n_side[k], nc, 0.06f);
            add_gopher_tri(tris, nfc, n_f[k], n_f[kn], n_face[k], nc, 0.07f);
        }

        // 6. Grin mouth + two protruding 3D buck teeth.
        const V3 mouth[5] = {{-0.22f, -0.07f, 0.705f}, {0.00f, -0.03f, 0.740f}, {0.22f, -0.07f, 0.705f},
                             {0.11f, -0.19f, 0.682f},  {-0.11f, -0.19f, 0.682f}};
        const V3 mc{0.0f, -0.10f, 0.55f};
        add_gopher_tri(tris, mouth[0], mouth[1], mouth[4], kNavy, mc, 0.07f);
        add_gopher_tri(tris, mouth[1], mouth[2], mouth[3], kNavy, mc, 0.07f);
        add_gopher_tri(tris, mouth[1], mouth[3], mouth[4], kNavy, mc, 0.07f);

        for (float side : {-1.0f, 1.0f}) {
            const float x0 = (side > 0.0f) ? 0.012f : -0.106f;
            const float x1 = (side > 0.0f) ? 0.106f : -0.012f;
            const float y_top = -0.056f, y_bot = -0.172f;
            const float zb0 = 0.720f + ((side > 0.0f) ? 0.012f : 0.0f);
            const float zb1 = 0.720f + ((side > 0.0f) ? 0.0f : 0.012f);
            const float zf0 = 0.752f + ((side > 0.0f) ? 0.012f : 0.0f);
            const float zf1 = 0.752f + ((side > 0.0f) ? 0.0f : 0.012f);
            const V3 tc{0.5f * (x0 + x1), 0.5f * (y_top + y_bot), 0.70f};
            add_gopher_quad(tris, {x0, y_top, zf0}, {x1, y_top, zf1}, {x1, y_bot, zf1}, {x0, y_bot, zf0}, kTooth, tc, 0.10f);
            add_gopher_quad(tris, {x0, y_bot, zb0}, {x1, y_bot, zb1}, {x1, y_bot, zf1}, {x0, y_bot, zf0}, kToothShade, tc, 0.09f);
            add_gopher_quad(tris, {x0, y_top, zb0}, {x0, y_top, zf0}, {x0, y_bot, zf0}, {x0, y_bot, zb0}, kToothShade, tc, 0.09f);
            add_gopher_quad(tris, {x1, y_top, zf1}, {x1, y_top, zb1}, {x1, y_bot, zb1}, {x1, y_bot, zf1}, kToothShade, tc, 0.09f);
        }
        return tris;
    }();
    return mesh;
}

ImU32 shade_rgb(RGB c, float light, ImU32 tint_color, float tint) {
    const float tr = static_cast<float>((tint_color >> IM_COL32_R_SHIFT) & 0xff);
    const float tg = static_cast<float>((tint_color >> IM_COL32_G_SHIFT) & 0xff);
    const float tb = static_cast<float>((tint_color >> IM_COL32_B_SHIFT) & 0xff);
    auto mix = [&](int base, float target) {
        const float lit = std::min(255.0f, base * light);
        return static_cast<int>(lit + (target - lit) * tint);
    };
    return IM_COL32(mix(c.r, tr), mix(c.g, tg), mix(c.b, tb), 255);
}

}  // namespace

void draw_gopher_logo(ImDrawList* draw_list, ImVec2 center, float size, float yaw, float pitch, ImU32 tint_color,
                      float tint) {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    auto to_view = [&](V3 v) -> V3 {
        const float x = v.x * cy - v.z * sy;
        const float z = v.x * sy + v.z * cy;
        return {x, v.y * cp + z * sp, z * cp - v.y * sp};
    };
    // Camera at (0, 0, +kCamera) looking along -z so yaw = 0 shows the Gopher face-on.
    constexpr float kCamera = 6.5f;
    const float pixels = size * 0.44f;
    const V3 light = normalize({-0.35f, 0.55f, 1.0f});

    struct VisibleTri {
        ImVec2 p[3];
        float sort_z;
        ImU32 color;
    };
    const auto& mesh = gopher_mesh();
    std::vector<VisibleTri> faces;
    faces.reserve(mesh.size() / 2);
    for (const Tri& tri : mesh) {
        V3 v[3];
        V3 fc{0, 0, 0};
        for (int i = 0; i < 3; ++i) {
            v[i] = to_view(tri.p[i]);
            fc = fc + v[i] * (1.0f / 3.0f);
        }
        const V3 normal = to_view(tri.normal);
        const V3 to_camera = V3{0.0f, 0.0f, kCamera} - fc;
        if (dot(normal, to_camera) <= 0.0f) continue;
        VisibleTri out;
        for (int i = 0; i < 3; ++i) {
            const float persp = kCamera / (kCamera - v[i].z);
            out.p[i] = ImVec2(center.x + v[i].x * pixels * persp, center.y - v[i].y * pixels * persp);
        }
        out.sort_z = fc.z + tri.bias;
        out.color = shade_rgb(tri.color, 0.76f + 0.28f * std::max(0.0f, dot(normal, light)), tint_color, tint);
        faces.push_back(out);
    }
    std::sort(faces.begin(), faces.end(), [](const VisibleTri& a, const VisibleTri& b) { return a.sort_z < b.sort_z; });

    const ImDrawListFlags saved = draw_list->Flags;
    draw_list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (const VisibleTri& f : faces) draw_list->AddTriangleFilled(f.p[0], f.p[1], f.p[2], f.color);
    draw_list->Flags = saved;
}

}  // namespace g64shell
