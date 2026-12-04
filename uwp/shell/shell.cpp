// Port-owned (P5 shell). See shell.h.
#include "shell.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

#include <imgui_internal.h>  // SetFocusID: SetKeyboardFocusHere would also activate the item

#include "logo3d.h"

namespace g64shell {
namespace {

constexpr float kCanvasW = 1920.0f;
constexpr float kCanvasH = 1080.0f;
constexpr float kPi = 3.14159265f;

// Boot timeline, seconds: N fades in and spins, cross-fades into the big gopher logo, the GUI
// fades in behind it, the logo slides into the sidebar, then menu and tiles appear.
constexpr float kSpinEnd = 2.6f;
constexpr float kCrossEnd = 3.2f;
constexpr float kGuiBegin = 3.6f;
constexpr float kGuiEnd = 4.2f;
constexpr float kSlideEnd = 5.0f;
constexpr float kIntroEnd = 6.0f;

struct MenuItem {
    const char* label;
    const char* icon;
    Action action;
    int page;  // Shell::Page, when action is None
    bool enabled;
};
// Order and icons from docs/assets/concept-design.png.
constexpr MenuItem kMenu[] = {
    {"Browse", "browse", Action::AddFolder, 0, true},
    {"Open", "open", Action::OpenRom, 0, true},
    {"Settings", "settings", Action::None, 1, true},
    {"Input", "input", Action::None, 2, true},
    {"Cheats", "cheats", Action::None, 3, true},
    {"Netplay", "netplay", Action::None, 0, false},  // shown disabled: netplay is a stub on UWP
    {"About", "about", Action::None, 4, true},
    {"Quit", "quit", Action::Quit, 0, true},
};
constexpr int kMenuCount = static_cast<int>(sizeof(kMenu) / sizeof(kMenu[0]));

// Grid geometry of the concept, canvas pixels.
constexpr float kGridX = 440, kGridY = 160, kGridW = 1350, kGridH = 745;
constexpr float kTileW = 300, kTileH = 207, kStepX = 335, kStepY = 245, kTilePadX = 16, kTilePadY = 20;
constexpr int kColumns = 4;

struct Rect {
    float x, y, w, h;
};
Rect lerp(Rect a, Rect b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.w + (b.w - a.w) * t, a.h + (b.h - a.h) * t};
}
// Logo pieces: side by side on the boot screen, stacked in the sidebar as in the concept.
constexpr float kBigK = 0.8f;  // 375 px tall source art shown 300 px tall
constexpr float kBigX = (kCanvasW - (337 + 8 + 1381) * kBigK) * 0.5f;
constexpr float kBigY = (kCanvasH - 375 * kBigK) * 0.5f;
constexpr Rect kMascotBig{kBigX, kBigY, 337 * kBigK, 375 * kBigK};
constexpr Rect kWordmarkBig{kBigX + 345 * kBigK, kBigY + 75 * kBigK, 1381 * kBigK, 224 * kBigK};
constexpr Rect kMascotSide{68, 18, 165, 184};
constexpr Rect kWordmarkSide{20, 222, 267, 43};

float clamp01(float v) { return std::min(1.0f, std::max(0.0f, v)); }
float phase(float t, float begin, float end) { return clamp01((t - begin) / (end - begin)); }
float ease_out(float u) { return 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u); }
float ease_in_out(float u) { return u < 0.5f ? 4.0f * u * u * u : 1.0f - std::pow(-2.0f * u + 2.0f, 3.0f) * 0.5f; }
ImU32 rgba(int r, int g, int b, float a) { return IM_COL32(r, g, b, static_cast<int>(255.0f * clamp01(a))); }
// Gives gamepad focus to the item just submitted, without pressing it.
void focus_last_item() { ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow()->RootWindowForNav); }
ImTextureID texture_id(SDL_Texture* texture) { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(texture)); }

bool skip_pressed() {
    return ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
           ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
           ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

}  // namespace

Shell::Shell(SDL_Renderer* renderer, ShellOptions options)
    : renderer_(renderer), options_(std::move(options)), library_(options_.local_root), start_ticks_(SDL_GetTicks()) {
    const auto& root = options_.assets_root;
    background_ = load(root / L"background.png");
    sidebar_ = load(root / L"sidebar.png");
    mascot_ = load(root / L"gopher-mascot.png");
    wordmark_ = load(root / L"gopher-text.png");
    for (const MenuItem& item : kMenu) icons_.push_back(load(root / L"icons" / (widen(item.icon) + L".png")));

    size_t size = 0;
    if (void* data = SDL_LoadFile(narrow((root / L"fonts" / L"ChiKareGo2.ttf").wstring()).c_str(), &size)) {
        void* owned = IM_ALLOC(size);  // the atlas frees it
        std::memcpy(owned, data, size);
        SDL_free(data);
        ImFontConfig config;
        config.FontDataOwnedByAtlas = true;
        font_ = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(owned, static_cast<int>(size), 32.0f, &config);
    }
    if (!font_) font_ = ImGui::GetIO().Fonts->AddFontDefault();
    ImGui::GetStyle().Colors[ImGuiCol_NavCursor] = ImVec4(0, 0, 0, 0);  // widgets draw their own focus
}

Shell::~Shell() {
    auto destroy = [](Texture& texture) {
        if (texture.texture) SDL_DestroyTexture(texture.texture);
        texture.texture = nullptr;
    };
    destroy(background_);
    destroy(sidebar_);
    destroy(mascot_);
    destroy(wordmark_);
    for (auto& icon : icons_) destroy(icon);
    for (auto& entry : covers_) destroy(entry.second);
}

Shell::Texture Shell::load(const std::filesystem::path& path) {
    Texture result;
    SDL_Surface* surface = SDL_LoadPNG(narrow(path.wstring()).c_str());
    if (!surface) {
        SDL_Log("shell: cannot load %s: %s", narrow(path.wstring()).c_str(), SDL_GetError());
        return result;
    }
    result.texture = SDL_CreateTextureFromSurface(renderer_, surface);
    result.width = static_cast<float>(surface->w);
    result.height = static_cast<float>(surface->h);
    SDL_DestroySurface(surface);
    return result;
}

const Shell::Texture& Shell::cover(const std::string& title) {
    static const Texture none;
    auto found = covers_.find(title);
    if (found != covers_.end()) return found->second;
    if (covers_loaded_this_frame_ >= 2) return none;  // spread disk reads over frames
    ++covers_loaded_this_frame_;
    const auto path = options_.local_root / L"covers" / (widen(title) + L".png");
    std::error_code error;
    Texture texture = std::filesystem::is_regular_file(path, error) ? load(path) : Texture{};
    return covers_.emplace(title, texture).first->second;
}

Action Shell::frame(const std::string& status, bool busy) {
    const ImGuiIO& io = ImGui::GetIO();
    scale_ = std::min(io.DisplaySize.x / kCanvasW, io.DisplaySize.y / kCanvasH);
    origin_ = ImVec2((io.DisplaySize.x - kCanvasW * scale_) * 0.5f, (io.DisplaySize.y - kCanvasH * scale_) * 0.5f);
    covers_loaded_this_frame_ = 0;
    games_generation_ = library_.snapshot(games_generation_, games_);

    float t = kIntroEnd;
    if (options_.intro) {
        t = (SDL_GetTicks() - start_ticks_) / 1000.0f;
        if (t >= kIntroEnd || skip_pressed()) {
            options_.intro = false;
            t = kIntroEnd;
        }
    }

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    if (focus_pending_ && t >= kIntroEnd) ImGui::SetNextWindowFocus();  // nav needs a focused window
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##shell", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    const Action action = draw_home(t, status, busy || t < kIntroEnd);
    ImGui::End();
    if (t < kIntroEnd) draw_intro(t);
    return action;
}

void Shell::draw_intro(float t) {
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    draw->AddRectFilled(ImVec2(0, 0), display, rgba(0, 0, 0, 1.0f - phase(t, kGuiBegin, kGuiEnd)));
    if (t < kCrossEnd) {
        const float fade_in = phase(t, 0.0f, 0.5f);
        const float cross = phase(t, kSpinEnd, kCrossEnd);
        const float spin = ease_out(phase(t, 0.0f, kSpinEnd));
        const float zoom = 0.35f + 0.65f * ease_out(phase(t, 0.0f, 0.9f));
        // Two full turns that decelerate into the classic front pose.
        draw_n_logo(draw, at(960, 540), 560.0f * scale_ * zoom, kLogoFrontYaw - 4.0f * kPi * (1.0f - spin),
                    kLogoFrontPitch, IM_COL32(0, 0, 0, 255), 1.0f - fade_in * (1.0f - cross));
    }
    if (t >= kSpinEnd && t < kSlideEnd) {
        const float alpha = phase(t, kSpinEnd, kCrossEnd);
        const float slide = ease_in_out(phase(t, kGuiEnd, kSlideEnd));
        auto piece = [&](const Texture& texture, Rect from, Rect to) {
            if (!texture.texture) return;
            const Rect r = lerp(from, to, slide);
            draw->AddImage(texture_id(texture.texture), at(r.x, r.y), at(r.x + r.w, r.y + r.h), ImVec2(0, 0),
                           ImVec2(1, 1), rgba(255, 255, 255, alpha));
        };
        piece(mascot_, kMascotBig, kMascotSide);
        piece(wordmark_, kWordmarkBig, kWordmarkSide);
    }
}

Action Shell::draw_home(float t, const std::string& status, bool busy) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (background_.texture) draw->AddImage(texture_id(background_.texture), ImVec2(0, 0), display);
    else draw->AddRectFilledMultiColor(ImVec2(0, 0), display, IM_COL32_WHITE, IM_COL32_WHITE, IM_COL32(138, 170, 228, 255), IM_COL32(138, 170, 228, 255));
    // Faint static N behind the grid (top right in the concept); the live one spins in the corner.
    draw_n_logo(draw, at(1615, 255), 600.0f * scale_, kLogoFrontYaw, kLogoFrontPitch, IM_COL32_WHITE, 0.93f);

    const float reveal = t;
    Action action = draw_sidebar(reveal, busy);
    const Action games = draw_games(reveal, busy);
    if (action == Action::None) action = games;

    const float corner = phase(t, kSlideEnd, kSlideEnd + 0.6f);
    if (corner > 0.0f) {
        const float spin = SDL_GetTicks() / 1000.0f * 0.9f;
        draw_n_logo(draw, at(1822, 1000), 150.0f * scale_, kLogoFrontYaw + spin, kLogoFrontPitch, IM_COL32_WHITE,
                    1.0f - corner);
    }
    std::string line = status;
    if (library_.scanning()) line = line.empty() ? "Scanning ROM folders..." : line + "  -  Scanning ROM folders...";
    if (!line.empty()) {
        draw->AddText(font_, 26.0f * scale_, at(456, 1036), rgba(40, 52, 80, phase(t, kSlideEnd, kIntroEnd)),
                      line.c_str());
    }
    if (page_ != Page::Games && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        page_ = Page::Games;
        focus_pending_ = true;
    }
    return action;
}

Action Shell::draw_sidebar(float t, bool busy) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (sidebar_.texture) draw->AddImage(texture_id(sidebar_.texture), at(0, 0), at(303, kCanvasH));
    else draw->AddRectFilledMultiColor(at(0, 0), at(303, kCanvasH), IM_COL32(255, 140, 60, 255), IM_COL32(255, 140, 60, 255), IM_COL32(240, 60, 80, 255), IM_COL32(240, 60, 80, 255));
    if (t >= kSlideEnd) {  // before that the boot animation draws the moving logo
        if (mascot_.texture) draw->AddImage(texture_id(mascot_.texture), at(kMascotSide.x, kMascotSide.y), at(kMascotSide.x + kMascotSide.w, kMascotSide.y + kMascotSide.h));
        if (wordmark_.texture) draw->AddImage(texture_id(wordmark_.texture), at(kWordmarkSide.x, kWordmarkSide.y), at(kWordmarkSide.x + kWordmarkSide.w, kWordmarkSide.y + kWordmarkSide.h));
    }
    draw->AddText(font_, 22.0f * scale_, at(18, 1046), rgba(255, 255, 255, phase(t, kSlideEnd, kIntroEnd)),
                  options_.version.c_str());

    Action action = Action::None;
    for (int i = 0; i < kMenuCount; ++i) {
        const MenuItem& item = kMenu[i];
        const float alpha = phase(t, kSlideEnd + i * 0.06f, kSlideEnd + 0.3f + i * 0.06f) * (item.enabled ? 1.0f : 0.45f);
        const float top = 442.0f + i * 66.0f;
        ImGui::SetCursorScreenPos(at(22, top));
        ImGui::PushID(i);
        ImGui::BeginDisabled(!item.enabled);
        const bool pressed = ImGui::InvisibleButton("##menu", ImVec2(270 * scale_, 58 * scale_));
        ImGui::EndDisabled();
        if (focus_pending_ && t >= kIntroEnd && i == 0 && (page_ != Page::Games || games_.empty())) {
            focus_last_item();
            focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        ImGui::PopID();
        if (focused && item.enabled) {
            draw->AddRectFilled(at(22, top), at(292, top + 58), rgba(255, 255, 255, 0.28f * alpha), 10.0f * scale_);
            draw->AddRect(at(22, top), at(292, top + 58), rgba(255, 255, 255, 0.85f * alpha), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const Texture& icon = icons_[i];
        if (icon.texture) {
            const float h = 52.0f, w = h * icon.width / icon.height;
            draw->AddImage(texture_id(icon.texture), at(64 - w * 0.5f, top + 3), at(64 + w * 0.5f, top + 3 + h),
                           ImVec2(0, 0), ImVec2(1, 1), rgba(255, 255, 255, alpha));
        }
        const float shift = focused && item.enabled ? 6.0f : 0.0f;
        draw->AddText(font_, 46.0f * scale_, at(107 + shift, top + 9), rgba(110, 24, 30, 0.8f * alpha), item.label);
        draw->AddText(font_, 46.0f * scale_, at(105 + shift, top + 6), rgba(255, 255, 255, alpha), item.label);
        if (pressed && !busy && item.enabled) {
            if (item.action != Action::None) action = item.action;
            else page_ = static_cast<Page>(item.page);
            if (item.action == Action::AddFolder || item.action == Action::OpenRom) page_ = Page::Games;
        }
    }
    return action;
}

Action Shell::draw_games(float t, bool busy) {
    if (page_ != Page::Games) {
        draw_page();
        return Action::None;
    }
    ImGui::SetCursorScreenPos(at(kGridX, kGridY));
    ImGui::BeginChild("##games", ImVec2(kGridW * scale_, kGridH * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    Action action = Action::None;
    if (games_.empty()) {
        const char* text = library_.scanning()
                               ? "Looking for games..."
                               : "No games yet.\nChoose Browse to add a ROM folder,\nor Open to pick a single ROM.";
        draw->AddText(font_, 40.0f * scale_, ImVec2(origin.x + 40 * scale_, origin.y + 260 * scale_),
                      rgba(40, 52, 80, phase(t, kSlideEnd, kIntroEnd)), text);
    }
    static constexpr int kAccent[4][3] = {{0, 40, 160}, {16, 140, 56}, {232, 32, 24}, {248, 184, 0}};
    for (size_t i = 0; i < games_.size(); ++i) {
        const Game& game = games_[i];
        const int column = static_cast<int>(i % kColumns), row = static_cast<int>(i / kColumns);
        const int order = static_cast<int>(std::min<size_t>(i, 11));
        const float alpha = phase(t, kSlideEnd + 0.2f + order * 0.05f, kSlideEnd + 0.5f + order * 0.05f);
        ImGui::SetCursorPos(ImVec2((kTilePadX + column * kStepX) * scale_, (kTilePadY + row * kStepY) * scale_));
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::InvisibleButton("##tile", ImVec2(kTileW * scale_, kTileH * scale_));
        if (focus_pending_ && t >= kIntroEnd && i == 0) {
            focus_last_item();
            focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        ImGui::PopID();
        ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            const float grow = 10.0f * scale_;
            min = ImVec2(min.x - grow, min.y - grow);
            max = ImVec2(max.x + grow, max.y + grow);
        }
        const float round = 6.0f * scale_;
        draw->AddRectFilled(ImVec2(min.x + 6 * scale_, min.y + 8 * scale_), ImVec2(max.x + 6 * scale_, max.y + 8 * scale_),
                            rgba(0, 0, 0, (focused ? 0.35f : 0.18f) * alpha), round);
        const Texture& art = cover(game.title);
        if (art.texture) {
            draw->AddImageRounded(texture_id(art.texture), min, max, ImVec2(0, 0), ImVec2(1, 1), rgba(255, 255, 255, alpha), round);
        } else {
            const int* c = kAccent[std::hash<std::string>{}(game.title) % 4];
            const bool light = c[0] > 200 && c[1] > 150;
            draw->AddRectFilled(min, max, rgba(c[0], c[1], c[2], alpha), round);
            draw->AddRectFilledMultiColor(ImVec2(min.x, (min.y + max.y) * 0.5f), max, rgba(0, 0, 0, 0), rgba(0, 0, 0, 0),
                                          rgba(0, 0, 0, 0.25f * alpha), rgba(0, 0, 0, 0.25f * alpha));
            if (alpha >= 1.0f) {  // opaque geometry cannot fade with the tile
                draw_n_logo(draw, ImVec2(max.x - 40 * scale_, min.y + 40 * scale_), 52.0f * scale_, kLogoFrontYaw,
                            kLogoFrontPitch);
            }
            draw->AddText(font_, 34.0f * scale_, ImVec2(min.x + 18 * scale_, min.y + 80 * scale_),
                          light ? rgba(40, 30, 0, alpha) : rgba(255, 255, 255, alpha), game.title.c_str(), nullptr,
                          (max.x - min.x) - 36 * scale_);
        }
        if (focused) {  // N64-yellow ring with a dark edge; white vanishes on the white background
            draw->AddRect(ImVec2(min.x - 4 * scale_, min.y - 4 * scale_), ImVec2(max.x + 4 * scale_, max.y + 4 * scale_),
                          rgba(248, 184, 0, alpha), round + 4 * scale_, 0, 7.0f * scale_);
            draw->AddRect(ImVec2(min.x - 8 * scale_, min.y - 8 * scale_), ImVec2(max.x + 8 * scale_, max.y + 8 * scale_),
                          rgba(30, 40, 70, 0.6f * alpha), round + 8 * scale_, 0, 2.0f * scale_);
        } else {
            draw->AddRect(min, max, rgba(0, 0, 0, 0.2f * alpha), round, 0, scale_);
        }
        if (focused && art.texture) {
            draw->AddText(font_, 28.0f * scale_, ImVec2(min.x, max.y + 6 * scale_), rgba(30, 40, 70, alpha), game.title.c_str());
        }
        if (pressed && !busy) {
            launch_path_ = game.path;
            action = Action::Launch;
        }
    }
    if (!games_.empty()) {  // bottom padding so the last row can scroll fully into view
        const size_t rows = (games_.size() + kColumns - 1) / kColumns;
        ImGui::SetCursorPos(ImVec2(0, (kTilePadY + rows * kStepY) * scale_));
        ImGui::Dummy(ImVec2(1, kTilePadY * scale_));
    }
    ImGui::EndChild();
    return action;
}

void Shell::draw_page() {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(255, 255, 255, 0.9f), 18.0f * scale_);
    draw->AddRect(at(456, 180), at(1770, 885), rgba(40, 52, 80, 0.25f), 18.0f * scale_, 0, 2.0f * scale_);
    const char* title = "";
    std::string body;
    switch (page_) {
    case Page::Settings:
        title = "Settings";
        body = "Coming soon: upscaling, CRT filter, widescreen, overclock and Expansion Pak.";
        break;
    case Page::Input:
        title = "Input";
        body = "Coming soon. Player 1 uses the first Xbox controller automatically.";
        break;
    case Page::Cheats:
        title = "Cheats";
        body = "Coming soon.";
        break;
    case Page::About:
        title = "About";
        body = "Gopher64 for Xbox " + options_.version +
               "\n\nThe gopher64 Nintendo 64 emulator (github.com/gopher64/gopher64),\nported to Xbox Series in Dev Mode.";
        break;
    case Page::Games:
        break;
    }
    draw->AddText(font_, 64.0f * scale_, at(500, 215), rgba(40, 52, 80, 1.0f), title);
    draw->AddText(font_, 34.0f * scale_, at(500, 320), rgba(40, 52, 80, 1.0f), body.c_str(), nullptr, 1220.0f * scale_);
    draw->AddText(font_, 30.0f * scale_, at(500, 830), rgba(40, 52, 80, 0.7f), "B: back");
}

}  // namespace g64shell
