// Port-owned (P5 shell). See shell.h.
#include "shell.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cfloat>
#include <fstream>
#include <functional>

#include <imgui_internal.h>  // SetFocusID: SetKeyboardFocusHere would also activate the item

#include "logo3d.h"

// Port-owned Rust C ABI (src/ui/uwp/entry.rs).
extern "C" bool gopher64_uwp_config_get_int(const char* pointer, int64_t* out);
extern "C" bool gopher64_uwp_config_set_int(const char* pointer, int64_t value);
extern "C" const char* gopher64_uwp_last_error();
extern "C" void gopher64_uwp_string_free(char* ptr);
extern "C" char* gopher64_uwp_rom_crc(const char* path);
extern "C" char* gopher64_uwp_cheats_for_crc(const char* crc);
extern "C" bool gopher64_uwp_cheat_set(const char* crc, const char* name, const char* option, bool enabled);
extern "C" bool gopher64_uwp_cheats_clear(const char* crc);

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
    bool add_mode;  // Browser page: add a folder to the library (Browse) or open one ROM (Open)
};
// Order and icons from docs/assets/concept-design.png.
constexpr MenuItem kMenu[] = {
    {"Browse", "browse", Action::None, 1, true, true},
    {"Open", "open", Action::None, 1, true, false},
    {"Settings", "settings", Action::None, 2, true, false},
    {"Input", "input", Action::None, 3, true, false},
    {"Cheats", "cheats", Action::None, 4, true, false},
    {"Netplay", "netplay", Action::None, 0, false, false},  // shown disabled: netplay is a stub on UWP
    {"About", "about", Action::None, 5, true, false},
    {"Quit", "quit", Action::Quit, 0, true, false},
};
constexpr int kMenuCount = static_cast<int>(sizeof(kMenu) / sizeof(kMenu[0]));

// Grid geometry of the concept, canvas pixels: 2.5 visible rows (2 full + 0.5 peeking under a
// bottom fade into the background) above the Game Details card, with unclipped focus ring margins.
constexpr float kGridX = 432, kGridY = 68, kGridW = 1372, kGridH = 597, kGridFadeH = 109;
constexpr float kTileW = 300, kTileH = 207, kStepX = 335, kStepY = 236, kTilePadX = 24, kTilePadY = 22;
constexpr int kColumns = 4;
// InvisibleButton opts out of gamepad/keyboard navigation unless asked (ImGui 1.92+).
constexpr ImGuiButtonFlags kNav = ImGuiButtonFlags_EnableNav;

enum class PadBtn { A, B, X, Y, DPad, LeftRight };

struct ButtonHint {
    PadBtn button;
    const char* label;
};

// Procedural Xbox controller button glyphs (mirrors Ymir's glossy disc/d-pad legend style).
float draw_pad_btn(ImDrawList* draw, ImFont* font, ImVec2 pos, float h, PadBtn btn, float alpha) {
    const ImU32 dark_rim = IM_COL32(28, 34, 52, static_cast<int>(240 * alpha));
    const ImU32 shine = IM_COL32(255, 255, 255, static_cast<int>(95 * alpha));
    const ImU32 white = IM_COL32(255, 255, 255, static_cast<int>(255 * alpha));
    const ImU32 dark_ink = IM_COL32(40, 30, 0, static_cast<int>(255 * alpha));

    if (btn == PadBtn::DPad || btn == PadBtn::LeftRight) {
        const float w = h;
        const ImVec2 c(pos.x + w * 0.5f, pos.y + h * 0.5f);
        const float arm = h * 0.44f;
        const float thick = h * 0.17f;
        const ImU32 body = IM_COL32(55, 64, 86, static_cast<int>(255 * alpha));
        const ImU32 hi = IM_COL32(248, 184, 0, static_cast<int>(255 * alpha));
        draw->AddRectFilled(ImVec2(c.x - arm, c.y - thick), ImVec2(c.x + arm, c.y + thick),
                            btn == PadBtn::LeftRight ? hi : body, thick * 0.45f);
        draw->AddRectFilled(ImVec2(c.x - thick, c.y - arm), ImVec2(c.x + thick, c.y + arm), body, thick * 0.45f);
        draw->AddRect(ImVec2(c.x - arm, c.y - thick), ImVec2(c.x + arm, c.y + thick), dark_rim, thick * 0.45f, 0, 1.5f);
        draw->AddRect(ImVec2(c.x - thick, c.y - arm), ImVec2(c.x + thick, c.y + arm), dark_rim, thick * 0.45f, 0, 1.5f);
        draw->AddCircleFilled(c, thick * 0.55f, IM_COL32(34, 40, 56, static_cast<int>(255 * alpha)));
        return w;
    }

    const float r = h * 0.48f;
    const ImVec2 c(pos.x + r, pos.y + h * 0.5f);
    ImU32 fill = IM_COL32(60, 178, 72, static_cast<int>(255 * alpha));
    ImU32 text_col = white;
    const char* letter = "A";
    switch (btn) {
    case PadBtn::A: fill = IM_COL32(52, 168, 64, static_cast<int>(255 * alpha)); letter = "A"; break;
    case PadBtn::B: fill = IM_COL32(220, 48, 42, static_cast<int>(255 * alpha)); letter = "B"; break;
    case PadBtn::X: fill = IM_COL32(38, 118, 224, static_cast<int>(255 * alpha)); letter = "X"; break;
    case PadBtn::Y: fill = IM_COL32(246, 190, 18, static_cast<int>(255 * alpha)); letter = "Y"; text_col = dark_ink; break;
    default: break;
    }
    draw->AddCircleFilled(ImVec2(c.x, c.y + 1.5f), r, IM_COL32(0, 0, 0, static_cast<int>(60 * alpha)));
    draw->AddCircleFilled(c, r, fill);
    draw->AddCircleFilled(ImVec2(c.x, c.y - r * 0.28f), r * 0.62f, shine);
    draw->AddCircle(c, r, dark_rim, 0, 1.6f);
    const float fsz = h * 0.68f;
    const ImVec2 tsz = font->CalcTextSizeA(fsz, FLT_MAX, 0.0f, letter);
    draw->AddText(font, fsz, ImVec2(c.x - tsz.x * 0.5f, c.y - tsz.y * 0.52f), text_col, letter);
    return r * 2.0f;
}

void draw_hint_bar(ImDrawList* draw, ImFont* font, ImVec2 pos, float scale, float alpha,
                   std::initializer_list<ButtonHint> hints) {
    float x = pos.x;
    const float btn_h = 28.0f * scale;
    const float fsz = 25.0f * scale;
    const ImU32 text_col = IM_COL32(40, 52, 80, static_cast<int>(215 * alpha));
    for (const ButtonHint& h : hints) {
        const float bw = draw_pad_btn(draw, font, ImVec2(x, pos.y), btn_h, h.button, alpha);
        x += bw + 8.0f * scale;
        const ImVec2 tsz = font->CalcTextSizeA(fsz, FLT_MAX, 0.0f, h.label);
        draw->AddText(font, fsz, ImVec2(x, pos.y + (btn_h - tsz.y) * 0.5f), text_col, h.label);
        x += tsz.x + 26.0f * scale;
    }
}

void draw_cover_art(ImDrawList* draw, SDL_Texture* tex, float tw, float th, ImVec2 min, ImVec2 max, float round,
                    ImU32 tint) {
    const float bw = max.x - min.x;
    const float bh = max.y - min.y;
    if (tw <= 0.0f || th <= 0.0f || bw <= 0.0f || bh <= 0.0f) {
        draw->AddImageRounded(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(tex)), min, max, ImVec2(0, 0),
                              ImVec2(1, 1), tint, round);
        return;
    }
    const float src_aspect = tw / th;
    const float dst_aspect = bw / bh;
    // If aspect ratio is close (standard landscape N64 boxart), fill edge-to-edge cleanly.
    if (src_aspect >= dst_aspect * 0.85f && src_aspect <= dst_aspect * 1.18f) {
        draw->AddImageRounded(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(tex)), min, max, ImVec2(0, 0),
                              ImVec2(1, 1), tint, round);
        return;
    }
    // Portrait / unusual boxart: letterbox inside a dark rounded frame so it never stretches.
    const int alpha = static_cast<int>((tint >> 24) & 0xFF);
    draw->AddRectFilled(min, max, IM_COL32(22, 28, 44, alpha), round);
    const float k = std::min(bw / tw, bh / th);
    const float w = tw * k, h = th * k;
    const ImVec2 p0(min.x + (bw - w) * 0.5f, min.y + (bh - h) * 0.5f);
    const ImVec2 p1(p0.x + w, p0.y + h);
    draw->AddImageRounded(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(tex)), p0, p1, ImVec2(0, 0),
                          ImVec2(1, 1), tint, round * 0.6f);
}

std::string format_players(int players) {
    if (players <= 0) return "Not set";
    if (players == 1) return "1 Player";
    return "1-" + std::to_string(players) + " Players";
}

std::string format_rating(int rating) {
    if (rating <= 0) return "Not rated";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f / 5.0", rating * 0.5f);
    return buf;
}

SDL_Surface* load_surface_wic(const std::filesystem::path& path) {
    static IWICImagingFactory* factory = [] {
        IWICImagingFactory* f = nullptr;
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    if (!factory) return nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapSource* rgba = nullptr;
    SDL_Surface* surface = nullptr;
    if (SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                     WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) &&
        SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, frame, &rgba))) {
        UINT w = 0, h = 0;
        rgba->GetSize(&w, &h);
        if (w > 0 && h > 0 && w <= 4096 && h <= 4096) {
            surface = SDL_CreateSurface(static_cast<int>(w), static_cast<int>(h), SDL_PIXELFORMAT_RGBA32);
            if (surface) {
                const HRESULT hr = rgba->CopyPixels(nullptr, static_cast<UINT>(surface->pitch),
                                                    static_cast<UINT>(surface->pitch * h),
                                                    static_cast<BYTE*>(surface->pixels));
                if (FAILED(hr)) {
                    SDL_DestroySurface(surface);
                    surface = nullptr;
                }
            }
        }
    }
    if (rgba) rgba->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    return surface;
}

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
// The cursor is made visible too: while hidden, ImGui spends the first d-pad press only revealing it.
void focus_last_item() {
    ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
    ImGui::SetNavCursorVisible(true);
}
ImTextureID texture_id(SDL_Texture* texture) { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(texture)); }

bool skip_pressed() {
    return ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
           ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
           ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

}  // namespace

Shell::Shell(SDL_Renderer* renderer, ShellOptions options)
    : renderer_(renderer),
      options_(std::move(options)),
      library_(options_.local_root),
      metadata_(options_.local_root, options_.enable_network),
      start_ticks_(SDL_GetTicks()) {
    const auto& root = options_.assets_root;
    background_ = load(root / L"background.png");
    sidebar_ = load(root / L"sidebar.png");
    mascot_ = load(root / L"gopher-mascot.png");
    wordmark_ = load(root / L"gopher-text.png");
    for (const MenuItem& item : kMenu) icons_.push_back(load(root / L"icons" / (widen(item.icon) + L".png")));
    for (const char* name : {"folder", "folder-games", "home", "drive", "rom", "archive", "computer", "go-up"})
        tela_[name] = load(root / L"browser" / (widen(name) + L".png"));

    auto load_font = [](const std::filesystem::path& path, float size_px) -> ImFont* {
        size_t size = 0;
        if (void* data = SDL_LoadFile(narrow(path.wstring()).c_str(), &size)) {
            void* owned = IM_ALLOC(size);  // the atlas frees it
            std::memcpy(owned, data, size);
            SDL_free(data);
            ImFontConfig config;
            config.FontDataOwnedByAtlas = true;
            return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(owned, static_cast<int>(size), size_px, &config);
        }
        return nullptr;
    };
    font_ = load_font(root / L"fonts" / L"ChiKareGo2.ttf", 32.0f);
    if (!font_) font_ = ImGui::GetIO().Fonts->AddFontDefault();
    ui_font_ = load_font(root / L"fonts" / L"contm.ttf", 36.0f);
    if (!ui_font_) ui_font_ = font_;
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
    for (auto& entry : tela_) destroy(entry.second);
    for (auto& icon : icons_) destroy(icon);
    for (auto& entry : covers_) destroy(entry.second);
}

Shell::Texture Shell::load(const std::filesystem::path& path) {
    Texture result;
    SDL_Surface* surface = SDL_LoadPNG(narrow(path.wstring()).c_str());
    if (!surface) surface = load_surface_wic(path);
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

void Shell::clear_cover_cache() {
    for (auto& entry : covers_) {
        if (entry.second.texture) SDL_DestroyTexture(entry.second.texture);
    }
    covers_.clear();
}

const Shell::Texture& Shell::cover(const Game& game) {
    static const Texture none;
    const std::string key = metadata_key(game);
    auto found = covers_.find(key);
    if (found != covers_.end()) return found->second;
    if (covers_loaded_this_frame_ >= 4) return none;  // spread disk reads over frames
    ++covers_loaded_this_frame_;
    const auto path = metadata_.find_cover_path(game);
    Texture texture = !path.empty() ? load(path) : Texture{};
    if (!texture.texture) metadata_.request_scrape(game);
    return covers_.emplace(key, texture).first->second;
}

void Shell::apply_picked_cover(const std::string& image_path) {
    if (selected_game_ >= games_.size()) return;
    std::string error;
    if (metadata_.set_custom_cover(games_[selected_game_], image_path, error)) {
        clear_cover_cache();
        notice_ = "Custom cover updated for " + games_[selected_game_].title + ".";
    } else {
        notice_ = error;
    }
    page_ = Page::GameDetails;
    page_focus_pending_ = true;
}

void Shell::show_toast(const std::string& text, ToastKind kind) {
    if (text.empty()) return;
    const uint64_t now = SDL_GetTicks();
    if (!toasts_.empty() && toasts_.back().text == text) {
        toasts_.back().created_ms = now;
        toasts_.back().kind = kind;
        return;
    }
    toasts_.push_back({text, kind, now});
    if (toasts_.size() > 4) toasts_.erase(toasts_.begin());
}

void Shell::draw_toasts() {
    if (toasts_.empty()) return;
    const uint64_t now = SDL_GetTicks();
    constexpr float kFadeIn = 0.18f;
    constexpr float kHold = 3.0f;
    constexpr float kFadeOut = 0.8f;
    constexpr float kTotal = kFadeIn + kHold + kFadeOut;

    toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(),
                                 [&](const Toast& t) { return (now - t.created_ms) / 1000.0f >= kTotal; }),
                  toasts_.end());
    if (toasts_.empty()) return;

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    float y = 28.0f;
    for (const Toast& t : toasts_) {
        const float age = (now - t.created_ms) / 1000.0f;
        float alpha = 1.0f;
        if (age < kFadeIn) alpha = ease_out(age / kFadeIn);
        else if (age > kFadeIn + kHold) alpha = 1.0f - clamp01((age - (kFadeIn + kHold)) / kFadeOut);
        if (alpha <= 0.01f) continue;

        int r = 0, g = 55, b = 165;
        if (t.kind == ToastKind::Success) { r = 16; g = 148; b = 58; }
        else if (t.kind == ToastKind::Warning) { r = 216; g = 152; b = 0; }
        else if (t.kind == ToastKind::Error) { r = 224; g = 38; b = 32; }

        const float fsz = 26.0f * scale_;
        const float max_text_w = 560.0f * scale_;
        const ImVec2 tsz = font_->CalcTextSizeA(fsz, max_text_w, max_text_w, t.text.c_str());
        const float pad_x = 22.0f * scale_;
        const float pad_y = 14.0f * scale_;
        const float box_w = std::min(620.0f * scale_, tsz.x + pad_x * 2.0f + 10.0f * scale_);
        const float box_h = tsz.y + pad_y * 2.0f;
        const float slide_x = (1.0f - alpha) * 24.0f * scale_;

        const ImVec2 p1(at(1884.0f, 0.0f).x + slide_x, at(0.0f, y).y + box_h);
        const ImVec2 p0(p1.x - box_w, at(0.0f, y).y);
        const float round = 12.0f * scale_;

        draw->AddRectFilled(ImVec2(p0.x + 3 * scale_, p0.y + 5 * scale_), ImVec2(p1.x + 3 * scale_, p1.y + 5 * scale_),
                            rgba(0, 0, 0, 0.25f * alpha), round);
        draw->AddRectFilled(p0, p1, rgba(22, 28, 44, 0.94f * alpha), round);
        draw->AddRectFilled(p0, ImVec2(p0.x + 7.0f * scale_, p1.y), rgba(r, g, b, alpha), round,
                            ImDrawFlags_RoundCornersLeft);
        draw->AddRect(p0, p1, rgba(255, 255, 255, 0.14f * alpha), round, 0, 1.5f * scale_);
        draw->AddText(font_, fsz, ImVec2(p0.x + 18.0f * scale_, p0.y + pad_y), rgba(255, 255, 255, alpha),
                      t.text.c_str(), nullptr, max_text_w);
        y += box_h / scale_ + 12.0f;
    }
}

Action Shell::frame(const std::string& status, bool busy) {
    const ImGuiIO& io = ImGui::GetIO();
    scale_ = std::min(io.DisplaySize.x / kCanvasW, io.DisplaySize.y / kCanvasH);
    origin_ = ImVec2((io.DisplaySize.x - kCanvasW * scale_) * 0.5f, (io.DisplaySize.y - kCanvasH * scale_) * 0.5f);
    covers_loaded_this_frame_ = 0;
    const uint64_t new_gen = library_.snapshot(games_generation_, games_);
    if (new_gen != games_generation_) {
        games_generation_ = new_gen;
        if (selected_game_ >= games_.size()) {
            selected_game_ = 0;
            nav_focused_game_ = ~0ull;
            grid_top_row_ = 0;
            grid_scroll_y_ = 0.0f;
        }
        // Autofetch covers & metadata ASAP in visual order (reverse-push onto LIFO stack).
        for (size_t i = games_.size(); i > 0; --i) {
            metadata_.request_scrape(games_[i - 1]);
        }
    }
    const uint64_t meta_gen = metadata_.generation();
    if (meta_gen != metadata_generation_) {
        metadata_generation_ = meta_gen;
        for (const std::string& key : metadata_.take_updated_cover_keys()) {
            auto it = covers_.find(key);
            if (it != covers_.end()) {
                if (it->second.texture) SDL_DestroyTexture(it->second.texture);
                covers_.erase(it);
            }
        }
    }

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
    if (t >= kIntroEnd) {
        auto classify = [](const std::string& msg) {
            if (msg.find("Cannot") != std::string::npos || msg.find("failed") != std::string::npos ||
                msg.find("error") != std::string::npos || msg.find("Error") != std::string::npos)
                return ToastKind::Error;
            if (msg.find("Added") != std::string::npos || msg.find("saved") != std::string::npos ||
                msg.find("updated") != std::string::npos || msg.find("Cleared") != std::string::npos)
                return ToastKind::Success;
            return ToastKind::Info;
        };
        if (!status.empty() && status != last_status_toast_) {
            last_status_toast_ = status;
            show_toast(status, classify(status));
        }
        if (!notice_.empty() && notice_ != last_notice_toast_) {
            last_notice_toast_ = notice_;
            show_toast(notice_, classify(notice_));
        }
        draw_toasts();
    }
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
        draw_n_logo(draw, at(1834, 982), 150.0f * scale_, kLogoFrontYaw + spin, kLogoFrontPitch, IM_COL32_WHITE,
                    1.0f - corner);
    }
    std::string line = status.empty() ? notice_ : status;
    if (library_.scanning()) line = line.empty() ? "Scanning ROM folders..." : line + "  -  Scanning ROM folders...";
    else if (const size_t rem = metadata_.pending_count(); rem > 0) {
        const std::string msg = "Downloading covers & metadata (" + std::to_string(rem) + " remaining)...";
        line = line.empty() ? msg : line + "  -  " + msg;
    }
    if (!line.empty()) {
        draw->AddText(font_, 26.0f * scale_, at(456, 1036), rgba(40, 52, 80, phase(t, kSlideEnd, kIntroEnd)),
                      line.c_str());
    }
    // Browser and GameDetails handle B themselves.
    if (page_ != Page::Games && page_ != Page::Browser && page_ != Page::GameDetails &&
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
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
    bool moved_this_frame = false;
    for (int i = 0; i < kMenuCount; ++i) {
        const MenuItem& item = kMenu[i];
        const float alpha = phase(t, kSlideEnd + i * 0.06f, kSlideEnd + 0.3f + i * 0.06f) * (item.enabled ? 1.0f : 0.45f);
        const float top = 442.0f + i * 66.0f;
        ImGui::SetCursorScreenPos(at(22, top));
        ImGui::PushID(i);
        ImGui::BeginDisabled(!item.enabled);
        const bool pressed = ImGui::InvisibleButton("##menu", ImVec2(270 * scale_, 58 * scale_), kNav);
        ImGui::EndDisabled();
        if (focus_pending_ && t >= kIntroEnd && i == 0 && (page_ != Page::Games || games_.empty())) {
            focus_last_item();
            focus_pending_ = false;
        }
        if (menu_focus_pending_ && i == menu_focus_) {
            focus_last_item();
            menu_focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        if (!moved_this_frame && ImGui::IsItemFocused() && item.enabled) {
            menu_focus_ = i;
            const ImGuiID id = ImGui::GetItemID();
            for (ImGuiKey key : {ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp, ImGuiKey_UpArrow,
                                 ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow,
                                 ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow})
                ImGui::SetKeyOwner(key, id);
            const bool up = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, ImGuiInputFlags_Repeat, id) ||
                            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, ImGuiInputFlags_Repeat, id) ||
                            ImGui::IsKeyPressed(ImGuiKey_UpArrow, ImGuiInputFlags_Repeat, id);
            const bool down = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, ImGuiInputFlags_Repeat, id) ||
                              ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, ImGuiInputFlags_Repeat, id) ||
                              ImGui::IsKeyPressed(ImGuiKey_DownArrow, ImGuiInputFlags_Repeat, id);
            const bool right = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false, id) ||
                               ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, false, id) ||
                               ImGui::IsKeyPressed(ImGuiKey_RightArrow, false, id);
            if (up) {
                for (int next = i - 1; next >= 0; --next) {
                    if (kMenu[next].enabled) { menu_focus_ = next; menu_focus_pending_ = true; moved_this_frame = true; break; }
                }
            } else if (down) {
                for (int next = i + 1; next < kMenuCount; ++next) {
                    if (kMenu[next].enabled) { menu_focus_ = next; menu_focus_pending_ = true; moved_this_frame = true; break; }
                }
            } else if (right) {
                if (page_ == Page::Games && !games_.empty()) { game_focus_pending_ = true; moved_this_frame = true; }
                else if (page_ != Page::Games) { page_focus_pending_ = true; moved_this_frame = true; }
            }
        }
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
        draw->AddText(ui_font_, 42.0f * scale_, at(107 + shift, top + 9), rgba(110, 24, 30, 0.8f * alpha), item.label);
        draw->AddText(ui_font_, 42.0f * scale_, at(105 + shift, top + 6), rgba(255, 255, 255, alpha), item.label);
        if (pressed && !busy && item.enabled) {
            settings_.clear();  // re-read config.json on every page visit
            editing_description_ = false;
            if (item.action != Action::None) action = item.action;
            else if (static_cast<Page>(item.page) == Page::Browser)
                open_browser(item.add_mode ? BrowserMode::AddFolder : BrowserMode::OpenRom);
            else if (static_cast<Page>(item.page) == Page::Cheats)
                open_cheats();
            else {
                page_ = static_cast<Page>(item.page);
                page_focus_pending_ = true;
            }
        }
    }
    return action;
}

Action Shell::draw_games(float t, bool busy) {
    if (page_ == Page::Browser) return draw_browser(busy);
    if (page_ == Page::GameDetails) return draw_game_details(busy);
    if (page_ != Page::Games) {
        draw_page();
        return Action::None;
    }
    const int total_rows = games_.empty() ? 0 : static_cast<int>((games_.size() + kColumns - 1) / kColumns);
    const int max_top_row = std::max(0, total_rows - 2);
    grid_top_row_ = std::clamp(grid_top_row_, 0, max_top_row);
    const float target_scroll = static_cast<float>(grid_top_row_) * kStepY;
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
    if (dt <= 0.0f || std::fabs(target_scroll - grid_scroll_y_) < 0.5f) {
        grid_scroll_y_ = target_scroll;
    } else {
        grid_scroll_y_ += (target_scroll - grid_scroll_y_) * (1.0f - std::exp(-20.0f * dt));
    }

    ImGui::SetCursorScreenPos(at(kGridX, kGridY));
    ImGui::SetNextWindowScroll(ImVec2(0.0f, grid_scroll_y_ * scale_));
    ImGui::BeginChild("##games", ImVec2(kGridW * scale_, kGridH * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    if (!busy && max_top_row > 0 && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel > 0.0f) grid_top_row_ = std::max(0, grid_top_row_ - 1);
        else if (wheel < 0.0f) grid_top_row_ = std::min(max_top_row, grid_top_row_ + 1);
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    Action action = Action::None;
    if (games_.empty()) {
        const char* text = library_.scanning()
                               ? "Looking for games..."
                               : "No games yet.\nChoose Browse to add a ROM folder,\nor Open to pick a single ROM.";
        draw->AddText(font_, 40.0f * scale_, ImVec2(origin.x + 40 * scale_, origin.y + 180 * scale_),
                      rgba(40, 52, 80, phase(t, kSlideEnd, kIntroEnd)), text);
    }
    static constexpr int kAccent[4][3] = {{0, 40, 160}, {16, 140, 56}, {232, 32, 24}, {248, 184, 0}};
    bool any_tile_focused = false;
    bool grid_moved_this_frame = false;
    for (size_t i = 0; i < games_.size(); ++i) {
        const Game& game = games_[i];
        const int column = static_cast<int>(i % kColumns), row = static_cast<int>(i / kColumns);
        const int order = static_cast<int>(std::min<size_t>(i, 11));
        const float alpha = phase(t, kSlideEnd + 0.2f + order * 0.05f, kSlideEnd + 0.5f + order * 0.05f);
        ImGui::SetCursorPos(ImVec2((kTilePadX + column * kStepX) * scale_, (kTilePadY + row * kStepY) * scale_));
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::InvisibleButton("##tile", ImVec2(kTileW * scale_, kTileH * scale_), kNav);
        if (!grid_moved_this_frame && ImGui::IsItemFocused()) {
            // Deterministic 2D grid navigation: prevents ImGui's quadrant heuristic from jumping
            // unexpectedly between scrolled rows and the sidebar.
            const ImGuiID id = ImGui::GetItemID();
            for (ImGuiKey key : {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow,
                                 ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow,
                                 ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp, ImGuiKey_UpArrow,
                                 ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow})
                ImGui::SetKeyOwner(key, id);
            const bool go_left = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                                 ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                                 ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id);
            const bool go_right = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                                  ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                                  ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id);
            const bool go_up = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, ImGuiInputFlags_Repeat, id) ||
                               ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, ImGuiInputFlags_Repeat, id) ||
                               ImGui::IsKeyPressed(ImGuiKey_UpArrow, ImGuiInputFlags_Repeat, id);
            const bool go_down = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, ImGuiInputFlags_Repeat, id) ||
                                 ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, ImGuiInputFlags_Repeat, id) ||
                                 ImGui::IsKeyPressed(ImGuiKey_DownArrow, ImGuiInputFlags_Repeat, id);
            if (go_left) {
                if (column == 0) menu_focus_pending_ = true;
                else { selected_game_ = i - 1; game_focus_pending_ = true; }
                grid_moved_this_frame = true;
            } else if (go_right && column + 1 < kColumns && i + 1 < games_.size()) {
                selected_game_ = i + 1;
                game_focus_pending_ = true;
                grid_moved_this_frame = true;
            } else if (go_up && i >= static_cast<size_t>(kColumns)) {
                selected_game_ = i - kColumns;
                game_focus_pending_ = true;
                grid_moved_this_frame = true;
            } else if (go_down && i + kColumns < games_.size()) {
                selected_game_ = i + kColumns;
                game_focus_pending_ = true;
                grid_moved_this_frame = true;
            } else if (go_down && row + 1 < total_rows) {
                selected_game_ = games_.size() - 1;
                game_focus_pending_ = true;
                grid_moved_this_frame = true;
            }
        }
        if (focus_pending_ && t >= kIntroEnd && i == 0) {
            focus_last_item();
            nav_focused_game_ = ~0ull;
            focus_pending_ = false;
        }
        if (game_focus_pending_ && t >= kIntroEnd && i == selected_game_) {
            focus_last_item();
            nav_focused_game_ = ~0ull;
            game_focus_pending_ = false;
        }
        const bool nav_focused = ImGui::IsItemFocused();
        const bool focused = nav_focused || ImGui::IsItemHovered();
        if (nav_focused && i != nav_focused_game_) {
            nav_focused_game_ = i;
            if (row < grid_top_row_) grid_top_row_ = row;
            else if (row > grid_top_row_ + 1) grid_top_row_ = std::min(max_top_row, row - 1);
        }
        if (focused) {
            selected_game_ = i;
            any_tile_focused = true;
            metadata_.request_scrape(game);
        }
        ImGui::PopID();
        ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        const float round = 8.0f * scale_;
        if (focused) {
            const float grow = 8.0f * scale_;
            min = ImVec2(min.x - grow, min.y - grow);
            max = ImVec2(max.x + grow, max.y + grow);
            // Concentric back-to-front layers keep 100% of [min, max] uncropped at every corner:
            // soft drop shadow -> dark navy contrast rim -> solid N64-yellow frame -> dark inner backing.
            draw->AddRectFilled(ImVec2(min.x - 6 * scale_, min.y - 2 * scale_),
                                ImVec2(max.x + 6 * scale_, max.y + 10 * scale_), rgba(18, 28, 52, 0.22f * alpha),
                                round + 8 * scale_);
            draw->AddRectFilled(ImVec2(min.x - 8 * scale_, min.y - 8 * scale_),
                                ImVec2(max.x + 8 * scale_, max.y + 8 * scale_), rgba(30, 40, 70, 0.88f * alpha),
                                round + 8 * scale_);
            draw->AddRectFilled(ImVec2(min.x - 6 * scale_, min.y - 6 * scale_),
                                ImVec2(max.x + 6 * scale_, max.y + 6 * scale_), rgba(248, 184, 0, alpha),
                                round + 6 * scale_);
            draw->AddRectFilled(ImVec2(min.x - scale_, min.y - scale_), ImVec2(max.x + scale_, max.y + scale_),
                                rgba(22, 28, 44, alpha), round + scale_);
        } else {
            draw->AddRectFilled(ImVec2(min.x + 4 * scale_, min.y + 6 * scale_),
                                ImVec2(max.x + 4 * scale_, max.y + 6 * scale_), rgba(18, 28, 52, 0.16f * alpha), round);
            draw->AddRectFilled(ImVec2(min.x - scale_, min.y - scale_), ImVec2(max.x + scale_, max.y + scale_),
                                rgba(30, 40, 70, 0.22f * alpha), round + scale_);
        }
        const Texture& art = cover(game);
        if (art.texture) {
            draw_cover_art(draw, art.texture, art.width, art.height, min, max, round, rgba(255, 255, 255, alpha));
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
            draw->AddText(ui_font_, 30.0f * scale_, ImVec2(min.x + 18 * scale_, min.y + 80 * scale_),
                          light ? rgba(40, 30, 0, alpha) : rgba(255, 255, 255, alpha), game.title.c_str(), nullptr,
                          (max.x - min.x) - 36 * scale_);
        }
        if (pressed && !busy) {
            launch_path_ = game.path;
            action = Action::Launch;
        }
    }
    if (!games_.empty()) {  // ensure ScrollMax.y covers max_top_row * kStepY even when the last row is partial
        ImGui::SetCursorPos(ImVec2(0, (max_top_row * kStepY + kGridH - 1.0f) * scale_));
        ImGui::Dummy(ImVec2(1, scale_));
    }

    // Smoothstep fade over the peeking 0.5 row (drawn in the child draw list so it layers over the tiles).
    const float max_scroll = static_cast<float>(max_top_row) * kStepY;
    const float fade_strength =
        clamp01((max_scroll - grid_scroll_y_) / (kStepY * 0.6f)) * phase(t, kSlideEnd + 0.2f, kIntroEnd);
    if (fade_strength > 0.001f) {
        const float fade_y0 = kGridY + kGridH - kGridFadeH;
        const float fade_y1 = kGridY + kGridH;
        auto bg_col = [&](float y_canvas, float a) -> ImU32 {
            if (background_.texture) return rgba(255, 255, 255, a);
            const float v = clamp01(y_canvas / kCanvasH);
            return rgba(static_cast<int>(255.0f + (138.0f - 255.0f) * v + 0.5f),
                        static_cast<int>(255.0f + (170.0f - 255.0f) * v + 0.5f),
                        static_cast<int>(255.0f + (228.0f - 255.0f) * v + 0.5f), a);
        };
        constexpr int kFadeBands = 8;
        const float ramp_h = kGridFadeH - 4.0f;
        for (int b = 0; b < kFadeBands; ++b) {
            const float y0 = fade_y0 + (fade_y1 - fade_y0) * (static_cast<float>(b) / kFadeBands);
            const float y1 = fade_y0 + (fade_y1 - fade_y0) * (static_cast<float>(b + 1) / kFadeBands);
            const float u0 = clamp01((y0 - fade_y0) / ramp_h);
            const float u1 = clamp01((y1 - fade_y0) / ramp_h);
            const float a0 = (b == 0) ? 0.0f : fade_strength * (u0 * u0 * (3.0f - 2.0f * u0));
            const float a1 = fade_strength * (u1 * u1 * (3.0f - 2.0f * u1));
            const ImU32 c0 = bg_col(y0, a0);
            const ImU32 c1 = bg_col(y1, a1);
            draw->AddRectFilledMultiColor(at(kGridX, y0), at(kGridX + kGridW, y1), c0, c0, c1, c1);
        }
    }
    ImGui::EndChild();

    // Game Details Card below the grid.
    if (!games_.empty() && selected_game_ < games_.size()) {
        const float card_alpha = phase(t, kSlideEnd + 0.35f, kIntroEnd);
        draw_details_card(games_[selected_game_], card_alpha);
        if (!busy && any_tile_focused) {
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) || ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
                open_game_details(selected_game_);
            } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
                metadata_.request_scrape(games_[selected_game_], true);
                notice_ = "Refreshing cover and metadata for " + games_[selected_game_].title + "...";
            }
        }
    }
    return action;
}

void Shell::draw_details_card(const Game& game, float alpha) {
    if (alpha <= 0.0f) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 card_min = at(440, 712);
    const ImVec2 card_max = at(1740, 1016);
    const float round = 16.0f * scale_;
    draw->AddRectFilled(ImVec2(card_min.x + 4 * scale_, card_min.y + 6 * scale_),
                        ImVec2(card_max.x + 4 * scale_, card_max.y + 6 * scale_), rgba(0, 0, 0, 0.14f * alpha), round);
    draw->AddRectFilled(card_min, card_max, rgba(255, 255, 255, 0.93f * alpha), round);
    draw->AddRect(card_min, card_max, rgba(40, 52, 80, 0.25f * alpha), round, 0, 2.0f * scale_);

    // Left cover thumbnail.
    const ImVec2 thumb_min = at(464, 736);
    const ImVec2 thumb_max = at(684, 888);
    const Texture& art = cover(game);
    if (art.texture) {
        draw_cover_art(draw, art.texture, art.width, art.height, thumb_min, thumb_max, 8.0f * scale_,
                       rgba(255, 255, 255, alpha));
        draw->AddRect(thumb_min, thumb_max, rgba(40, 52, 80, 0.25f * alpha), 8.0f * scale_, 0, scale_);
    } else {
        draw->AddRectFilled(thumb_min, thumb_max, rgba(0, 40, 160, 0.85f * alpha), 8.0f * scale_);
        draw->AddText(ui_font_, 22.0f * scale_, at(478, 796), rgba(255, 255, 255, alpha), game.title.c_str(), nullptr,
                      192.0f * scale_);
    }

    const GameMetadata meta = metadata_.get(game);
    const std::string title = !meta.display_title.empty() ? meta.display_title : clean_game_title(game.title);
    const std::string shown_title = title.empty() ? game.title : title;

    // Title (contm UI font)
    draw->AddText(ui_font_, 38.0f * scale_, at(708, 728), rgba(40, 52, 80, alpha), shown_title.c_str(), nullptr,
                  1004.0f * scale_);

    // Metadata pills row: Region/ID, Players, Rating, Scraping status.
    float pill_x = 708.0f;
    const float pill_y = 778.0f;
    auto draw_pill = [&](const std::string& label, int r, int g, int b) {
        const ImVec2 sz = font_->CalcTextSizeA(25.0f * scale_, FLT_MAX, 0.0f, label.c_str());
        const float w_canvas = sz.x / scale_ + 22.0f;
        draw->AddRectFilled(at(pill_x, pill_y), at(pill_x + w_canvas, pill_y + 34.0f), rgba(r, g, b, 0.16f * alpha),
                            8.0f * scale_);
        draw->AddRect(at(pill_x, pill_y), at(pill_x + w_canvas, pill_y + 34.0f), rgba(r, g, b, 0.55f * alpha),
                      8.0f * scale_, 0, 1.5f * scale_);
        draw->AddText(font_, 25.0f * scale_, at(pill_x + 11.0f, pill_y + 4.0f), rgba(r, g, b, alpha), label.c_str());
        pill_x += w_canvas + 12.0f;
    };

    if (!game.region.empty() || !game.cart_id.empty()) {
        std::string tag = game.region;
        if (!game.cart_id.empty()) tag += (tag.empty() ? "" : " - ") + game.cart_id;
        draw_pill(tag, 0, 55, 165);
    }
    draw_pill("Players: " + format_players(meta.players), 16, 120, 48);
    if (meta.rating > 0) draw_pill("Rating: " + format_rating(meta.rating), 196, 128, 0);
    else draw_pill("Rating: Not rated", 90, 100, 120);
    if (metadata_.is_scraping(metadata_key(game))) draw_pill("Fetching...", 232, 80, 24);

    // Description (clipped cleanly above the hint row).
    const std::string desc =
        meta.description.empty()
            ? "No description yet. Press Y to edit players, rating, description, or choose a custom cover."
            : meta.description;
    draw->PushClipRect(at(708, 822), at(1716, 964), true);
    draw->AddText(font_, 26.0f * scale_, at(708, 824),
                  meta.description.empty() ? rgba(40, 52, 80, 0.55f * alpha) : rgba(40, 52, 80, 0.9f * alpha),
                  desc.c_str(), nullptr, 1004.0f * scale_);
    draw->PopClipRect();

    // Footer controls hint with Xbox button glyphs.
    draw_hint_bar(draw, font_, at(464, 974), scale_, alpha,
                  {{PadBtn::A, "Play"}, {PadBtn::Y, "Details & Cover"}, {PadBtn::X, "Refresh Metadata"}});
}

void Shell::open_game_details(size_t game_index) {
    if (game_index >= games_.size()) return;
    selected_game_ = game_index;
    const GameMetadata meta = metadata_.get(games_[selected_game_]);
    std::snprintf(desc_buf_, sizeof(desc_buf_), "%s", meta.description.c_str());
    editing_description_ = false;
    page_ = Page::GameDetails;
    page_focus_pending_ = true;
}

Action Shell::draw_game_details(bool busy) {
    if (selected_game_ >= games_.size()) {
        page_ = Page::Games;
        focus_pending_ = true;
        return Action::None;
    }
    const Game& game = games_[selected_game_];
    GameMetadata meta = metadata_.get(game);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(255, 255, 255, 0.94f), 18.0f * scale_);
    draw->AddRect(at(456, 180), at(1770, 885), rgba(40, 52, 80, 0.25f), 18.0f * scale_, 0, 2.0f * scale_);

    // Header thumbnail + title + ROM info.
    const Texture& art = cover(game);
    const ImVec2 th_min = at(496, 206), th_max = at(676, 330);
    if (art.texture) {
        draw_cover_art(draw, art.texture, art.width, art.height, th_min, th_max, 8.0f * scale_, IM_COL32_WHITE);
        draw->AddRect(th_min, th_max, rgba(40, 52, 80, 0.25f), 8.0f * scale_, 0, scale_);
    } else {
        draw->AddRectFilled(th_min, th_max, rgba(0, 40, 160, 0.85f), 8.0f * scale_);
        draw->AddText(ui_font_, 22.0f * scale_, at(508, 255), IM_COL32_WHITE, "No cover");
    }

    const std::string title = !meta.display_title.empty() ? meta.display_title : clean_game_title(game.title);
    draw->AddText(ui_font_, 44.0f * scale_, at(700, 206), rgba(40, 52, 80, 1.0f),
                  title.empty() ? game.title.c_str() : title.c_str(), nullptr, 1040.0f * scale_);
    std::string sub = game.title;
    if (!game.cart_id.empty()) sub += "  |  ID: " + game.cart_id;
    if (!game.region.empty()) sub += "  |  " + game.region;
    draw->AddText(font_, 24.0f * scale_, at(700, 268), rgba(40, 52, 80, 0.65f), sub.c_str(), nullptr, 1040.0f * scale_);
    if (!meta.custom_cover.empty()) {
        draw->AddText(font_, 24.0f * scale_, at(700, 302), rgba(16, 120, 48, 1.0f),
                      ("Custom cover: " + meta.custom_cover).c_str());
    }

    Action action = Action::None;

    if (editing_description_) {
        draw->AddText(font_, 30.0f * scale_, at(496, 354), rgba(232, 32, 24, 1.0f), "Edit Description");
        ImGui::SetCursorScreenPos(at(496, 398));
        ImGui::PushFont(font_, 28.0f * scale_);
        ImGui::InputTextMultiline("##desc_edit", desc_buf_, sizeof(desc_buf_), ImVec2(1234 * scale_, 320 * scale_));
        ImGui::PopFont();

        ImGui::SetCursorScreenPos(at(496, 738));
        ImGui::PushFont(font_, 30.0f * scale_);
        if (ImGui::Button("Save Description", ImVec2(320 * scale_, 58 * scale_))) {
            metadata_.set_user_metadata(game, meta.players, meta.rating, desc_buf_);
            editing_description_ = false;
            page_focus_pending_ = true;
            notice_ = "Description saved.";
        }
        ImGui::SameLine(0, 24 * scale_);
        if (ImGui::Button("Cancel", ImVec2(220 * scale_, 58 * scale_))) {
            std::snprintf(desc_buf_, sizeof(desc_buf_), "%s", meta.description.c_str());
            editing_description_ = false;
            page_focus_pending_ = true;
        }
        ImGui::PopFont();
        draw->AddText(font_, 24.0f * scale_, at(496, 844), rgba(40, 52, 80, 0.6f),
                      "Type or use on-screen keyboard, then select Save Description");
        return Action::None;
    }

    ImGui::SetCursorScreenPos(at(480, 352));
    ImGui::BeginChild("##game_details", ImVec2(1266 * scale_, 470 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* list = ImGui::GetWindowDrawList();

    auto draw_row = [&](int id_idx, const char* label, const std::string& value, bool step_enabled, bool enabled,
                        int& step_out) -> bool {
        step_out = 0;
        ImGui::PushID(id_idx);
        ImGui::BeginDisabled(!enabled);
        const bool pressed = ImGui::InvisibleButton("##gdrow", ImVec2(1230 * scale_, 60 * scale_), kNav);
        ImGui::EndDisabled();
        const ImGuiID id = ImGui::GetItemID();
        ImGui::PopID();
        if (page_focus_pending_ && id_idx == 0) {
            focus_last_item();
            page_focus_pending_ = false;
        }
        const bool focused = enabled && (ImGui::IsItemFocused() || ImGui::IsItemHovered());
        if (focused && step_enabled) {
            for (ImGuiKey key : {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft,
                                 ImGuiKey_GamepadLStickRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow})
                ImGui::SetKeyOwner(key, id);
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id))
                step_out = -1;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id))
                step_out = 1;
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            list->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            list->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const float ty = min.y + 12 * scale_;
        list->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 24 * scale_, ty),
                      enabled ? rgba(40, 52, 80, 1.0f) : rgba(40, 52, 80, 0.35f), label);
        if (!value.empty()) {
            const float w = font_->CalcTextSizeA(30.0f * scale_, FLT_MAX, 0.0f, value.c_str()).x;
            list->AddText(font_, 30.0f * scale_, ImVec2(max.x - 24 * scale_ - w, ty + 2 * scale_),
                          enabled ? rgba(232, 32, 24, 1.0f) : rgba(40, 52, 80, 0.35f), value.c_str());
        }
        return pressed && enabled && !busy;
    };

    int step = 0;
    // Row 0: Players (0..4)
    if (draw_row(0, "Players", "<  " + format_players(meta.players) + "  >", true, true, step)) step = 1;
    if (step != 0 && !busy) {
        const int next = (meta.players + 5 + step) % 5;
        metadata_.set_user_metadata(game, next, meta.rating, meta.description);
        meta.players = next;
    }

    // Row 1: Rating (0..10 in 0.5 star steps)
    if (draw_row(1, "Rating", "<  " + format_rating(meta.rating) + "  >", true, true, step)) step = 1;
    if (step != 0 && !busy) {
        const int next = (meta.rating + 11 + step) % 11;
        metadata_.set_user_metadata(game, meta.players, next, meta.description);
        meta.rating = next;
    }

    // Row 2: Description
    std::string desc_preview = meta.description.empty() ? "(empty - press A to add)" : meta.description;
    if (desc_preview.size() > 42) desc_preview = desc_preview.substr(0, 39) + "...";
    if (draw_row(2, "Description", desc_preview, false, true, step)) {
        std::snprintf(desc_buf_, sizeof(desc_buf_), "%s", meta.description.c_str());
        editing_description_ = true;
    }

    // Row 3: Choose Custom Cover
    if (draw_row(3, "Choose Custom Cover...", "Browse PNG / JPG / BMP", false, true, step)) {
        open_browser(BrowserMode::PickCover);
    }

    // Row 4: Refresh Metadata & Cover from online
    if (draw_row(4, "Download / Refresh Metadata & Cover",
                 metadata_.is_scraping(metadata_key(game)) ? "Fetching..." : "Libretro + Wikipedia", false, true, step)) {
        metadata_.request_scrape(game, true);
        notice_ = "Refreshing cover and metadata for " + game.title + "...";
    }

    // Row 5: Clear Custom Cover
    if (draw_row(5, "Clear Custom Cover", meta.custom_cover.empty() ? "Using auto cover" : "Revert to auto", false,
                 !meta.custom_cover.empty(), step)) {
        metadata_.clear_custom_cover(game);
        clear_cover_cache();
        notice_ = "Custom cover cleared.";
    }

    // Row 6: Cheats for this game
    if (draw_row(6, "Cheats", "Configure GameShark codes", false, true, step)) {
        open_cheats();
    }

    // Row 7: Play Game
    if (draw_row(7, "Play Game", "Launch now", false, true, step)) {
        launch_path_ = game.path;
        action = Action::Launch;
    }

    ImGui::EndChild();
    draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Select"}, {PadBtn::B, "Back"}});

    if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        page_ = Page::Games;
        game_focus_pending_ = true;
    }
    return action;
}

// Settings rows: labels follow upstream's desktop GUI (src/ui/gui/settings_page.slint and
// controller_page.slint); values are written straight to config.json through the Rust C ABI.
struct OptionRow {
    const char* section;  // a heading is drawn whenever it changes
    const char* label;
    const char* pointer;  // JSON pointer into config.json
    std::vector<std::pair<int64_t, const char*>> values;
    const char* help;
};

namespace {
const std::vector<std::pair<int64_t, const char*>> kOnOff = {{0, "Off"}, {1, "On"}};
const OptionRow kSettingsRows[] = {
    {"Video", "Resolution", "/video/upscale", {{1, "1x"}, {2, "2x"}, {4, "4x"}, {8, "8x"}},
     "Internal rendering resolution. 4x and 8x are heavy, especially on Xbox Series S."},
    {"Video", "SSAA downscaling", "/video/ssaa", kOnOff, "Render at the upscaled resolution and scale it down: smoother edges."},
    {"Video", "Integer Scaling", "/video/integer_scaling", kOnOff, "Scale the picture by whole numbers only: sharp pixels, black borders."},
    {"Video", "Widescreen (stretch)", "/video/widescreen", kOnOff, "Stretch the 4:3 picture to 16:9."},
    {"Video", "VSync", "/video/vsync", kOnOff, "Present in step with the TV refresh."},
    {"Video", "Apply CRT shader", "/video/crt", kOnOff, "CRT-style scanlines on the game picture."},
    {"Emulation", "Overclock N64 CPU", "/emulation/overclock", kOnOff, "Smoother frame rates in some games. May cause bugs."},
    {"Emulation", "Disable Expansion Pak", "/emulation/disable_expansion_pak", kOnOff, "Run with 4 MB of RAM, like a console without the Expansion Pak."},
    {"Emulation", "Enable Rewind", "/emulation/rewind", kOnOff, "Keep a rewind history while playing. Uses more memory."},
    {"Emulation", "Emulate UNFLoader", "/emulation/usb", kOnOff, "USB debug channel for homebrew (UNFLoader). Leave off for retail games."},
};
const char* const kPortHelp = "Connect a controller to this N64 port. Player 1 gets the first Xbox controller.";
const char* const kPakHelp = "Insert a Transfer Pak. Game Boy ROM and save paths cannot be chosen on Xbox yet.";
const OptionRow kInputRows[] = {
    {"Controllers", "Player 1 enabled", "/input/controller_enabled/0", kOnOff, kPortHelp},
    {"Controllers", "Player 2 enabled", "/input/controller_enabled/1", kOnOff, kPortHelp},
    {"Controllers", "Player 3 enabled", "/input/controller_enabled/2", kOnOff, kPortHelp},
    {"Controllers", "Player 4 enabled", "/input/controller_enabled/3", kOnOff, kPortHelp},
    {"Transfer Pak", "Player 1 Transfer Pak", "/input/transfer_pak/0", kOnOff, kPakHelp},
    {"Transfer Pak", "Player 2 Transfer Pak", "/input/transfer_pak/1", kOnOff, kPakHelp},
    {"Transfer Pak", "Player 3 Transfer Pak", "/input/transfer_pak/2", kOnOff, kPakHelp},
    {"Transfer Pak", "Player 4 Transfer Pak", "/input/transfer_pak/3", kOnOff, kPakHelp},
    {"Accessories", "Emulate VRU", "/input/emulate_vru", kOnOff, "Voice Recognition Unit on port 4. Needs a microphone."},
};
constexpr ImGuiKey kStepKeys[] = {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft,
                                  ImGuiKey_GamepadLStickRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow};
constexpr ImU32 kInk = IM_COL32(40, 52, 80, 255);
}  // namespace

std::optional<int64_t> Shell::setting(const std::string& pointer) {
    auto found = settings_.find(pointer);
    if (found != settings_.end()) return found->second;
    int64_t value = 0;
    std::optional<int64_t> result;
    if (gopher64_uwp_config_get_int(pointer.c_str(), &value)) result = value;
    return settings_[pointer] = result;
}

void Shell::draw_options(const OptionRow* rows, size_t count, bool busy) {
    ImGui::SetCursorScreenPos(at(480, 280));
    ImGui::BeginChild("##options", ImVec2(1266 * scale_, 520 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const char* help = nullptr;
    const char* section = nullptr;
    for (size_t i = 0; i < count; ++i) {
        const OptionRow& row = rows[i];
        if (!section || std::strcmp(section, row.section) != 0) {
            section = row.section;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            draw->AddText(ui_font_, 34.0f * scale_, ImVec2(pos.x + 8 * scale_, pos.y + 10 * scale_), rgba(232, 32, 24, 1.0f), section);
            ImGui::Dummy(ImVec2(1, 58 * scale_));
        }
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::InvisibleButton("##row", ImVec2(1230 * scale_, 60 * scale_), kNav);
        const ImGuiID id = ImGui::GetItemID();
        ImGui::PopID();
        if (page_focus_pending_ && i == 0) {
            focus_last_item();
            page_focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        int step = pressed ? 1 : 0;
        if (focused) {
            help = row.help;
            // Left/Right change the value instead of moving gamepad focus to the sidebar.
            for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, id);
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id))
                step = -1;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id))
                step = 1;
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const std::optional<int64_t> value = setting(row.pointer);
        size_t index = 0;
        while (value && index < row.values.size() && row.values[index].first != *value) ++index;
        const bool known = value && index < row.values.size();
        const float text_y = min.y + 12 * scale_;
        draw->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 24 * scale_, text_y), kInk, row.label);
        const std::string shown = !value ? "n/a" : known ? std::string("<  ") + row.values[index].second + "  >" : std::to_string(*value);
        const float width = font_->CalcTextSizeA(32.0f * scale_, FLT_MAX, 0.0f, shown.c_str()).x;
        draw->AddText(font_, 32.0f * scale_, ImVec2(max.x - 24 * scale_ - width, text_y + 1 * scale_),
                      known ? rgba(232, 32, 24, 1.0f) : rgba(40, 52, 80, 0.5f), shown.c_str());
        if (step != 0 && value && !busy) {
            const size_t n = row.values.size();
            const size_t next = known ? (index + n + static_cast<size_t>(step + static_cast<int>(n))) % n : 0;
            if (gopher64_uwp_config_set_int(row.pointer, row.values[next].first)) {
                settings_[row.pointer] = row.values[next].first;
                notice_.clear();
            } else {
                notice_ = std::string("Cannot save ") + row.label + ": " + gopher64_uwp_last_error();
            }
        }
    }
    ImGui::Dummy(ImVec2(1, 12 * scale_));
    ImGui::EndChild();
    ImDrawList* page = ImGui::GetWindowDrawList();
    if (help) page->AddText(font_, 26.0f * scale_, at(500, 808), rgba(40, 52, 80, 0.85f), help, nullptr, 1220.0f * scale_);
    draw_hint_bar(page, font_, at(500, 846), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Toggle"}, {PadBtn::B, "Back"}});
}

namespace {

bool read_json_str(const std::string& src, size_t& pos, std::string& out) {
    out.clear();
    if (pos >= src.size() || src[pos] != '"') return false;
    ++pos;
    while (pos < src.size()) {
        const char c = src[pos++];
        if (c == '"') return true;
        if (c != '\\') { out.push_back(c); continue; }
        if (pos >= src.size()) return false;
        const char e = src[pos++];
        switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u':
            if (pos + 4 <= src.size()) {
                unsigned cp = 0;
                bool ok = true;
                for (int k = 0; k < 4; ++k) {
                    const char h = src[pos + k];
                    unsigned v = 0;
                    if (h >= '0' && h <= '9') v = static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') v = static_cast<unsigned>(10 + h - 'a');
                    else if (h >= 'A' && h <= 'F') v = static_cast<unsigned>(10 + h - 'A');
                    else { ok = false; break; }
                    cp = (cp << 4) | v;
                }
                if (ok) {
                    if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
                    else if (cp <= 0x7FF) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                }
                pos += 4;
            }
            break;
        default: out.push_back(e); break;
        }
    }
    return false;
}

void skip_json_ws(const std::string& src, size_t& pos) {
    while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\n' || src[pos] == '\r')) ++pos;
}

std::string prettify_cheat_name(const std::string& raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (char c : raw) {
        if (c == '\\') out += " / ";
        else out.push_back(c);
    }
    return out;
}

}  // namespace

void Shell::open_cheats() {
    page_ = Page::Cheats;
    page_focus_pending_ = true;
    load_cheats_for_selected();
}

void Shell::load_cheats_for_selected() {
    cheats_.clear();
    cheats_crc_.clear();
    cheats_error_.clear();
    if (games_.empty()) return;
    if (selected_game_ >= games_.size()) selected_game_ = 0;
    const Game& game = games_[selected_game_];

    std::string crc = game.crc;
    if (crc.empty()) {
        auto cached = archive_crc_cache_.find(game.path);
        if (cached != archive_crc_cache_.end()) {
            crc = cached->second;
        } else {
            // Stage archive/ROM into LocalState so Rust can read its 64-byte N64 header.
            std::string stage_err;
            const std::string staged = stage_rom(options_.local_root, game.path, stage_err);
            if (staged.empty()) {
                cheats_error_ = stage_err;
                return;
            }
            if (char* raw_crc = gopher64_uwp_rom_crc(staged.c_str())) {
                crc = raw_crc;
                gopher64_uwp_string_free(raw_crc);
                archive_crc_cache_[game.path] = crc;
            } else {
                cheats_error_ = std::string("Cannot identify ROM CRC: ") + gopher64_uwp_last_error();
                return;
            }
        }
    }
    cheats_crc_ = crc;

    char* raw_json = gopher64_uwp_cheats_for_crc(crc.c_str());
    if (!raw_json) {
        cheats_error_ = std::string("Cannot load cheats: ") + gopher64_uwp_last_error();
        return;
    }
    const std::string json(raw_json);
    gopher64_uwp_string_free(raw_json);

    // Parse flat array of {"name":...,"note":...,"enabled":bool,"selected":...,"options":[...]}.
    size_t pos = json.find('[');
    if (pos == std::string::npos) return;
    ++pos;
    while (pos < json.size()) {
        skip_json_ws(json, pos);
        if (pos >= json.size() || json[pos] == ']') break;
        if (json[pos] == ',') { ++pos; continue; }
        if (json[pos] != '{') break;
        ++pos;
        CheatItem item;
        while (pos < json.size()) {
            skip_json_ws(json, pos);
            if (pos >= json.size() || json[pos] == '}') { if (pos < json.size()) ++pos; break; }
            if (json[pos] == ',') { ++pos; continue; }
            std::string field;
            if (!read_json_str(json, pos, field)) break;
            skip_json_ws(json, pos);
            if (pos >= json.size() || json[pos] != ':') break;
            ++pos;
            skip_json_ws(json, pos);
            if (field == "name") {
                read_json_str(json, pos, item.name);
            } else if (field == "note") {
                read_json_str(json, pos, item.note);
            } else if (field == "selected") {
                read_json_str(json, pos, item.selected);
            } else if (field == "enabled") {
                if (json.compare(pos, 4, "true") == 0) { item.enabled = true; pos += 4; }
                else if (json.compare(pos, 5, "false") == 0) { item.enabled = false; pos += 5; }
            } else if (field == "options" && pos < json.size() && json[pos] == '[') {
                ++pos;
                while (pos < json.size()) {
                    skip_json_ws(json, pos);
                    if (pos >= json.size() || json[pos] == ']') { if (pos < json.size()) ++pos; break; }
                    if (json[pos] == ',') { ++pos; continue; }
                    std::string opt;
                    if (!read_json_str(json, pos, opt)) break;
                    item.options.push_back(std::move(opt));
                }
            } else {
                // Skip unknown value
                if (json[pos] == '"') { std::string dummy; read_json_str(json, pos, dummy); }
                else { while (pos < json.size() && json[pos] != ',' && json[pos] != '}') ++pos; }
            }
        }
        if (!item.name.empty()) cheats_.push_back(std::move(item));
    }
}

void Shell::draw_cheats(bool busy) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (games_.empty()) {
        draw->AddText(font_, 32.0f * scale_, at(500, 300), kInk,
                      "No games in the library yet.\nAdd a ROM folder in Browse to configure cheats.");
        draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f, {{PadBtn::B, "Back"}});
        return;
    }
    if (selected_game_ >= games_.size()) selected_game_ = 0;

    // Count active cheats for the header badge.
    int active_count = 0;
    for (const CheatItem& c : cheats_) {
        if (c.enabled) ++active_count;
    }
    if (active_count > 0) {
        const std::string badge = std::to_string(active_count) + " active";
        const float bw = font_->CalcTextSizeA(26.0f * scale_, FLT_MAX, 0.0f, badge.c_str()).x / scale_ + 24.0f;
        draw->AddRectFilled(at(700, 212), at(700 + bw, 248), rgba(16, 140, 56, 0.16f), 8.0f * scale_);
        draw->AddRect(at(700, 212), at(700 + bw, 248), rgba(16, 140, 56, 0.6f), 8.0f * scale_, 0, 1.5f * scale_);
        draw->AddText(font_, 26.0f * scale_, at(712, 216), rgba(16, 120, 48, 1.0f), badge.c_str());
    }

    if (!cheats_crc_.empty()) {
        const std::string crc_txt = "CRC: " + cheats_crc_;
        const float cw = font_->CalcTextSizeA(24.0f * scale_, FLT_MAX, 0.0f, crc_txt.c_str()).x;
        draw->AddText(font_, 24.0f * scale_, ImVec2(at(1730, 0).x - cw, at(0, 220).y), rgba(40, 52, 80, 0.55f),
                      crc_txt.c_str());
    }

    ImGui::SetCursorScreenPos(at(480, 274));
    ImGui::BeginChild("##cheats", ImVec2(1266 * scale_, 522 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* list = ImGui::GetWindowDrawList();

    // Row 0: Game selector so the user can switch between any game in the library.
    {
        ImGui::PushID(-1);
        const bool pressed = ImGui::InvisibleButton("##cheat_game", ImVec2(1230 * scale_, 60 * scale_), kNav);
        const ImGuiID id = ImGui::GetItemID();
        ImGui::PopID();
        if (page_focus_pending_) {
            focus_last_item();
            page_focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        int step = pressed ? 1 : 0;
        if (focused) {
            for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, id);
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id))
                step = -1;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id))
                step = 1;
        }
        if (step != 0 && !busy && games_.size() > 1) {
            selected_game_ = (selected_game_ + games_.size() + static_cast<size_t>(step)) % games_.size();
            load_cheats_for_selected();
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        list->AddRectFilled(min, max, focused ? rgba(255, 152, 0, 0.20f) : rgba(0, 40, 160, 0.08f), 10.0f * scale_);
        list->AddRect(min, max, focused ? rgba(255, 152, 0, 1.0f) : rgba(0, 40, 160, 0.25f), 10.0f * scale_, 0,
                      (focused ? 3.0f : 1.5f) * scale_);
        const float ty = min.y + 12 * scale_;
        list->AddText(ui_font_, 30.0f * scale_, ImVec2(min.x + 24 * scale_, ty), rgba(0, 55, 165, 1.0f), "Game");
        const std::string shown = "<  " + games_[selected_game_].title + "  >";
        const float w = font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, shown.c_str()).x;
        list->AddText(font_, 28.0f * scale_, ImVec2(max.x - 24 * scale_ - w, ty + 2 * scale_), kInk, shown.c_str());
    }

    ImGui::Dummy(ImVec2(1, 10 * scale_));

    const char* help = nullptr;
    if (!cheats_error_.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        list->AddText(font_, 28.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 16 * scale_), rgba(232, 32, 24, 1.0f),
                      cheats_error_.c_str(), nullptr, 1180.0f * scale_);
    } else if (cheats_.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const std::string msg = "No cheats found in database for this ROM (" + cheats_crc_ + ").";
        list->AddText(font_, 28.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 16 * scale_), rgba(40, 52, 80, 0.65f),
                      msg.c_str(), nullptr, 1180.0f * scale_);
    } else {
        for (size_t i = 0; i < cheats_.size(); ++i) {
            CheatItem& cheat = cheats_[i];
            ImGui::PushID(static_cast<int>(i));
            const bool pressed = ImGui::InvisibleButton("##cheat_row", ImVec2(1230 * scale_, 58 * scale_), kNav);
            const ImGuiID id = ImGui::GetItemID();
            ImGui::PopID();
            const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
            int step = pressed ? 1 : 0;
            if (focused) {
                if (!cheat.note.empty()) help = cheat.note.c_str();
                for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, id);
                if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id))
                    step = -1;
                if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id))
                    step = 1;
            }
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            if (focused) {
                list->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
                list->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
            }
            const std::string display_name = prettify_cheat_name(cheat.name);
            const std::string val_str =
                !cheat.enabled ? "<  Off  >"
                : cheat.options.empty() ? "<  On  >"
                : ("<  " + (cheat.selected.empty() ? cheat.options[0] : cheat.selected) + "  >");
            const float vw = font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, val_str.c_str()).x;
            const float ty = min.y + 12 * scale_;

            // Clip cheat name cleanly so it never overlaps the value on the right.
            list->PushClipRect(min, ImVec2(max.x - vw - 44 * scale_, max.y), true);
            list->AddText(ui_font_, 29.0f * scale_, ImVec2(min.x + 24 * scale_, ty), kInk, display_name.c_str());
            list->PopClipRect();

            list->AddText(font_, 28.0f * scale_, ImVec2(max.x - 24 * scale_ - vw, ty + 2 * scale_),
                          cheat.enabled ? rgba(16, 130, 52, 1.0f) : rgba(40, 52, 80, 0.5f), val_str.c_str());

            if (step != 0 && !busy && !cheats_crc_.empty()) {
                if (cheat.options.empty()) {
                    cheat.enabled = !cheat.enabled;
                    cheat.selected.clear();
                } else {
                    // States: 0 = Off, 1..N = options[0..N-1]
                    const int total = static_cast<int>(cheat.options.size()) + 1;
                    int cur = 0;
                    if (cheat.enabled) {
                        cur = 1;
                        for (size_t k = 0; k < cheat.options.size(); ++k) {
                            if (cheat.options[k] == cheat.selected) { cur = static_cast<int>(k) + 1; break; }
                        }
                    }
                    const int next = (cur + total + step) % total;
                    if (next == 0) {
                        cheat.enabled = false;
                        cheat.selected.clear();
                    } else {
                        cheat.enabled = true;
                        cheat.selected = cheat.options[static_cast<size_t>(next - 1)];
                    }
                }
                if (!gopher64_uwp_cheat_set(cheats_crc_.c_str(), cheat.name.c_str(),
                                            cheat.selected.empty() ? nullptr : cheat.selected.c_str(), cheat.enabled)) {
                    notice_ = std::string("Cannot save cheat: ") + gopher64_uwp_last_error();
                } else {
                    notice_.clear();
                }
            }
        }
    }
    ImGui::Dummy(ImVec2(1, 12 * scale_));
    ImGui::EndChild();

    if (!busy && !cheats_crc_.empty() && active_count > 0 &&
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)) {
        if (gopher64_uwp_cheats_clear(cheats_crc_.c_str())) {
            for (CheatItem& c : cheats_) { c.enabled = false; c.selected.clear(); }
            notice_ = "Cleared all cheats for " + games_[selected_game_].title + ".";
        }
    }

    if (help) {
        draw->PushClipRect(at(500, 800), at(1730, 838), true);
        draw->AddText(font_, 24.0f * scale_, at(500, 804), rgba(40, 52, 80, 0.85f), help, nullptr, 1220.0f * scale_);
        draw->PopClipRect();
    }
    draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Toggle"}, {PadBtn::X, "Clear All"}, {PadBtn::B, "Back"}});
}

void Shell::draw_page() {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(255, 255, 255, 0.93f), 18.0f * scale_);
    draw->AddRect(at(456, 180), at(1770, 885), rgba(40, 52, 80, 0.25f), 18.0f * scale_, 0, 2.0f * scale_);
    const bool busy = false;
    switch (page_) {
    case Page::Settings:
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Settings");
        draw_options(kSettingsRows, sizeof(kSettingsRows) / sizeof(kSettingsRows[0]), busy);
        return;
    case Page::Input:
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Input");
        draw_options(kInputRows, sizeof(kInputRows) / sizeof(kInputRows[0]), busy);
        return;
    case Page::Cheats:
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Cheats");
        draw_cheats(busy);
        return;
    case Page::About: {
        // N64 4-color accent bar across the top of the card.
        static constexpr int kBar[4][3] = {{0, 40, 160}, {16, 140, 56}, {232, 32, 24}, {248, 184, 0}};
        const float seg_w = (1770.0f - 456.0f) * 0.25f;
        for (int s = 0; s < 4; ++s) {
            draw->AddRectFilled(at(456.0f + s * seg_w, 180.0f), at(456.0f + (s + 1) * seg_w, 192.0f),
                                rgba(kBar[s][0], kBar[s][1], kBar[s][2], 0.95f));
        }

        // Hero banner: mascot + crisp navy title + version pill on left, live spinning 3D N64 emblem on right.
        if (mascot_.texture) {
            draw->AddImage(texture_id(mascot_.texture), at(498, 214), at(606, 334));
        }
        draw->AddText(ui_font_, 54.0f * scale_, at(627, 223), rgba(232, 32, 24, 0.35f), "GOPHER 64");
        draw->AddText(ui_font_, 54.0f * scale_, at(624, 220), kInk, "GOPHER 64");
        draw->AddText(ui_font_, 28.0f * scale_, at(626, 286), rgba(40, 52, 80, 0.85f),
                      "Nintendo 64 Emulator for Xbox Series (Dev Mode / UWP)");
        // Version pill
        const std::string ver_label = "Build " + options_.version + "  |  GPL-3.0";
        const float vw = font_->CalcTextSizeA(24.0f * scale_, FLT_MAX, 0.0f, ver_label.c_str()).x / scale_ + 24.0f;
        draw->AddRectFilled(at(626, 326), at(626 + vw, 358), rgba(0, 40, 160, 0.12f), 8.0f * scale_);
        draw->AddRect(at(626, 326), at(626 + vw, 358), rgba(0, 40, 160, 0.45f), 8.0f * scale_, 0, 1.5f * scale_);
        draw->AddText(font_, 24.0f * scale_, at(638, 330), rgba(0, 40, 160, 1.0f), ver_label.c_str());

        // Subtle pulsing radial halo + live rotating 3D N64 emblem on the right of the hero banner.
        const float secs = SDL_GetTicks() / 1000.0f;
        const float pulse = 0.5f + 0.5f * std::sin(secs * 2.2f);
        draw->AddCircleFilled(at(1635, 284), (72.0f + 8.0f * pulse) * scale_, rgba(248, 184, 0, 0.10f + 0.06f * pulse));
        draw->AddCircle(at(1635, 284), (76.0f + 6.0f * pulse) * scale_, rgba(0, 40, 160, 0.18f), 0, 2.0f * scale_);
        draw_n_logo(draw, at(1635, 284), 130.0f * scale_, kLogoFrontYaw + secs * 1.15f,
                    kLogoFrontPitch + 0.10f * std::sin(secs * 1.4f));

        // Divider
        draw->AddLine(at(496, 378), at(1730, 378), rgba(40, 52, 80, 0.16f), 2.0f * scale_);

        // Left card: Credits (Original author + Xbox/UWP port author)
        draw->AddRectFilled(at(496, 398), at(1098, 814), rgba(244, 247, 254, 0.95f), 14.0f * scale_);
        draw->AddRect(at(496, 398), at(1098, 814), rgba(40, 52, 80, 0.16f), 14.0f * scale_, 0, 1.5f * scale_);
        draw->AddText(ui_font_, 32.0f * scale_, at(520, 414), rgba(232, 32, 24, 1.0f), "Credits");

        draw->AddText(ui_font_, 26.0f * scale_, at(520, 464), kInk, "Original Emulator (gopher64)");
        draw->AddText(font_, 24.0f * scale_, at(520, 498), rgba(40, 52, 80, 0.85f),
                      "Created by Logan McNaughton (loganmc10)\nand upstream contributors.\ngithub.com/gopher64/gopher64",
                      nullptr, 554.0f * scale_);

        draw->AddText(ui_font_, 26.0f * scale_, at(520, 600), kInk, "Xbox Series / UWP Port");
        draw->AddText(font_, 24.0f * scale_, at(520, 634), rgba(40, 52, 80, 0.85f),
                      "Ported and maintained by Marcelo Frau\n(marcelofrau): UWP runtime, Mesa Dozen\nXbox fixes, XAudio2 backend & P5 shell.",
                      nullptr, 554.0f * scale_);

        draw->AddText(font_, 22.0f * scale_, at(520, 748), rgba(40, 52, 80, 0.62f),
                      "Licensed under GNU GPL v3.0.\nNintendo 64 is a trademark of Nintendo Co., Ltd.", nullptr,
                      554.0f * scale_);

        // Right card: Engine & Technology
        draw->AddRectFilled(at(1122, 398), at(1730, 814), rgba(244, 247, 254, 0.95f), 14.0f * scale_);
        draw->AddRect(at(1122, 398), at(1730, 814), rgba(40, 52, 80, 0.16f), 14.0f * scale_, 0, 1.5f * scale_);
        draw->AddText(ui_font_, 32.0f * scale_, at(1146, 414), rgba(0, 55, 165, 1.0f), "Engine & Third-Party");

        const char* tech_body =
            "Renderer: paraLLEl-RDP & Granite (Themaister)\n"
            "  running on Mesa Dozen (Vulkan over D3D12)\n\n"
            "Platform: Rust core, SDL3, XAudio2, Dear ImGui\n\n"
            "Box Art & Info: Libretro Thumbnails (N64\n"
            "  Named_Boxarts) & Wikipedia API\n\n"
            "Browser Icons: Tela icon theme (vinceliuice,\n"
            "  GPL-3.0)";
        draw->AddText(font_, 24.0f * scale_, at(1146, 466), rgba(40, 52, 80, 0.88f), tech_body, nullptr, 560.0f * scale_);
        break;
    }
    case Page::Games:
    case Page::Browser:
    case Page::GameDetails:
        break;
    }
    draw_hint_bar(draw, font_, at(500, 836), scale_, 1.0f, {{PadBtn::B, "Back"}});
}

void Shell::open_browser(BrowserMode mode) {
    browser_mode_ = mode;
    page_ = Page::Browser;
    std::string last;
    const wchar_t* state_name = mode == BrowserMode::PickCover ? L"shell-cover-browser.txt" : L"shell-browser.txt";
    std::ifstream file(options_.local_root / state_name);
    std::getline(file, last);
    browse_to(last);
}

void Shell::browse_to(const std::string& folder) {
    browser_rows_.clear();
    page_focus_pending_ = true;
    using Kind = BrowserRow::Kind;
    if (!folder.empty()) {
        bool ok = false;
        const BrowseFilter filter = browser_mode_ == BrowserMode::PickCover ? BrowseFilter::Images : BrowseFilter::Roms;
        const std::vector<DirEntry> entries = list_directory(folder, ok, filter);
        if (ok) {
            browser_ok_ = true;
            browser_dir_ = folder;
            browser_rows_.push_back({Kind::Parent, "..", ""});
            if (browser_mode_ == BrowserMode::AddFolder) {
                browser_rows_.push_back({Kind::AddFolder, "Add this folder to the library", folder});
            }
            for (const DirEntry& entry : entries) {
                Kind kind = Kind::Folder;
                if (entry.kind == DirEntry::Kind::Image) kind = Kind::Image;
                else if (entry.kind == DirEntry::Kind::Rom) kind = is_archive(entry.path) ? Kind::Archive : Kind::Rom;
                browser_rows_.push_back({kind, entry.name, entry.path});
            }
            const wchar_t* state_name =
                browser_mode_ == BrowserMode::PickCover ? L"shell-cover-browser.txt" : L"shell-browser.txt";
            std::ofstream(options_.local_root / state_name, std::ios::trunc) << folder;
            return;
        }
        notice_ = "Cannot open " + folder;
    }
    browser_dir_.clear();
    browser_rows_.push_back({Kind::Home, "App storage (LocalState)", narrow(options_.local_root.wstring())});
    const std::vector<DirEntry> drives = list_drives();
    browser_ok_ = !drives.empty();
    for (const DirEntry& drive : drives) browser_rows_.push_back({Kind::Drive, drive.name, drive.path});
    browser_rows_.push_back({Kind::Picker, "Windows file picker...", ""});
}

Action Shell::draw_browser(bool busy) {
    using Kind = BrowserRow::Kind;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(255, 255, 255, 0.92f), 18.0f * scale_);
    draw->AddRect(at(456, 180), at(1770, 885), rgba(40, 52, 80, 0.25f), 18.0f * scale_, 0, 2.0f * scale_);
    const char* title = browser_mode_ == BrowserMode::AddFolder   ? "Browse"
                        : browser_mode_ == BrowserMode::PickCover ? "Choose Cover"
                                                                  : "Open";
    std::string subtitle = browser_mode_ == BrowserMode::AddFolder ? "Add a ROM folder to the library"
                           : browser_mode_ == BrowserMode::PickCover
                               ? ("Pick PNG / JPG / BMP for " +
                                  (selected_game_ < games_.size() ? games_[selected_game_].title : std::string("game")))
                               : "Pick one ROM to play";
    draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, title);
    const float title_w = ui_font_->CalcTextSizeA(54.0f * scale_, FLT_MAX, 0.0f, title).x;
    draw->AddText(font_, 28.0f * scale_, ImVec2(at(500, 0).x + title_w + 28 * scale_, at(0, 224).y), rgba(40, 52, 80, 0.7f),
                  subtitle.c_str());
    draw->AddText(font_, 28.0f * scale_, at(500, 262), rgba(232, 32, 24, 1.0f), browser_dir_.empty() ? "Drives" : browser_dir_.c_str());

    ImGui::SetCursorScreenPos(at(480, 305));
    ImGui::BeginChild("##browser", ImVec2(1266 * scale_, 495 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* list = ImGui::GetWindowDrawList();
    int chosen = -1;
    for (size_t i = 0; i < browser_rows_.size(); ++i) {
        const BrowserRow& row = browser_rows_[i];
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::InvisibleButton("##entry", ImVec2(1230 * scale_, 68 * scale_), kNav);
        ImGui::PopID();
        if (page_focus_pending_ && i == 0) {
            focus_last_item();
            page_focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            list->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            list->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        static const char* const kIcon[] = {"go-up", "folder-games", "home", "drive", "folder", "rom", "archive", "rom", "computer"};
        const Texture& icon = tela_[kIcon[static_cast<int>(row.kind)]];
        if (icon.texture) {
            const float size = 52.0f * scale_;
            const ImVec2 p(min.x + 16 * scale_, min.y + 8 * scale_);
            list->AddImage(texture_id(icon.texture), p, ImVec2(p.x + size, p.y + size));
        }
        const bool action_row = row.kind == Kind::AddFolder || row.kind == Kind::Picker;
        list->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 88 * scale_, min.y + 15 * scale_),
                      action_row ? rgba(232, 32, 24, 1.0f) : kInk, row.name.c_str());
        if (pressed && !busy) chosen = static_cast<int>(i);
    }
    const size_t min_header_rows = browser_mode_ == BrowserMode::AddFolder ? 2 : 1;
    if (browser_rows_.size() <= min_header_rows && !browser_dir_.empty()) {
        ImGui::Dummy(ImVec2(1, 8 * scale_));
        ImGui::SetCursorPosX(88 * scale_);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.16f, 0.2f, 0.31f, 0.6f));
        ImGui::PushFont(font_, 30.0f * scale_);
        ImGui::TextUnformatted(browser_mode_ == BrowserMode::PickCover ? "No folders or images here."
                                                                       : "No folders or ROMs here.");
        ImGui::PopFont();
        ImGui::PopStyleColor();
    }
    ImGui::Dummy(ImVec2(1, 12 * scale_));
    ImGui::EndChild();
    if (browser_dir_.empty() && !browser_ok_) {
        draw->AddText(font_, 26.0f * scale_, at(500, 806), rgba(232, 32, 24, 1.0f),
                      "No drive could be listed. On a PC, allow Gopher64 in Settings > Privacy & security > File system.",
                      nullptr, 1220.0f * scale_);
    }
    draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                  {{PadBtn::A, "Open"}, {PadBtn::B, "Up / Back"}});

    Action action = Action::None;
    if (chosen >= 0) {
        const BrowserRow row = browser_rows_[static_cast<size_t>(chosen)];  // copy: browse_to rebuilds the list
        switch (row.kind) {
        case Kind::Parent: {
            const std::filesystem::path path = widen(browser_dir_);
            browse_to(path == path.root_path() ? std::string() : narrow(path.parent_path().wstring()));
            break;
        }
        case Kind::AddFolder:
            library_.add_folder(row.path);
            notice_ = "Added " + row.path + " to the library.";
            page_ = Page::Games;
            focus_pending_ = true;
            break;
        case Kind::Home:
        case Kind::Drive:
        case Kind::Folder: browse_to(row.path); break;
        case Kind::Rom:
        case Kind::Archive:
            launch_path_ = row.path;
            action = Action::Launch;
            break;
        case Kind::Image:
            apply_picked_cover(row.path);
            break;
        case Kind::Picker:
            action = browser_mode_ == BrowserMode::PickCover ? Action::PickCover : Action::OpenRom;
            break;
        }
    } else if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        if (browser_dir_.empty()) {
            if (browser_mode_ == BrowserMode::PickCover) {
                page_ = Page::GameDetails;
                page_focus_pending_ = true;
            } else {
                page_ = Page::Games;
                focus_pending_ = true;
            }
        } else {
            const std::filesystem::path path = widen(browser_dir_);
            browse_to(path == path.root_path() ? std::string() : narrow(path.parent_path().wstring()));
        }
    }
    return action;
}
}  // namespace g64shell
