#pragma once
// Port-owned: controller buttons drawn as glyphs, alone or inside text. A text names a button in
// braces, "Press {A} to play.", so players never read a button name. Shared by the shell and the
// pause menu.

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace g64shell {

enum class PadBtn { A, B, X, Y, DPad, LeftRight, LB, RB, LT, RT, LS, RS, View, Menu };

inline float pad_btn_width(float h, PadBtn btn) {
    switch (btn) {
    case PadBtn::LB:
    case PadBtn::RB: return h * 1.55f;
    case PadBtn::LT:
    case PadBtn::RT: return h * 1.15f;
    case PadBtn::DPad:
    case PadBtn::LeftRight: return h;
    default: return h * 0.96f;
    }
}

// Procedural Xbox controller button glyphs (mirrors Ymir's glossy disc/d-pad legend style).
// Returns the width.
inline float draw_pad_btn(ImDrawList* draw, ImFont* font, ImVec2 pos, float h, PadBtn btn, float alpha) {
    const auto color = [alpha](int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, static_cast<int>(a * alpha)); };
    const ImU32 dark_rim = color(28, 34, 52, 240), shine = color(255, 255, 255, 95), white = color(255, 255, 255);
    const ImU32 body = color(55, 64, 86);
    const float w = pad_btn_width(h, btn);
    const auto letters = [&](const char* text, float size, ImVec2 center, ImU32 ink) {
        const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
        draw->AddText(font, size, ImVec2(center.x - extent.x * 0.5f, center.y - extent.y * 0.52f), ink, text);
    };

    if (btn == PadBtn::LB || btn == PadBtn::RB || btn == PadBtn::LT || btn == PadBtn::RT) {
        const bool trigger = btn == PadBtn::LT || btn == PadBtn::RT, left = btn == PadBtn::LB || btn == PadBtn::LT;
        const ImVec2 p0(pos.x, pos.y + h * (trigger ? 0.0f : 0.08f)), p1(pos.x + w, pos.y + h * (trigger ? 1.0f : 0.92f));
        // A trigger is tall, with one deep curve on its outer side.
        const float round = h * (trigger ? 0.48f : 0.35f);
        const ImDrawFlags corners = !trigger ? ImDrawFlags_RoundCornersAll
                                    : left   ? ImDrawFlags_RoundCornersTopLeft
                                             : ImDrawFlags_RoundCornersTopRight;
        draw->AddRectFilled(p0, p1, body, round, corners);
        draw->AddRect(p0, p1, dark_rim, round, corners, 1.5f);
        letters(btn == PadBtn::LB ? "LB" : btn == PadBtn::RB ? "RB" : left ? "LT" : "RT", h * 0.56f,
                ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f), white);
        return w;
    }

    if (btn == PadBtn::DPad || btn == PadBtn::LeftRight) {
        const ImVec2 c(pos.x + w * 0.5f, pos.y + h * 0.5f);
        const float arm = h * 0.44f;
        const float thick = h * 0.17f;
        const ImU32 hi = color(248, 184, 0);
        draw->AddRectFilled(ImVec2(c.x - arm, c.y - thick), ImVec2(c.x + arm, c.y + thick),
                            btn == PadBtn::LeftRight ? hi : body, thick * 0.45f);
        draw->AddRectFilled(ImVec2(c.x - thick, c.y - arm), ImVec2(c.x + thick, c.y + arm), body, thick * 0.45f);
        draw->AddRect(ImVec2(c.x - arm, c.y - thick), ImVec2(c.x + arm, c.y + thick), dark_rim, thick * 0.45f, 0, 1.5f);
        draw->AddRect(ImVec2(c.x - thick, c.y - arm), ImVec2(c.x + thick, c.y + arm), dark_rim, thick * 0.45f, 0, 1.5f);
        draw->AddCircleFilled(c, thick * 0.55f, color(34, 40, 56));
        return w;
    }

    const float r = h * 0.48f;
    const ImVec2 c(pos.x + r, pos.y + h * 0.5f);
    if (btn == PadBtn::LS || btn == PadBtn::RS) {
        draw->AddCircleFilled(c, r, color(34, 40, 56));
        draw->AddCircleFilled(c, r * 0.72f, color(86, 98, 126));
        draw->AddCircle(c, r, dark_rim, 0, 1.6f);
        letters(btn == PadBtn::LS ? "L" : "R", h * 0.58f, c, white);
        return w;
    }
    if (btn == PadBtn::View || btn == PadBtn::Menu) {
        draw->AddCircleFilled(ImVec2(c.x, c.y + 1.5f), r, color(0, 0, 0, 60));
        draw->AddCircleFilled(c, r, body);
        draw->AddCircle(c, r, dark_rim, 0, 1.6f);
        const float line = std::max(1.0f, h * 0.07f), half = r * 0.46f;
        if (btn == PadBtn::Menu) {
            for (int i = -1; i <= 1; ++i)
                draw->AddRectFilled(ImVec2(c.x - half, c.y + i * half * 0.72f - line * 0.5f),
                                    ImVec2(c.x + half, c.y + i * half * 0.72f + line * 0.5f), white);
        } else {
            const float side = r * 0.62f, shift = r * 0.17f;
            const auto square = [&](float dx, float dy) {
                const ImVec2 p0(c.x + dx - side * 0.5f, c.y + dy - side * 0.42f), p1(c.x + dx + side * 0.5f, c.y + dy + side * 0.42f);
                draw->AddRectFilled(p0, p1, body);
                draw->AddRect(p0, p1, white, 0.0f, 0, line);
            };
            square(-shift, -shift);
            square(shift, shift);
        }
        return w;
    }

    ImU32 fill = color(52, 168, 64), ink = white;
    const char* letter = "A";
    switch (btn) {
    case PadBtn::B: fill = color(220, 48, 42); letter = "B"; break;
    case PadBtn::X: fill = color(38, 118, 224); letter = "X"; break;
    case PadBtn::Y: fill = color(246, 190, 18); letter = "Y"; ink = color(40, 30, 0); break;
    default: break;
    }
    draw->AddCircleFilled(ImVec2(c.x, c.y + 1.5f), r, color(0, 0, 0, 60));
    draw->AddCircleFilled(c, r, fill);
    draw->AddCircleFilled(ImVec2(c.x, c.y - r * 0.28f), r * 0.62f, shine);
    draw->AddCircle(c, r, dark_rim, 0, 1.6f);
    if (btn == PadBtn::X) {  // the X of the pixel font reads as an H
        const float arm = h * 0.17f, line = h * 0.11f;
        draw->AddLine(ImVec2(c.x - arm, c.y - arm * 1.15f), ImVec2(c.x + arm, c.y + arm * 1.15f), ink, line);
        draw->AddLine(ImVec2(c.x + arm, c.y - arm * 1.15f), ImVec2(c.x - arm, c.y + arm * 1.15f), ink, line);
        return w;
    }
    letters(letter, h * 0.68f, c, ink);
    return w;
}

// The button named at `text`, such as "{A}", or null. `end` is set after it.
inline const PadBtn* pad_btn_at(const char* text, const char** end) {
    struct Name { const char* text; PadBtn button; };
    static constexpr Name kNames[] = {
        {"{A}", PadBtn::A}, {"{B}", PadBtn::B}, {"{X}", PadBtn::X}, {"{Y}", PadBtn::Y}, {"{LB}", PadBtn::LB}, {"{RB}", PadBtn::RB},
        {"{LT}", PadBtn::LT}, {"{RT}", PadBtn::RT}, {"{LS}", PadBtn::LS}, {"{RS}", PadBtn::RS}, {"{DPad}", PadBtn::DPad},
        {"{LeftRight}", PadBtn::LeftRight}, {"{View}", PadBtn::View}, {"{Menu}", PadBtn::Menu}};
    if (*text != '{') return nullptr;
    for (const Name& name : kNames) {
        const size_t length = std::strlen(name.text);
        if (std::strncmp(text, name.text, length) == 0) {
            *end = text + length;
            return &name.button;
        }
    }
    return nullptr;
}

// AddText with buttons. Returns the size; `draw` may be null to only measure.
inline ImVec2 rich_text(ImDrawList* draw, ImFont* font, float size, ImVec2 pos, ImU32 color, const char* text, float wrap = 0.0f) {
    const char* end = nullptr;
    bool has_button = false;
    for (const char* p = std::strchr(text, '{'); p && !has_button; p = std::strchr(p + 1, '{')) has_button = pad_btn_at(p, &end) != nullptr;
    if (!has_button) {
        if (draw) draw->AddText(font, size, pos, color, text, nullptr, wrap);
        return font->CalcTextSizeA(size, FLT_MAX, wrap, text);
    }
    const float line = font->CalcTextSizeA(size, FLT_MAX, 0.0f, "A").y, glyph = size * 0.98f;
    const float alpha = ((color >> IM_COL32_A_SHIFT) & 0xFF) > 150 ? 1.0f : ((color >> IM_COL32_A_SHIFT) & 0xFF) / 150.0f;
    float x = 0.0f, y = 0.0f, widest = 0.0f, gap = 0.0f;
    // One word, drawn at x or only measured.
    const auto word = [&](const char* from, const char* to, bool paint) {
        float w = 0.0f;
        while (from < to) {
            if (const PadBtn* button = pad_btn_at(from, &end)) {
                if (paint) draw_pad_btn(draw, font, ImVec2(std::floor(pos.x + x + w), std::floor(pos.y + y + (line - glyph) * 0.5f)), glyph, *button, alpha);
                w += pad_btn_width(glyph, *button);
                from = end;
                continue;
            }
            const char* run = from + 1;
            while (run < to && !pad_btn_at(run, &end)) ++run;
            if (paint) draw->AddText(font, size, ImVec2(pos.x + x + w, pos.y + y), color, from, run);
            w += font->CalcTextSizeA(size, FLT_MAX, 0.0f, from, run).x;
            from = run;
        }
        return w;
    };
    const float space = font->CalcTextSizeA(size, FLT_MAX, 0.0f, " ").x;
    for (const char* p = text; *p;) {
        if (*p == '\n') {
            x = gap = 0.0f;
            y += line;
            ++p;
        } else if (*p == ' ') {
            gap += space;
            ++p;
        } else {
            const char* stop = p;
            while (*stop && *stop != ' ' && *stop != '\n') ++stop;
            const float w = word(p, stop, false);
            if (wrap > 0.0f && x > 0.0f && x + gap + w > wrap) {
                x = 0.0f;
                y += line;
            } else {
                x += gap;
            }
            gap = 0.0f;
            if (draw) word(p, stop, true);
            x += w;
            widest = std::max(widest, x);
            p = stop;
        }
    }
    return ImVec2(widest, y + line);
}
inline ImVec2 rich_text_size(ImFont* font, float size, const char* text, float wrap = 0.0f) {
    return rich_text(nullptr, font, size, ImVec2(0, 0), 0, text, wrap);
}

}  // namespace g64shell
