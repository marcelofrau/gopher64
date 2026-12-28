#pragma once
// Port-owned: drawing helpers of shell.cpp shared with the other shell pages.

#include <imgui.h>

#include <initializer_list>

struct SDL_Texture;

namespace g64shell {

enum class PadBtn { A, B, X, Y, DPad, LeftRight, LB, RB };
struct ButtonHint {
    PadBtn button;
    const char* label;
};

constexpr ImU32 kInk = IM_COL32(40, 52, 80, 255);
// InvisibleButton opts out of gamepad/keyboard navigation unless asked (ImGui 1.92+).
constexpr ImGuiButtonFlags kNav = ImGuiButtonFlags_EnableNav;
// Left and Right alternate, so an odd index means Right.
constexpr ImGuiKey kStepKeys[] = {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft,
                                  ImGuiKey_GamepadLStickRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow};

ImU32 rgba(int r, int g, int b, float a);
void draw_hint_bar(ImDrawList* draw, ImFont* font, ImVec2 pos, float scale, float alpha,
                   std::initializer_list<ButtonHint> hints);
void draw_help(ImDrawList* draw, ImFont* font, ImVec2 pos, float scale, const char* help);
void draw_cover_art(ImDrawList* draw, SDL_Texture* tex, float tw, float th, ImVec2 min, ImVec2 max, float round,
                    ImU32 tint);
void focus_last_item();

}  // namespace g64shell
