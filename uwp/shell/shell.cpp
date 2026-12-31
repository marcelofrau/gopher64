// Port-owned (P5 shell). See shell.h.
#include "shell.h"
#include "shell_draw.h"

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
extern "C" char* gopher64_uwp_config_get_str(const char* pointer);
extern "C" bool gopher64_uwp_config_set_str(const char* pointer, const char* value);
extern "C" bool gopher64_uwp_config_reset();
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

// Boot timeline, seconds:
// 0.00 - 1.00: pure black hold so the UWP splash screen finishes cleanly before motion starts
// 1.00 - 1.95: smooth fade-in from black with the 3D N rising gently into view
// 1.00 - 3.70: smooth ease-in-out full spin into the classic N64 front corner pose
// 3.70 - 4.05: crisp pose hold so the settled N reads cleanly
// 4.05 - 4.75: smooth cross-fade into the big Gopher 64 mascot + wordmark
// 4.75 - 5.20: brief logo hold
// 5.20 - 5.85: GUI fades in smoothly behind the logo
// 5.85 - 6.65: mascot & wordmark glide into the sidebar
// 6.65 - 7.55: sidebar menu, game grid, details card, and corner N reveal in cascade
constexpr float kBlackHoldEnd = 1.00f;
constexpr float kFadeInEnd = 1.95f;
constexpr float kSpinEnd = 3.70f;
constexpr float kPoseHoldEnd = 4.05f;
constexpr float kCrossEnd = 4.75f;
constexpr float kGuiBegin = 5.20f;
constexpr float kGuiEnd = 5.85f;
constexpr float kSlideEnd = 6.65f;
constexpr float kIntroEnd = 7.55f;

struct MenuItem {
    const char* label;
    const char* icon;
    Action action;
    int page;  // Shell::Page, when action is None
    bool enabled;
    bool add_mode;  // Browser page: add a folder to the library (Browse) or open one ROM (Open)
};
// Order and icons from docs/assets/concept-design.png (+ Trophies / RetroAchievements per doc 20 §4).
constexpr MenuItem kMenu[] = {
    {"Browse", "browse", Action::None, 1, true, true},
    {"Open", "open", Action::None, 1, true, false},
    {"Settings", "settings", Action::None, 2, true, false},
    {"Input", "input", Action::None, 3, true, false},
    {"Cheats", "cheats", Action::None, 4, true, false},
    {"Trophies", "trophies", Action::None, 5, true, false},
    {"Netplay", "netplay", Action::None, 10, true, false},
    {"About", "about", Action::None, 6, true, false},
    {"Quit", "quit", Action::Quit, 0, true, false},
};
constexpr int kMenuCount = static_cast<int>(sizeof(kMenu) / sizeof(kMenu[0]));

// Grid geometry of the concept, canvas pixels: 2.5 visible rows (2 full + 0.5 peeking under a
// bottom fade into the background) above the Game Details card, with unclipped focus ring margins.
constexpr float kGridX = 432, kGridY = 68, kGridW = 1372, kGridH = 597, kGridFadeH = 109;
constexpr float kTileW = 300, kTileH = 207, kStepX = 335, kStepY = 236, kTilePadX = 24, kTilePadY = 22;
constexpr int kColumns = 4;

}  // namespace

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

namespace {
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

// Draws a 5-point star centered at `center` with outer radius `r` (fill_mode: 0 = empty, 1 = half, 2 = full).
void draw_star(ImDrawList* draw, ImVec2 center, float r, int fill_mode, ImU32 fill_col, ImU32 empty_col) {
    ImVec2 pts[10];
    const float r_inner = r * 0.43f;
    for (int i = 0; i < 10; ++i) {
        const float angle = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.0f);
        const float rad = (i % 2 == 0) ? r : r_inner;
        pts[i] = ImVec2(center.x + std::cos(angle) * rad, center.y + std::sin(angle) * rad);
    }
    auto draw_fan = [&](ImU32 col) {
        for (int i = 0; i < 10; ++i) {
            draw->AddTriangleFilled(center, pts[i], pts[(i + 1) % 10], col);
        }
    };
    draw_fan(empty_col);
    if (fill_mode == 2) {
        draw_fan(fill_col);
    } else if (fill_mode == 1) {
        draw->PushClipRect(ImVec2(center.x - r - 1.0f, center.y - r - 1.0f),
                           ImVec2(center.x, center.y + r + 1.0f), true);
        draw_fan(fill_col);
        draw->PopClipRect();
    }
}

// Draws 5 half-step stars for `rating` in [1..10] starting at `pos`; returns total width drawn in pixels.
float draw_rating_stars(ImDrawList* draw, ImVec2 pos, float star_r, int rating, float alpha) {
    const float step = star_r * 2.25f;
    const ImU32 gold = IM_COL32(236, 168, 0, static_cast<int>(255 * alpha));
    const ImU32 empty = IM_COL32(180, 186, 200, static_cast<int>(150 * alpha));
    for (int s = 0; s < 5; ++s) {
        const int rem = rating - s * 2;
        const int mode = rem >= 2 ? 2 : (rem == 1 ? 1 : 0);
        draw_star(draw, ImVec2(pos.x + star_r + s * step, pos.y + star_r), star_r, mode, gold, empty);
    }
    return step * 4.0f + star_r * 2.0f;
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
}  // namespace

ImU32 rgba(int r, int g, int b, float a) { return IM_COL32(r, g, b, static_cast<int>(255.0f * clamp01(a))); }

// One-line tip above the button hints. Longer text (cheat notes) gets two smaller lines, then "...",
// so it never reaches the buttons.
void draw_help(ImDrawList* draw, ImFont* font, ImVec2 pos, float scale, const char* help) {
    if (!help || !*help) return;
    constexpr float kWidth = 1230.0f, kHeight = 40.0f, kTextX = 46.0f;
    const float wrap = (kWidth - kTextX - 14.0f) * scale;
    std::string text = help;
    std::replace(text.begin(), text.end(), '\n', ' ');
    float size = 24.0f * scale;
    ImVec2 extent = rich_text_size(font, size, text.c_str());
    if (extent.x > wrap) {
        size = 19.0f * scale;
        const float limit = kHeight * scale;
        extent = rich_text_size(font, size, text.c_str(), wrap);
        while (extent.y > limit && !text.empty()) {
            while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
            if (!text.empty()) text.pop_back();
            extent = rich_text_size(font, size, (text + "...").c_str(), wrap);
            if (extent.y <= limit) text += "...";
        }
    }
    const float middle = pos.y + kHeight * 0.5f * scale;
    draw->AddRectFilled(pos, ImVec2(pos.x + kWidth * scale, pos.y + kHeight * scale), rgba(0, 85, 200, 0.07f), 8.0f * scale);
    const ImVec2 icon(pos.x + 23.0f * scale, middle);
    draw->AddCircleFilled(icon, 11.0f * scale, rgba(0, 85, 200, 0.70f), 24);
    draw->AddRectFilled(ImVec2(icon.x - 1.5f * scale, icon.y - 2.0f * scale), ImVec2(icon.x + 1.5f * scale, icon.y + 6.0f * scale), IM_COL32_WHITE);
    draw->AddRectFilled(ImVec2(icon.x - 1.5f * scale, icon.y - 6.5f * scale), ImVec2(icon.x + 1.5f * scale, icon.y - 3.5f * scale), IM_COL32_WHITE);
    rich_text(draw, font, size, ImVec2(std::floor(pos.x + kTextX * scale), std::floor(middle - extent.y * 0.5f)),
              rgba(40, 52, 80, 0.68f), text.c_str(), wrap);
}
// Gives gamepad focus to the item just submitted, without pressing it.
// The cursor is made visible too: while hidden, ImGui spends the first d-pad press only revealing it.
void focus_last_item() {
    ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
    ImGui::SetNavCursorVisible(true);
}

namespace {
ImTextureID texture_id(SDL_Texture* texture) { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(texture)); }

bool skip_pressed() {
    return ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
           ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
           ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

}  // namespace

// Procedural trophy badge fallback (tier: 0 = locked slate, 1 = casual emerald, 2 = hardcore gold).
void draw_trophy_placeholder(ImDrawList* draw, ImVec2 min, ImVec2 max, int tier, float round) {
    const float w = max.x - min.x, h = max.y - min.y;
    const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const ImU32 bg = tier == 2 ? IM_COL32(58, 42, 10, 255)
                   : tier == 1 ? IM_COL32(18, 52, 34, 255)
                               : IM_COL32(52, 60, 76, 255);
    const ImU32 cup = tier == 2 ? IM_COL32(252, 198, 28, 255)
                    : tier == 1 ? IM_COL32(72, 212, 122, 255)
                                : IM_COL32(142, 152, 172, 255);
    const ImU32 hi = tier == 2 ? IM_COL32(255, 240, 150, 220)
                   : tier == 1 ? IM_COL32(180, 255, 206, 210)
                               : IM_COL32(190, 198, 214, 150);
    draw->AddRectFilled(min, max, bg, round);
    // Handles
    draw->AddCircle(ImVec2(c.x - w * 0.24f, c.y - h * 0.08f), w * 0.11f, cup, 0, std::max(1.5f, w * 0.045f));
    draw->AddCircle(ImVec2(c.x + w * 0.24f, c.y - h * 0.08f), w * 0.11f, cup, 0, std::max(1.5f, w * 0.045f));
    // Cup bowl
    draw->AddRectFilled(ImVec2(c.x - w * 0.22f, c.y - h * 0.26f), ImVec2(c.x + w * 0.22f, c.y + h * 0.05f), cup,
                        w * 0.12f, ImDrawFlags_RoundCornersBottom);
    draw->AddRectFilled(ImVec2(c.x - w * 0.16f, c.y - h * 0.22f), ImVec2(c.x - w * 0.06f, c.y - h * 0.02f), hi,
                        w * 0.04f);
    // Stem + pedestal
    draw->AddRectFilled(ImVec2(c.x - w * 0.06f, c.y + h * 0.04f), ImVec2(c.x + w * 0.06f, c.y + h * 0.20f), cup);
    draw->AddRectFilled(ImVec2(c.x - w * 0.20f, c.y + h * 0.19f), ImVec2(c.x + w * 0.20f, c.y + h * 0.29f), cup,
                        w * 0.04f);
}

Shell::Shell(SDL_Renderer* renderer, ShellOptions options)
    : renderer_(renderer),
      options_(std::move(options)),
      library_(options_.local_root),
      metadata_(options_.local_root, options_.enable_network),
      ra_(options_.local_root, "gopher64/" + options_.version + " rcheevos/12.4", options_.enable_network),
      start_ticks_(SDL_GetTicks()) {
    std::snprintf(ra_user_buf_, sizeof(ra_user_buf_), "%s", ra_.settings().username.c_str());
    const auto& root = options_.assets_root;
    background_ = load(root / L"background.png");
    sidebar_ = load(root / L"sidebar.png");
    mascot_ = load(root / L"gopher-mascot.png");
    wordmark_ = load(root / L"gopher-text.png");
    resume_icon_ = load(root / L"icons" / L"resume-button.png");
    for (int i = 0; i < 4; ++i) player_icons_[i] = load(root / L"icons" / (L"player-" + std::to_wstring(i + 1) + L".png"));
    static const wchar_t* const kNetplayIcons[] = {L"create", L"join", L"pick", L"invite", L"play", L"knock", L"search", L"closed"};
    for (int i = 0; i < 8; ++i) netplay_icons_[i] = load(root / L"netplay" / (std::wstring(kNetplayIcons[i]) + L".png"));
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
    {
        std::ifstream fps_file(options_.local_root / L"shell-fps.txt");
        int v = 1;
        if (fps_file >> v) show_fps_ = (v != 0);
        SetEnvironmentVariableW(L"G64_SHOW_FPS", show_fps_ ? L"1" : L"0");
    }
    {
        std::ifstream sfx_file(options_.local_root / L"shell-sfx.txt");
        int v = 1;
        if (sfx_file >> v) sfx_enabled_ = (v != 0);
        sfx_.set_enabled(sfx_enabled_);
    }
    ImGui::GetStyle().Colors[ImGuiCol_NavCursor] = ImVec4(0, 0, 0, 0);  // widgets draw their own focus
    std::error_code welcome_error;
    if (library_.folders().empty() && !options_.can_resume &&
        !std::filesystem::exists(options_.local_root / L"shell-welcome.txt", welcome_error))
        open_welcome();
    netplay_init();
}

Shell::~Shell() {
    auto destroy = [](Texture& texture) {
        if (texture.texture) SDL_DestroyTexture(texture.texture);
        texture.texture = nullptr;
    };
    destroy(background_);
    destroy(sidebar_);
    destroy(mascot_);
    destroy(resume_icon_);
    destroy(wordmark_);
    for (auto& entry : tela_) destroy(entry.second);
    for (auto& icon : icons_) destroy(icon);
    for (auto& icon : player_icons_) destroy(icon);
    for (auto& icon : netplay_icons_) destroy(icon);
    for (auto& entry : covers_) destroy(entry.second);
    for (auto& entry : badges_) destroy(entry.second);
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

const Shell::Texture& Shell::badge(const std::string& key, const std::string& url) {
    static const Texture none;
    if (key.empty()) return none;
    auto found = badges_.find(key);
    if (found != badges_.end()) return found->second;
    const auto path = ra_.resolve_or_queue_badge(key, url);
    if (path.empty()) return badges_.emplace(key, Texture{}).first->second;
    if (covers_loaded_this_frame_ >= 6) return none;
    ++covers_loaded_this_frame_;
    Texture texture = load(path);
    return badges_.emplace(key, texture).first->second;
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
        const ImVec2 tsz = rich_text_size(font_, fsz, t.text.c_str(), max_text_w);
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
        rich_text(draw, font_, fsz, ImVec2(p0.x + 18.0f * scale_, p0.y + pad_y), rgba(255, 255, 255, alpha),
                  t.text.c_str(), max_text_w);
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
    const uint64_t rgen = ra_.generation();
    if (rgen != ra_generation_) {
        ra_generation_ = rgen;
        for (const std::string& key : ra_.take_updated_badge_keys()) {
            auto it = badges_.find(key);
            if (it != badges_.end()) {
                if (it->second.texture) SDL_DestroyTexture(it->second.texture);
                badges_.erase(it);
            }
        }
    }

    if (options_.splash_only) {
        constexpr float kSplashFadeEnd = 5.65f;
        if (!intro_started_) {
            intro_started_ = true;
            intro_time_ = 0.0f;
        } else {
            intro_time_ += std::clamp(io.DeltaTime, 0.0f, 1.0f / 30.0f);
        }
        const float t = intro_time_;
        if (t >= kBlackHoldEnd && !intro_chime_played_) {
            intro_chime_played_ = true;
            sfx_.play(Sfx::Intro);
        }
        if (t >= kSplashFadeEnd) {
            splash_done_ = true;
        } else if (t >= 0.15f && skip_pressed()) {
            splash_done_ = true;
            sfx_.stop_all();
        }
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        draw->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 255));
        if (!splash_done_) {
            if (t >= kBlackHoldEnd && t < kCrossEnd) {
                const float fade_in = ease_in_out(phase(t, kBlackHoldEnd, kFadeInEnd));
                const float cross = ease_in_out(phase(t, kPoseHoldEnd, kCrossEnd));
                const float spin = ease_in_out(phase(t, kBlackHoldEnd, kSpinEnd));
                const float zoom = 0.72f + 0.28f * ease_in_out(phase(t, kBlackHoldEnd, kFadeInEnd + 0.35f));
                const float pitch = kLogoFrontPitch + 0.14f * (1.0f - spin);
                draw_n_logo(draw, at(960, 540), 560.0f * scale_ * zoom, kLogoFrontYaw - 2.0f * kPi * (1.0f - spin),
                            pitch, IM_COL32(0, 0, 0, 255), 1.0f - fade_in * (1.0f - cross));
            }
            if (t >= kPoseHoldEnd && t < kSplashFadeEnd) {
                const float fade_in = ease_in_out(phase(t, kPoseHoldEnd, kCrossEnd));
                const float fade_out = 1.0f - ease_in_out(phase(t, kGuiBegin, kSplashFadeEnd));
                const float alpha = fade_in * fade_out;
                const float pop = 0.94f + 0.06f * ease_out(phase(t, kPoseHoldEnd, kCrossEnd));
                auto scale_rect = [](Rect r, float k) -> Rect {
                    const float cx = r.x + r.w * 0.5f;
                    const float cy = r.y + r.h * 0.5f;
                    return {cx - r.w * k * 0.5f, cy - r.h * k * 0.5f, r.w * k, r.h * k};
                };
                auto piece = [&](const Texture& texture, Rect rect) {
                    if (!texture.texture) return;
                    const Rect r = scale_rect(rect, pop);
                    draw->AddImage(texture_id(texture.texture), at(r.x, r.y), at(r.x + r.w, r.y + r.h), ImVec2(0, 0),
                                   ImVec2(1, 1), rgba(255, 255, 255, alpha));
                };
                piece(mascot_, kMascotBig);
                piece(wordmark_, kWordmarkBig);
            }
        } else if (!status.empty() && font_) {
            const float sz = 28.0f * scale_;
            const ImVec2 extent = font_->CalcTextSizeA(sz, FLT_MAX, 0.0f, status.c_str());
            draw->AddText(font_, sz, ImVec2((io.DisplaySize.x - extent.x) * 0.5f, io.DisplaySize.y * 0.5f - extent.y * 0.5f),
                          rgba(220, 228, 245, 0.85f), status.c_str());
        }
        return Action::None;
    }

    float t = kIntroEnd;
    if (options_.intro) {
        if (!intro_started_) {
            // Anchor on the first rendered frame so texture/font setup & UWP splash fade-out
            // never cause the intro to jump mid-spin on frame 0.
            intro_started_ = true;
            intro_time_ = 0.0f;
            suppress_move_sfx_ = true;
        } else {
            // Clamp delta time so any early frame hitch cannot teleport the 3D N.
            intro_time_ += std::clamp(io.DeltaTime, 0.0f, 1.0f / 30.0f);
        }
        t = intro_time_;
        if (t >= kBlackHoldEnd && !intro_chime_played_) {
            intro_chime_played_ = true;
            sfx_.play(Sfx::Intro);
        }
        if (t >= kIntroEnd) {
            options_.intro = false;
            t = kIntroEnd;
            suppress_move_sfx_ = true;
        } else if (t >= 0.15f && skip_pressed()) {
            options_.intro = false;
            t = kIntroEnd;
            sfx_.stop_all();
            sfx_.play(Sfx::Confirm);
            suppress_move_sfx_ = true;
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
        const ImGuiID nav_id = GImGui ? GImGui->NavId : 0;
        if (nav_id != 0 && nav_id != last_nav_id_) {
            if (!suppress_move_sfx_ && last_nav_id_ != 0) sfx_.play(Sfx::Move);
            last_nav_id_ = nav_id;
        }
        suppress_move_sfx_ = false;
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
            const ToastKind k = classify(status);
            show_toast(status, k);
            if (k == ToastKind::Error) sfx_.play(Sfx::Error);
        }
        if (!notice_.empty() && notice_ != last_notice_toast_) {
            last_notice_toast_ = notice_;
            const ToastKind k = classify(notice_);
            show_toast(notice_, k);
            if (k == ToastKind::Error) sfx_.play(Sfx::Error);
        }
        draw_toasts();
    }
    if (t < kIntroEnd) draw_intro(t);
    return action;
}

void Shell::draw_intro(float t) {
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float curtain_alpha = 1.0f - ease_in_out(phase(t, kGuiBegin, kGuiEnd));
    draw->AddRectFilled(ImVec2(0, 0), display, rgba(0, 0, 0, curtain_alpha));
    if (t >= kBlackHoldEnd && t < kCrossEnd) {
        const float fade_in = ease_in_out(phase(t, kBlackHoldEnd, kFadeInEnd));
        const float cross = ease_in_out(phase(t, kPoseHoldEnd, kCrossEnd));
        const float spin = ease_in_out(phase(t, kBlackHoldEnd, kSpinEnd));
        const float zoom = 0.72f + 0.28f * ease_in_out(phase(t, kBlackHoldEnd, kFadeInEnd + 0.35f));
        const float pitch = kLogoFrontPitch + 0.14f * (1.0f - spin);
        // One full graceful turn that ramps smoothly out of darkness and settles into the classic N64 pose.
        draw_n_logo(draw, at(960, 540), 560.0f * scale_ * zoom, kLogoFrontYaw - 2.0f * kPi * (1.0f - spin),
                    pitch, IM_COL32(0, 0, 0, 255), 1.0f - fade_in * (1.0f - cross));
    }
    if (t >= kPoseHoldEnd && t < kSlideEnd) {
        const float alpha = ease_in_out(phase(t, kPoseHoldEnd, kCrossEnd));
        const float pop = 0.94f + 0.06f * ease_out(phase(t, kPoseHoldEnd, kCrossEnd));
        const float slide = ease_in_out(phase(t, kGuiEnd, kSlideEnd));
        auto scale_rect = [](Rect r, float k) -> Rect {
            const float cx = r.x + r.w * 0.5f;
            const float cy = r.y + r.h * 0.5f;
            return {cx - r.w * k * 0.5f, cy - r.h * k * 0.5f, r.w * k, r.h * k};
        };
        auto piece = [&](const Texture& texture, Rect from, Rect to) {
            if (!texture.texture) return;
            const Rect r = lerp(scale_rect(from, pop), to, slide);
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
    const bool osk_open = (osk_target_ != OskTarget::None);
    const bool lock_sidebar = osk_open || welcome_active_ || netplay_in_room();
    if (lock_sidebar) ImGui::BeginDisabled(true);
    Action action = draw_sidebar(reveal, busy || lock_sidebar);
    if (lock_sidebar && !osk_open) ImGui::EndDisabled();
    const Action games = draw_games(reveal, busy || osk_open);
    if (osk_open) ImGui::EndDisabled();
    if (action == Action::None) action = games;
    if (osk_open) draw_osk();
    if (const Action netplay = update_netplay(busy); action == Action::None) action = netplay;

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
    } else if (const size_t ra_rem = ra_.pending_count(); ra_rem > 0) {
        const std::string msg = "Syncing RetroAchievements (" + std::to_string(ra_rem) + " remaining)...";
        line = line.empty() ? msg : line + "  -  " + msg;
    }
    if (!line.empty()) {
        draw->AddText(font_, 26.0f * scale_, at(456, 1036), rgba(40, 52, 80, phase(t, kSlideEnd, kIntroEnd)),
                      line.c_str());
    }
    // Browser, GameDetails, GameTrophies, Welcome, Netplay, and OSK handle B themselves.
    if (!osk_open && page_ != Page::Games && page_ != Page::Browser && page_ != Page::GameDetails &&
        page_ != Page::GameTrophies && page_ != Page::Welcome && page_ != Page::Netplay &&
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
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
    const int resume_offset = options_.can_resume ? 1 : 0;
    const int total = kMenuCount + resume_offset;
    menu_focus_ = std::clamp(menu_focus_, 0, total - 1);
    auto row_enabled = [&](int row) -> bool {
        return (options_.can_resume && row == 0) ? true : kMenu[row - resume_offset].enabled;
    };
    // Up and Down never leave a page for the sidebar: only Left does, or a page with nothing to focus.
    const ImGuiContext& nav = *ImGui::GetCurrentContext();
    const bool reachable = menu_focused_ || menu_focus_pending_ || focus_pending_ || !nav.NavId || nav.NavMoveDir == ImGuiDir_Left;
    menu_focused_ = false;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, !reachable);
    static constexpr MenuItem kResumeItem{"Resume", nullptr, Action::Resume, 0, true, false};
    for (int row = 0; row < total; ++row) {
        const bool is_resume = options_.can_resume && row == 0;
        const MenuItem& item = is_resume ? kResumeItem : kMenu[row - resume_offset];
        const float alpha = phase(t, kSlideEnd + row * 0.05f, kSlideEnd + 0.3f + row * 0.05f) * (item.enabled ? 1.0f : 0.45f);
        const float top = options_.can_resume ? (356.0f + row * 59.0f) : (396.0f + row * 62.0f);
        ImGui::SetCursorScreenPos(at(22, top));
        ImGui::PushID(row);
        ImGui::BeginDisabled(!item.enabled);
        const bool pressed = ImGui::InvisibleButton("##menu", ImVec2(270 * scale_, 54 * scale_), kNav);
        ImGui::EndDisabled();
        if (focus_pending_ && !welcome_active_ && t >= kIntroEnd && row == 0 && (is_resume || page_ != Page::Games || games_.empty())) {
            focus_last_item();
            focus_pending_ = false;
        }
        if (menu_focus_pending_ && row == menu_focus_) {
            focus_last_item();
            menu_focus_pending_ = false;
        }
        menu_focused_ |= ImGui::IsItemFocused();
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        if (!moved_this_frame && ImGui::IsItemFocused() && item.enabled) {
            menu_focus_ = row;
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
                for (int next = row - 1; next >= 0; --next) {
                    if (row_enabled(next)) { menu_focus_ = next; menu_focus_pending_ = true; moved_this_frame = true; break; }
                }
            } else if (down) {
                for (int next = row + 1; next < total; ++next) {
                    if (row_enabled(next)) { menu_focus_ = next; menu_focus_pending_ = true; moved_this_frame = true; break; }
                }
            } else if (right) {
                if (page_ == Page::Games && !games_.empty()) { game_focus_pending_ = true; moved_this_frame = true; }
                else if (page_ != Page::Games) { page_focus_pending_ = true; moved_this_frame = true; }
            }
        }
        ImGui::PopID();
        if (focused && item.enabled) {
            draw->AddRectFilled(at(22, top), at(292, top + 54), rgba(255, 255, 255, 0.28f * alpha), 10.0f * scale_);
            draw->AddRect(at(22, top), at(292, top + 54), rgba(255, 255, 255, 0.85f * alpha), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const Texture& icon = is_resume ? resume_icon_ : icons_[row - resume_offset];
        if (icon.texture) {
            const float h = 48.0f, w = h * icon.width / icon.height;
            draw->AddImage(texture_id(icon.texture), at(64 - w * 0.5f, top + 3), at(64 + w * 0.5f, top + 3 + h),
                           ImVec2(0, 0), ImVec2(1, 1), rgba(255, 255, 255, alpha));
        }
        const float shift = focused && item.enabled ? 6.0f : 0.0f;
        draw->AddText(ui_font_, 40.0f * scale_, at(107 + shift, top + 8), rgba(110, 24, 30, 0.8f * alpha), item.label);
        draw->AddText(ui_font_, 40.0f * scale_, at(105 + shift, top + 5), rgba(255, 255, 255, alpha), item.label);
        if (pressed && !busy && item.enabled) {
            settings_.clear();  // re-read config.json on every page visit
            editing_description_ = false;
            suppress_move_sfx_ = true;
            if (item.action == Action::Resume) sfx_.play(Sfx::Launch);
            else if (item.action == Action::Quit) sfx_.play(Sfx::Back);
            else sfx_.play(Sfx::Confirm);
            if (item.action != Action::None) action = item.action;
            else if (static_cast<Page>(item.page) == Page::Browser)
                open_browser(item.add_mode ? BrowserMode::AddFolder : BrowserMode::OpenRom);
            else if (static_cast<Page>(item.page) == Page::Cheats)
                open_cheats();
            else if (static_cast<Page>(item.page) == Page::RetroAchievements)
                open_ra_page();
            else if (static_cast<Page>(item.page) == Page::Netplay)
                open_netplay();
            else {
                page_ = static_cast<Page>(item.page);
                if (page_ == Page::About) about_open_ticks_ = SDL_GetTicks();
                page_focus_pending_ = true;
            }
        }
    }
    ImGui::PopItemFlag();
    return action;
}

Action Shell::draw_games(float t, bool busy) {
    if (page_ == Page::Browser) return draw_browser(busy);
    if (page_ == Page::GameDetails) return draw_game_details(busy);
    if (page_ == Page::Welcome) {
        if (t >= kIntroEnd) draw_welcome(busy);
        return Action::None;
    }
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
        const ImGuiIO& grid_io = ImGui::GetIO();
        const bool mouse_moved = (std::fabs(grid_io.MouseDelta.x) + std::fabs(grid_io.MouseDelta.y)) > 0.5f;
        if (mouse_moved && ImGui::IsItemHovered() && !ImGui::IsItemFocused() && !grid_moved_this_frame) {
            focus_last_item();
            selected_game_ = i;
        }
        const bool nav_focused = ImGui::IsItemFocused() && (!grid_moved_this_frame || i == selected_game_);
        const bool focused = nav_focused;
        if (nav_focused && !grid_moved_this_frame && i != nav_focused_game_) {
            nav_focused_game_ = i;
            if (row < grid_top_row_) grid_top_row_ = row;
            else if (row > grid_top_row_ + 1) grid_top_row_ = std::min(max_top_row, row - 1);
        }
        if (focused) {
            if (!grid_moved_this_frame && !game_focus_pending_) selected_game_ = i;
            any_tile_focused = true;
            metadata_.request_scrape(game);
            ra_.request_game(game);
        }
        ImGui::PopID();
        ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        const float round = 8.0f * scale_;
        if (focused) {
            const float grow = 8.0f * scale_;
            min = ImVec2(min.x - grow, min.y - grow);
            max = ImVec2(max.x + grow, max.y + grow);
            const float pulse = 0.5f + 0.5f * std::sin(SDL_GetTicks() / 1000.0f * 3.6f);
            // Concentric back-to-front layers keep 100% of [min, max] uncropped at every corner:
            // soft golden breathing halo -> drop shadow -> dark navy contrast rim -> solid N64-yellow frame -> dark inner backing.
            draw->AddRectFilled(ImVec2(min.x - 12 * scale_, min.y - 12 * scale_),
                                ImVec2(max.x + 12 * scale_, max.y + 12 * scale_),
                                rgba(248, 184, 0, (0.14f + 0.14f * pulse) * alpha), round + 12 * scale_);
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
            sfx_.play(Sfx::Launch);
            suppress_move_sfx_ = true;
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

    // Subtle library count & scroll row badge above the top-right edge of the grid.
    if (!games_.empty()) {
        const float badge_alpha = phase(t, kSlideEnd + 0.25f, kIntroEnd);
        if (badge_alpha > 0.01f) {
            ImDrawList* page_draw = ImGui::GetWindowDrawList();
            const int cur_row = static_cast<int>(selected_game_ / kColumns) + 1;
            std::string lib_info = std::to_string(games_.size()) + (games_.size() == 1 ? " Game" : " Games");
            if (total_rows > 2) {
                lib_info += "  |  Row " + std::to_string(cur_row) + " / " + std::to_string(total_rows);
            }
            const float fsz = 23.0f * scale_;
            const ImVec2 tsz = font_->CalcTextSizeA(fsz, FLT_MAX, 0.0f, lib_info.c_str());
            const float pw = tsz.x / scale_ + 26.0f;
            const float px1 = kGridX + kGridW - 24.0f;
            const float px0 = px1 - pw;
            page_draw->AddRectFilled(at(px0, 26.0f), at(px1, 58.0f), rgba(255, 255, 255, 0.72f * badge_alpha),
                                     10.0f * scale_);
            page_draw->AddRect(at(px0, 26.0f), at(px1, 58.0f), rgba(40, 52, 80, 0.22f * badge_alpha), 10.0f * scale_,
                               0, 1.5f * scale_);
            page_draw->AddText(font_, fsz, at(px0 + 13.0f, 30.0f), rgba(40, 52, 80, 0.88f * badge_alpha),
                               lib_info.c_str());
        }
    }

    // Game Details Card below the grid.
    if (!games_.empty() && selected_game_ < games_.size()) {
        const float card_alpha = phase(t, kSlideEnd + 0.35f, kIntroEnd);
        draw_details_card(games_[selected_game_], card_alpha);
        if (!busy && any_tile_focused) {
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) || ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
                sfx_.play(Sfx::Confirm);
                suppress_move_sfx_ = true;
                open_game_details(selected_game_);
            } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
                sfx_.play(Sfx::Toggle);
                metadata_.request_scrape(games_[selected_game_], true);
                ra_.request_game(games_[selected_game_], true);
                notice_ = "Refreshing metadata & trophies for " + games_[selected_game_].title + "...";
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
    const bool fetching = metadata_.is_scraping(metadata_key(game));
    const std::string title = !meta.display_title.empty() ? meta.display_title : clean_game_title(game.title);
    const std::string shown_title = title.empty() ? game.title : title;

    // Developer & Genre compact block below the cover thumbnail (uses the open space cleanly).
    if (!meta.developer.empty() || !meta.genre.empty()) {
        draw->PushClipRect(at(464, 896), at(684, 962), true);
        float iy = 898.0f;
        if (!meta.developer.empty()) {
            draw->AddText(ui_font_, 21.0f * scale_, at(464, iy), rgba(40, 52, 80, 0.88f * alpha),
                          meta.developer.c_str());
            iy += 26.0f;
        }
        if (!meta.genre.empty()) {
            draw->AddText(font_, 21.0f * scale_, at(464, iy), rgba(0, 55, 165, 0.82f * alpha), meta.genre.c_str());
        }
        draw->PopClipRect();
    }

    // Title (contm UI font)
    draw->AddText(ui_font_, 38.0f * scale_, at(708, 728), rgba(40, 52, 80, alpha), shown_title.c_str(), nullptr,
                  1004.0f * scale_);

    // Metadata pills row: Region/ID, Year, Players, Star Rating, Trophies, Scraping status.
    float pill_x = 708.0f;
    const float pill_y = 778.0f;
    constexpr float kMaxPillRight = 1720.0f;
    auto draw_pill = [&](const std::string& label, int r, int g, int b) {
        const ImVec2 sz = font_->CalcTextSizeA(24.0f * scale_, FLT_MAX, 0.0f, label.c_str());
        const float w_canvas = sz.x / scale_ + 22.0f;
        if (pill_x + w_canvas > kMaxPillRight) return;
        draw->AddRectFilled(at(pill_x, pill_y), at(pill_x + w_canvas, pill_y + 34.0f), rgba(r, g, b, 0.14f * alpha),
                            8.0f * scale_);
        draw->AddRect(at(pill_x, pill_y), at(pill_x + w_canvas, pill_y + 34.0f), rgba(r, g, b, 0.52f * alpha),
                      8.0f * scale_, 0, 1.5f * scale_);
        draw->AddText(font_, 24.0f * scale_, at(pill_x + 11.0f, pill_y + 4.5f), rgba(r, g, b, alpha), label.c_str());
        pill_x += w_canvas + 10.0f;
    };

    if (!game.region.empty() || !game.cart_id.empty()) {
        std::string tag = game.region;
        if (!game.cart_id.empty()) tag += (tag.empty() ? "" : " - ") + game.cart_id;
        draw_pill(tag, 0, 55, 165);
    }
    if (!meta.release_year.empty()) {
        draw_pill(meta.release_year, 88, 52, 165);
    }
    const std::string players_label =
        (meta.players > 0) ? format_players(meta.players) : (fetching ? "Players: ..." : "Players: Not set");
    draw_pill(players_label, 16, 120, 48);

    if (meta.rating > 0) {
        char score_buf[16];
        std::snprintf(score_buf, sizeof(score_buf), "%.1f", meta.rating * 0.5f);
        const float star_r_canvas = 9.0f;
        const float stars_w_canvas = star_r_canvas * (2.25f * 4.0f + 2.0f);
        const ImVec2 num_sz = font_->CalcTextSizeA(24.0f * scale_, FLT_MAX, 0.0f, score_buf);
        const float w_canvas = 11.0f + stars_w_canvas + 8.0f + num_sz.x / scale_ + 11.0f;
        if (pill_x + w_canvas <= kMaxPillRight) {
            draw->AddRectFilled(at(pill_x, pill_y), at(pill_x + w_canvas, pill_y + 34.0f),
                                rgba(196, 128, 0, 0.14f * alpha), 8.0f * scale_);
            draw->AddRect(at(pill_x, pill_y), at(pill_x + w_canvas, pill_y + 34.0f), rgba(196, 128, 0, 0.55f * alpha),
                          8.0f * scale_, 0, 1.5f * scale_);
            draw_rating_stars(draw, at(pill_x + 11.0f, pill_y + 8.0f), star_r_canvas * scale_, meta.rating, alpha);
            draw->AddText(font_, 24.0f * scale_, at(pill_x + 11.0f + stars_w_canvas + 8.0f, pill_y + 4.5f),
                          rgba(176, 112, 0, alpha), score_buf);
            pill_x += w_canvas + 10.0f;
        }
    } else {
        draw_pill(fetching ? "Rating: ..." : "Rating: Not rated", 90, 100, 120);
    }

    const RAGameData ra_game = ra_.get_game(game);
    if (ra_game.status == RAGameData::Status::Ready && ra_game.total_count() > 0) {
        const uint32_t u = ra_game.unlocked_count(), tot = ra_game.total_count();
        if (u == tot && ra_game.hardcore_count() == tot) {
            draw_pill("Mastered: " + std::to_string(u) + "/" + std::to_string(tot), 198, 134, 0);
        } else {
            draw_pill("Trophies: " + std::to_string(u) + "/" + std::to_string(tot), 184, 118, 0);
        }
    } else if (ra_.is_busy_for(game)) {
        draw_pill("Trophies: Syncing...", 184, 118, 0);
    }
    if (fetching) draw_pill("Fetching...", 232, 80, 24);

    // Description with smooth vertical marquee + on-demand R-stick scrolling.
    const std::string desc =
        meta.description.empty()
            ? "No description yet. Press {Y} to view trophies, edit players, rating, description, or choose a cover."
            : meta.description;
    const std::string desc_key = metadata_key(game);
    if (desc_key != desc_scroll_key_) {
        desc_scroll_key_ = desc_key;
        desc_scroll_y_ = 0.0f;
        desc_scroll_pause_ = 2.0f;
        desc_scroll_dir_ = 1;
        desc_manual_hold_ = 0.0f;
    }
    const ImVec2 desc_min = at(708, 822);
    const ImVec2 desc_max = at(1716, 964);
    const float desc_wrap_w = 1004.0f * scale_;
    const float desc_font_sz = 26.0f * scale_;
    const ImVec2 desc_sz = rich_text_size(font_, desc_font_sz, desc.c_str(), desc_wrap_w);
    const float view_h_canvas = (desc_max.y - desc_min.y) / scale_;
    const float max_scroll = std::max(0.0f, desc_sz.y / scale_ - view_h_canvas + 8.0f);
    if (max_scroll > 1.0f) {
        const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
        const float r_down = ImGui::GetKeyData(ImGuiKey_GamepadRStickDown)->AnalogValue;
        const float r_up = ImGui::GetKeyData(ImGuiKey_GamepadRStickUp)->AnalogValue;
        const float r_axis = r_down - r_up;
        if (std::fabs(r_axis) > 0.15f) {
            desc_scroll_y_ = std::clamp(desc_scroll_y_ + r_axis * 220.0f * dt, 0.0f, max_scroll);
            desc_manual_hold_ = 3.0f;
        } else if (desc_manual_hold_ > 0.0f) {
            desc_manual_hold_ = std::max(0.0f, desc_manual_hold_ - dt);
        } else if (desc_scroll_pause_ > 0.0f) {
            desc_scroll_pause_ = std::max(0.0f, desc_scroll_pause_ - dt);
        } else {
            desc_scroll_y_ += static_cast<float>(desc_scroll_dir_) * 24.0f * dt;
            if (desc_scroll_y_ >= max_scroll) {
                desc_scroll_y_ = max_scroll;
                desc_scroll_dir_ = -1;
                desc_scroll_pause_ = 2.0f;
            } else if (desc_scroll_y_ <= 0.0f) {
                desc_scroll_y_ = 0.0f;
                desc_scroll_dir_ = 1;
                desc_scroll_pause_ = 2.0f;
            }
        }
        // Subtle vertical scrollbar indicator on the right edge of the description box.
        const float track_h = desc_max.y - desc_min.y;
        const float thumb_h = std::max(18.0f * scale_, track_h * (view_h_canvas / (view_h_canvas + max_scroll)));
        const float thumb_y = desc_min.y + (track_h - thumb_h) * (desc_scroll_y_ / max_scroll);
        draw->AddRectFilled(at(1722, 824), at(1726, 962), rgba(40, 52, 80, 0.14f * alpha), 2.0f * scale_);
        draw->AddRectFilled(ImVec2(at(1722, 0).x, thumb_y), ImVec2(at(1726, 0).x, thumb_y + thumb_h),
                            rgba(40, 52, 80, 0.45f * alpha), 2.0f * scale_);
    } else {
        desc_scroll_y_ = 0.0f;
    }
    draw->PushClipRect(desc_min, desc_max, true);
    rich_text(draw, font_, desc_font_sz, at(708, 824.0f - desc_scroll_y_),
              meta.description.empty() ? rgba(40, 52, 80, 0.55f * alpha) : rgba(40, 52, 80, 0.9f * alpha),
              desc.c_str(), desc_wrap_w);
    draw->PopClipRect();

    // Footer controls hint with Xbox button glyphs.
    draw_hint_bar(draw, font_, at(464, 974), scale_, alpha,
                  {{PadBtn::A, "Play"}, {PadBtn::Y, "Details & Trophies"}, {PadBtn::X, "Refresh"}});
    if (max_scroll > 1.0f) {
        const char* rs_hint = "{RS} Scroll Description";
        const ImVec2 rsz = rich_text_size(font_, 22.0f * scale_, rs_hint);
        rich_text(draw, font_, 22.0f * scale_, ImVec2(at(1726, 0).x - rsz.x, at(0, 978).y),
                  rgba(40, 52, 80, 0.65f * alpha), rs_hint);
    }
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
    std::string sub;
    if (!meta.release_year.empty()) sub += meta.release_year;
    if (!meta.developer.empty()) sub += (sub.empty() ? "" : "  |  ") + meta.developer;
    if (!meta.genre.empty()) sub += (sub.empty() ? "" : "  |  ") + meta.genre;
    if (!game.region.empty()) sub += (sub.empty() ? "" : "  |  ") + game.region;
    if (!game.cart_id.empty()) sub += (sub.empty() ? "" : "  |  ID: ") + game.cart_id;
    if (sub.empty()) sub = game.title;
    draw->AddText(font_, 24.0f * scale_, at(700, 268), rgba(40, 52, 80, 0.72f), sub.c_str(), nullptr, 1040.0f * scale_);
    if (!meta.custom_cover.empty()) {
        draw->AddText(font_, 24.0f * scale_, at(700, 302), rgba(16, 120, 48, 1.0f),
                      ("Custom cover: " + meta.custom_cover).c_str());
    } else if (meta.rating > 0) {
        draw_rating_stars(draw, at(700, 304), 10.0f * scale_, meta.rating, 1.0f);
        draw->AddText(font_, 24.0f * scale_, at(818, 301), rgba(176, 112, 0, 1.0f), format_rating(meta.rating).c_str());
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
            sfx_.play(Sfx::Confirm);
            suppress_move_sfx_ = true;
            metadata_.set_user_metadata(game, meta.players, meta.rating, desc_buf_);
            editing_description_ = false;
            page_focus_pending_ = true;
            notice_ = "Description saved.";
        }
        ImGui::SameLine(0, 24 * scale_);
        if (ImGui::Button("Cancel", ImVec2(220 * scale_, 58 * scale_))) {
            sfx_.play(Sfx::Back);
            suppress_move_sfx_ = true;
            std::snprintf(desc_buf_, sizeof(desc_buf_), "%s", meta.description.c_str());
            editing_description_ = false;
            page_focus_pending_ = true;
        }
        ImGui::PopFont();
        draw->AddText(font_, 24.0f * scale_, at(496, 844), rgba(40, 52, 80, 0.6f),
                      "Type or use on-screen keyboard, then select Save Description");
        return Action::None;
    }

    ImGui::SetCursorScreenPos(at(480, 348));
    ImGui::BeginChild("##game_details", ImVec2(1266 * scale_, 482 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* list = ImGui::GetWindowDrawList();

    auto draw_row = [&](int id_idx, const char* label, const std::string& value, bool step_enabled, bool enabled,
                        int& step_out) -> bool {
        step_out = 0;
        ImGui::PushID(id_idx);
        ImGui::BeginDisabled(!enabled);
        const bool pressed = ImGui::InvisibleButton("##gdrow", ImVec2(1230 * scale_, 49 * scale_), kNav);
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
        const float ty = min.y + 8 * scale_;
        list->AddText(ui_font_, 30.0f * scale_, ImVec2(min.x + 24 * scale_, ty),
                      enabled ? rgba(40, 52, 80, 1.0f) : rgba(40, 52, 80, 0.35f), label);
        if (!value.empty()) {
            const float w = rich_text_size(font_, 28.0f * scale_, value.c_str()).x;
            rich_text(list, font_, 28.0f * scale_, ImVec2(max.x - 24 * scale_ - w, ty + 2 * scale_),
                          enabled ? rgba(232, 32, 24, 1.0f) : rgba(40, 52, 80, 0.35f), value.c_str());
        }
        return pressed && enabled && !busy;
    };

    int step = 0;
    // Row 0: Trophies & Achievements for this game
    const RAGameData ra_game = ra_.get_game(game);
    const RAUserProfile ra_prof = ra_.profile();
    std::string ra_summary = "View trophy list & badges  >";
    if (ra_.is_busy_for(game)) {
        ra_summary = "Syncing trophies...";
    } else if (ra_game.status == RAGameData::Status::Ready && ra_game.total_count() > 0) {
        ra_summary = std::to_string(ra_game.unlocked_count()) + " / " + std::to_string(ra_game.total_count()) +
                     " Unlocked (" + std::to_string(ra_game.unlocked_points()) + " / " +
                     std::to_string(ra_game.total_points()) + " pts)  >";
    } else if (ra_game.status == RAGameData::Status::NoSet) {
        ra_summary = "No official RA set";
    } else if (!ra_prof.logged_in) {
        ra_summary = "Sign in to view trophies  >";
    }
    if (draw_row(0, "Trophies & Achievements", ra_summary, false, true, step)) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        open_game_trophies(selected_game_);
    }

    // Row 1: Players (0..4)
    if (draw_row(1, "Players", "<  " + format_players(meta.players) + "  >", true, true, step)) step = 1;
    if (step != 0 && !busy) {
        sfx_.play(Sfx::Toggle);
        const int next = (meta.players + 5 + step) % 5;
        metadata_.set_user_metadata(game, next, meta.rating, meta.description);
        meta.players = next;
    }

    // Row 2: Rating (0..10 in 0.5 star steps)
    if (draw_row(2, "Rating", "<  " + format_rating(meta.rating) + "  >", true, true, step)) step = 1;
    if (step != 0 && !busy) {
        sfx_.play(Sfx::Toggle);
        const int next = (meta.rating + 11 + step) % 11;
        metadata_.set_user_metadata(game, meta.players, next, meta.description);
        meta.rating = next;
    }

    // Row 3: Description
    std::string desc_preview = meta.description.empty() ? "(empty - press {A} to add)" : meta.description;
    if (desc_preview.size() > 42) desc_preview = desc_preview.substr(0, 39) + "...";
    if (draw_row(3, "Description", desc_preview, false, true, step)) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        std::snprintf(desc_buf_, sizeof(desc_buf_), "%s", meta.description.c_str());
        editing_description_ = true;
    }

    // Row 4: Choose Custom Cover
    if (draw_row(4, "Choose Custom Cover...", "Browse PNG / JPG / BMP", false, true, step)) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        open_browser(BrowserMode::PickCover);
    }

    // Row 5: Refresh Metadata, Cover & Trophies from online
    if (draw_row(5, "Download / Refresh Metadata & Trophies",
                 (metadata_.is_scraping(metadata_key(game)) || ra_.is_busy_for(game)) ? "Fetching..."
                                                                                       : "Libretro + RA + Wikipedia",
                 false, true, step)) {
        sfx_.play(Sfx::Toggle);
        metadata_.request_scrape(game, true);
        ra_.request_game(game, true);
        notice_ = "Refreshing metadata & trophies for " + game.title + "...";
    }

    // Row 6: Clear Custom Cover
    if (draw_row(6, "Clear Custom Cover", meta.custom_cover.empty() ? "Using auto cover" : "Revert to auto", false,
                 !meta.custom_cover.empty(), step)) {
        sfx_.play(Sfx::Confirm);
        metadata_.clear_custom_cover(game);
        clear_cover_cache();
        notice_ = "Custom cover cleared.";
    }

    // Row 7: Cheats for this game
    if (draw_row(7, "Cheats", "Configure GameShark codes", false, true, step)) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        open_cheats();
    }

    // Row 8: Play Game
    if (draw_row(8, "Play Game", "Launch now", false, true, step)) {
        sfx_.play(Sfx::Launch);
        suppress_move_sfx_ = true;
        launch_path_ = game.path;
        action = Action::Launch;
    }

    ImGui::EndChild();
    draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Select"}, {PadBtn::X, "Trophies"}, {PadBtn::B, "Back"}});

    if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        open_game_trophies(selected_game_);
    } else if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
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
const OptionRow kVideoRows[] = {
    {"Video", "Resolution", "/video/upscale", {{1, "1x"}, {2, "2x"}, {4, "4x"}, {8, "8x"}},
     "Sharper picture. 2x and above can slow down some games; 4x and 8x are the heaviest."},
    {"Video", "Scaling Filter", "/video/scaling_filter",
     {{0, "Nearest"}, {2, "Sharp Bilinear"}, {1, "Bilinear"}},
     "How the picture is enlarged: Nearest is sharp, Sharp Bilinear is balanced, Bilinear is soft."},
    {"Video", "Apply CRT shader", "/video/crt", kOnOff, "CRT-style scanlines on the game picture."},
    {"Video", "SSAA downscaling", "/video/ssaa", kOnOff, "Render at the upscaled resolution and scale it down: smoother edges."},
    {"Video", "Integer Scaling", "/video/integer_scaling", kOnOff, "Scale the picture by whole numbers only: sharp pixels, black borders."},
    {"Video", "Widescreen (stretch)", "/video/widescreen", kOnOff, "Stretch the 4:3 picture to 16:9."},
    {"Video", "VSync", "/video/vsync", kOnOff, "Present in step with the TV refresh."},
};
const OptionRow kEmulationRows[] = {
    {"Emulation", "Overclock N64 CPU", "/emulation/overclock", kOnOff, "Smoother frame rates in some games. May cause bugs."},
    {"Emulation", "Disable Expansion Pak", "/emulation/disable_expansion_pak", kOnOff, "Run with 4 MB of RAM, like a console without the Expansion Pak."},
    {"Emulation", "Enable Rewind", "/emulation/rewind", kOnOff, "Keep a rewind history while playing. Uses more memory."},
    {"Emulation", "Emulate UNFLoader", "/emulation/usb", kOnOff, "USB debug channel for homebrew (UNFLoader). Leave off for retail games."},
};
const char* const kPortHelp = "Connect a controller to this N64 port. Player 1 gets the first Xbox controller.";
const char* const kPakHelp = "Insert a Transfer Pak. Choose Game Boy ROM and save files below.";
const OptionRow kInputRows[] = {
    {"Controllers", "Analog Stick Deadzone", "/input/input_profiles/default/deadzone",
     {{0, "0%"}, {5, "5%"}, {10, "10%"}, {15, "15%"}, {20, "20%"}, {25, "25%"}, {30, "30%"}},
     "Ignore small thumbstick movements near center to prevent stick drift."},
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
}  // namespace

std::optional<int64_t> Shell::setting(const std::string& pointer) {
    auto found = settings_.find(pointer);
    if (found != settings_.end()) return found->second;
    int64_t value = 0;
    std::optional<int64_t> result;
    if (gopher64_uwp_config_get_int(pointer.c_str(), &value)) result = value;
    return settings_[pointer] = result;
}

std::string Shell::setting_str(const std::string& pointer) {
    auto found = settings_str_.find(pointer);
    if (found != settings_str_.end()) return found->second;
    std::string result;
    if (char* raw = gopher64_uwp_config_get_str(pointer.c_str())) {
        result = raw;
        gopher64_uwp_string_free(raw);
    }
    return settings_str_[pointer] = result;
}

void Shell::set_show_fps(bool enabled) {
    show_fps_ = enabled;
    SetEnvironmentVariableW(L"G64_SHOW_FPS", enabled ? L"1" : L"0");
    std::ofstream(options_.local_root / L"shell-fps.txt", std::ios::trunc) << (enabled ? 1 : 0);
}

void Shell::set_sfx_enabled(bool enabled) {
    sfx_enabled_ = enabled;
    sfx_.set_enabled(enabled);
    std::ofstream(options_.local_root / L"shell-sfx.txt", std::ios::trunc) << (enabled ? 1 : 0);
}

void Shell::draw_options(const OptionRow* rows, size_t count, bool busy, bool show_fps_row) {
    ImGui::SetCursorScreenPos(at(480, 290));
    ImGui::BeginChild("##options", ImVec2(1266 * scale_, 508 * scale_), ImGuiChildFlags_NavFlattened,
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
                sfx_.play(Sfx::Toggle);
                settings_[row.pointer] = row.values[next].first;
                notice_.clear();
            } else {
                notice_ = std::string("Cannot save ") + row.label + ": " + gopher64_uwp_last_error();
            }
        }
    }
    if (show_fps_row) {
        ImGui::PushID(900);
        const bool pressed = ImGui::InvisibleButton("##fps_row", ImVec2(1230 * scale_, 60 * scale_), kNav);
        const ImGuiID id = ImGui::GetItemID();
        ImGui::PopID();
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        int step = pressed ? 1 : 0;
        if (focused) {
            help = "Show live frames-per-second counter in the corner during gameplay.";
            for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, id);
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id))
                step = 1;
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const float text_y = min.y + 12 * scale_;
        draw->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 24 * scale_, text_y), kInk, "Show FPS OSD");
        const std::string shown = show_fps_ ? "<  On  >" : "<  Off  >";
        const float width = font_->CalcTextSizeA(32.0f * scale_, FLT_MAX, 0.0f, shown.c_str()).x;
        draw->AddText(font_, 32.0f * scale_, ImVec2(max.x - 24 * scale_ - width, text_y + 1 * scale_),
                      rgba(232, 32, 24, 1.0f), shown.c_str());
        if (step != 0 && !busy) {
            sfx_.play(Sfx::Toggle);
            set_show_fps(!show_fps_);
        }
    }
    ImGui::Dummy(ImVec2(1, 12 * scale_));
    ImGui::EndChild();
    ImDrawList* page = ImGui::GetWindowDrawList();
    draw_help(page, font_, at(500, 800), scale_, help);
    draw_hint_bar(page, font_, at(500, 846), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Toggle"}, {PadBtn::B, "Back"}});
}

void Shell::draw_library_system_tab(bool busy) {
    ImGui::SetCursorScreenPos(at(480, 290));
    ImGui::BeginChild("##lib_sys", ImVec2(1266 * scale_, 508 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const char* help = nullptr;

    auto draw_action_row = [&](int id_idx, const char* label, const std::string& val, const char* row_help,
                               bool danger) -> bool {
        ImGui::PushID(id_idx);
        const bool pressed = ImGui::InvisibleButton("##actrow", ImVec2(1230 * scale_, 60 * scale_), kNav);
        ImGui::PopID();
        if (page_focus_pending_ && id_idx == 0) {
            focus_last_item();
            page_focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        if (focused) help = row_help;
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const float ty = min.y + 12 * scale_;
        draw->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 24 * scale_, ty),
                      danger ? rgba(210, 32, 24, 1.0f) : kInk, label);
        const float w = font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, val.c_str()).x;
        draw->AddText(font_, 28.0f * scale_, ImVec2(max.x - 24 * scale_ - w, ty + 2 * scale_),
                      danger ? rgba(210, 32, 24, 0.9f) : rgba(0, 55, 165, 0.9f), val.c_str());
        return pressed && !busy;
    };

    const ImVec2 h0 = ImGui::GetCursorScreenPos();
    draw->AddText(ui_font_, 34.0f * scale_, ImVec2(h0.x + 8 * scale_, h0.y + 10 * scale_), rgba(232, 32, 24, 1.0f),
                  "Maintenance");
    ImGui::Dummy(ImVec2(1, 58 * scale_));

    if (draw_action_row(0, "Rescan ROM Folders", library_.scanning() ? "Scanning..." : "Scan now",
                        "Re-scan every configured ROM folder for newly added or removed games.", false)) {
        sfx_.play(Sfx::Confirm);
        library_.rescan();
        notice_ = "Rescanning ROM folders...";
    }
    {
        ImGui::PushID(90);
        const bool pressed = ImGui::InvisibleButton("##sfx_toggle", ImVec2(1230 * scale_, 60 * scale_), kNav);
        const ImGuiID id = ImGui::GetItemID();
        ImGui::PopID();
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        int step = pressed ? 1 : 0;
        if (focused) {
            help = "Play N64-inspired sound effects when navigating menus and pressing buttons.";
            for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, id);
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id))
                step = 1;
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const float ty = min.y + 12 * scale_;
        draw->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 24 * scale_, ty), kInk, "Menu Sound Effects");
        const std::string shown = sfx_enabled_ ? "<  On  >" : "<  Off  >";
        const float w = font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, shown.c_str()).x;
        draw->AddText(font_, 28.0f * scale_, ImVec2(max.x - 24 * scale_ - w, ty + 2 * scale_),
                      rgba(232, 32, 24, 1.0f), shown.c_str());
        if (step != 0 && !busy) {
            set_sfx_enabled(!sfx_enabled_);
            if (sfx_enabled_) sfx_.play(Sfx::Confirm);
        }
    }
    if (draw_action_row(1, "Clear Cover & Metadata Cache", "Re-download auto art",
                        "Delete auto-downloaded covers and scraped descriptions (keeps your custom covers & edits).",
                        false)) {
        sfx_.play(Sfx::Confirm);
        metadata_.clear_auto_cache();
        clear_cover_cache();
        for (size_t i = games_.size(); i > 0; --i) metadata_.request_scrape(games_[i - 1]);
        notice_ = "Cleared auto cover & metadata cache.";
    }
    if (draw_action_row(3, "Welcome Guide", "Open",
                        "Show the first-run guide again: ROM folders, picture options and controls.", false)) {
        sfx_.play(Sfx::Confirm);
        open_welcome();
    }
    if (draw_action_row(2, "Reset Emulator Settings to Defaults", "Restore config.json",
                        "Reset all Video, Emulation, and Input settings back to upstream gopher64 defaults.", true)) {
        if (gopher64_uwp_config_reset()) {
            sfx_.play(Sfx::Confirm);
            settings_.clear();
            settings_str_.clear();
            set_show_fps(true);
            set_sfx_enabled(true);
            notice_ = "Settings reset to defaults.";
        } else {
            notice_ = std::string("Cannot reset settings: ") + gopher64_uwp_last_error();
        }
    }

    const ImVec2 h1 = ImGui::GetCursorScreenPos();
    draw->AddText(ui_font_, 34.0f * scale_, ImVec2(h1.x + 8 * scale_, h1.y + 16 * scale_), rgba(232, 32, 24, 1.0f),
                  "ROM Folders");
    ImGui::Dummy(ImVec2(1, 64 * scale_));

    const std::vector<std::string> folders = library_.folders();
    if (folders.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        draw->AddText(font_, 26.0f * scale_, ImVec2(p.x + 24 * scale_, p.y + 8 * scale_), rgba(40, 52, 80, 0.55f),
                      "No ROM folders added yet. Use Browse in the sidebar to add one.");
        ImGui::Dummy(ImVec2(1, 44 * scale_));
    } else {
        std::string to_remove;
        for (size_t i = 0; i < folders.size(); ++i) {
            if (draw_action_row(100 + static_cast<int>(i), folders[i].c_str(), "Remove",
                                "Press {A} to remove this folder from your library (files on disk are untouched).",
                                false)) {
                to_remove = folders[i];
            }
        }
        if (!to_remove.empty()) {
            sfx_.play(Sfx::Back);
            library_.remove_folder(to_remove);
            notice_ = "Removed folder " + to_remove + ".";
        }
    }

    ImGui::Dummy(ImVec2(1, 12 * scale_));
    ImGui::EndChild();
    ImDrawList* page = ImGui::GetWindowDrawList();
    draw_help(page, font_, at(500, 800), scale_, help);
    draw_hint_bar(page, font_, at(500, 846), scale_, 1.0f,
                  {{PadBtn::LB, "Prev Tab"}, {PadBtn::RB, "Next Tab"}, {PadBtn::A, "Select"}, {PadBtn::B, "Back"}});
}

void Shell::draw_settings_page(bool busy) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText(ui_font_, 54.0f * scale_, at(500, 196), kInk, "Settings");

    if (!busy) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) {
            sfx_.play(Sfx::Toggle);
            suppress_move_sfx_ = true;
            settings_tab_ = (settings_tab_ + 2) % 3;
            page_focus_pending_ = true;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) {
            sfx_.play(Sfx::Toggle);
            suppress_move_sfx_ = true;
            settings_tab_ = (settings_tab_ + 1) % 3;
            page_focus_pending_ = true;
        }
    }

    static const char* const kTabs[3] = {"Video", "Emulation", "Library & System"};
    float tx = 790.0f;
    for (int t = 0; t < 3; ++t) {
        const float tw = ui_font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, kTabs[t]).x / scale_ + 36.0f;
        const bool active = (settings_tab_ == t);
        ImGui::SetCursorScreenPos(at(tx, 206));
        ImGui::PushID(800 + t);
        const bool clicked = ImGui::InvisibleButton("##stab", ImVec2(tw * scale_, 44 * scale_));
        ImGui::PopID();
        if (clicked && !busy) {
            if (settings_tab_ != t) sfx_.play(Sfx::Toggle);
            suppress_move_sfx_ = true;
            settings_tab_ = t;
            page_focus_pending_ = true;
        }
        draw->AddRectFilled(at(tx, 206), at(tx + tw, 250),
                            active ? rgba(0, 55, 165, 0.92f) : rgba(40, 52, 80, 0.10f), 10.0f * scale_);
        draw->AddText(ui_font_, 28.0f * scale_, at(tx + 18.0f, 214), active ? IM_COL32_WHITE : kInk, kTabs[t]);
        tx += tw + 14.0f;
    }

    if (settings_tab_ == 0) {
        draw_options(kVideoRows, sizeof(kVideoRows) / sizeof(kVideoRows[0]), busy, /*show_fps_row=*/true);
        draw_hint_bar(draw, font_, at(1080, 846), scale_, 1.0f, {{PadBtn::LB, ""}, {PadBtn::RB, "Tabs"}});
    } else if (settings_tab_ == 1) {
        draw_options(kEmulationRows, sizeof(kEmulationRows) / sizeof(kEmulationRows[0]), busy, false);
        draw_hint_bar(draw, font_, at(1080, 846), scale_, 1.0f, {{PadBtn::LB, ""}, {PadBtn::RB, "Tabs"}});
    } else {
        draw_library_system_tab(busy);
    }
}

void Shell::draw_input_page(bool busy) {
    ImGui::SetCursorScreenPos(at(480, 280));
    ImGui::BeginChild("##input_opts", ImVec2(1266 * scale_, 520 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const char* help = nullptr;
    const char* section = nullptr;
    const size_t count = sizeof(kInputRows) / sizeof(kInputRows[0]);
    for (size_t i = 0; i < count; ++i) {
        const OptionRow& row = kInputRows[i];
        if (!section || std::strcmp(section, row.section) != 0) {
            section = row.section;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            draw->AddText(ui_font_, 34.0f * scale_, ImVec2(pos.x + 8 * scale_, pos.y + 10 * scale_), rgba(232, 32, 24, 1.0f), section);
            ImGui::Dummy(ImVec2(1, 58 * scale_));
        }
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::InvisibleButton("##irow", ImVec2(1230 * scale_, 60 * scale_), kNav);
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
                sfx_.play(Sfx::Toggle);
                settings_[row.pointer] = row.values[next].first;
                notice_.clear();
            } else {
                notice_ = std::string("Cannot save ") + row.label + ": " + gopher64_uwp_last_error();
            }
        }
    }

    // Transfer Pak Game Boy ROM / Save file paths (Players 1-4).
    const ImVec2 tp_pos = ImGui::GetCursorScreenPos();
    draw->AddText(ui_font_, 34.0f * scale_, ImVec2(tp_pos.x + 8 * scale_, tp_pos.y + 14 * scale_),
                  rgba(232, 32, 24, 1.0f), "Transfer Pak Files");
    ImGui::Dummy(ImVec2(1, 62 * scale_));

    for (int p = 0; p < 4; ++p) {
        for (int is_ram = 0; is_ram < 2; ++is_ram) {
            const std::string ptr = (is_ram ? "/input/gb_ram_path/" : "/input/gb_rom_path/") + std::to_string(p);
            const std::string label = "Player " + std::to_string(p + 1) + (is_ram ? " GB Save (.sav/.ram)" : " GB ROM (.gb/.gbc)");
            ImGui::PushID(200 + p * 2 + is_ram);
            const bool pressed = ImGui::InvisibleButton("##tprow", ImVec2(1230 * scale_, 58 * scale_), kNav);
            ImGui::PopID();
            const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
            if (focused) {
                help = is_ram ? "Press {A} to pick a Game Boy save (.sav/.ram) for Transfer Pak, or {X} to clear."
                              : "Press {A} to pick a Game Boy ROM (.gb/.gbc) for Transfer Pak, or {X} to clear.";
                if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)) {
                    if (gopher64_uwp_config_set_str(ptr.c_str(), "")) {
                        sfx_.play(Sfx::Back);
                        settings_str_[ptr].clear();
                        notice_ = "Cleared " + label + ".";
                    }
                }
            }
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            if (focused) {
                draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
                draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
            }
            const std::string cur = setting_str(ptr);
            const std::string shown = cur.empty() ? "(not set)" : narrow(std::filesystem::path(widen(cur)).filename().wstring());
            const float ty = min.y + 11 * scale_;
            draw->AddText(ui_font_, 30.0f * scale_, ImVec2(min.x + 24 * scale_, ty), kInk, label.c_str());
            const float w = font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, shown.c_str()).x;
            draw->AddText(font_, 28.0f * scale_, ImVec2(max.x - 24 * scale_ - w, ty + 2 * scale_),
                          cur.empty() ? rgba(40, 52, 80, 0.45f) : rgba(16, 120, 48, 1.0f), shown.c_str());
            if (pressed && !busy) {
                sfx_.play(Sfx::Confirm);
                suppress_move_sfx_ = true;
                transfer_pak_player_ = p;
                open_browser(is_ram ? BrowserMode::PickGbSave : BrowserMode::PickGbRom);
            }
        }
    }

    ImGui::Dummy(ImVec2(1, 12 * scale_));
    ImGui::EndChild();
    ImDrawList* page = ImGui::GetWindowDrawList();
    draw_help(page, font_, at(500, 800), scale_, help);
    draw_hint_bar(page, font_, at(500, 846), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Select"}, {PadBtn::X, "Clear Path"}, {PadBtn::B, "Back"}});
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
            sfx_.play(Sfx::Toggle);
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
                    sfx_.play(Sfx::Toggle);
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
            sfx_.play(Sfx::Back);
            for (CheatItem& c : cheats_) { c.enabled = false; c.selected.clear(); }
            notice_ = "Cleared all cheats for " + games_[selected_game_].title + ".";
        }
    }

    draw_help(draw, font_, at(500, 800), scale_, help);

    draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Toggle"}, {PadBtn::X, "Clear All"}, {PadBtn::B, "Back"}});
}

void Shell::open_osk(OskTarget target, const char* initial) {
    osk_target_ = target;
    osk_layer_ = 0;
    osk_focus_pending_ = true;
    std::snprintf(osk_buf_, sizeof(osk_buf_), "%s", initial ? initial : "");
}

void Shell::draw_osk() {
    if (osk_target_ == OskTarget::None) return;
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 display = io.DisplaySize;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(0, 0), display, rgba(10, 16, 30, 0.58f));

    const bool masked = (osk_target_ == OskTarget::RaPassword);
    size_t len = std::strlen(osk_buf_);

    // Accept physical keyboard input simultaneously with controller D-pad navigation.
    for (int n = 0; n < io.InputQueueCharacters.Size; ++n) {
        const ImWchar ch = io.InputQueueCharacters[n];
        if (ch >= 32 && ch < 127 && len + 1 < sizeof(osk_buf_)) {
            osk_buf_[len++] = static_cast<char>(ch);
            osk_buf_[len] = '\0';
        }
    }
    if ((ImGui::IsKeyPressed(ImGuiKey_Backspace, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, true)) &&
        len > 0) {
        sfx_.play(Sfx::Back);
        osk_buf_[--len] = '\0';
    }
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) {
        sfx_.play(Sfx::Toggle);
        osk_layer_ = (osk_layer_ + 1) % 3;
    }

    auto commit_osk = [&]() {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        if (osk_target_ == OskTarget::RaUsername) {
            std::snprintf(ra_user_buf_, sizeof(ra_user_buf_), "%s", osk_buf_);
        } else if (osk_target_ == OskTarget::RaPassword) {
            ra_.login_with_password(ra_user_buf_, osk_buf_);
        } else {
            netplay_osk_done(osk_buf_);
        }
        SecureZeroMemory(osk_buf_, sizeof(osk_buf_));
        osk_target_ = OskTarget::None;
        page_focus_pending_ = true;
    };
    auto cancel_osk = [&]() {
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
        SecureZeroMemory(osk_buf_, sizeof(osk_buf_));
        osk_target_ = OskTarget::None;
        page_focus_pending_ = true;
    };

    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) {
        commit_osk();
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        cancel_osk();
        return;
    }

    ImGui::SetNextWindowPos(at(540, 210));
    ImGui::SetNextWindowSize(ImVec2(960 * scale_, 630 * scale_));
    if (osk_focus_pending_) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##osk", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    draw->AddRectFilled(at(544, 216), at(1504, 846), rgba(0, 0, 0, 0.30f), 18.0f * scale_);
    draw->AddRectFilled(at(540, 210), at(1500, 840), rgba(250, 252, 255, 0.98f), 18.0f * scale_);
    draw->AddRect(at(540, 210), at(1500, 840), rgba(40, 52, 80, 0.35f), 18.0f * scale_, 0, 2.0f * scale_);

    const char* title = masked                                     ? "Enter RetroAchievements Password"
                        : osk_target_ == OskTarget::NetplayName ? "Your name in netplay (up to 16 letters)"
                        : osk_target_ == OskTarget::NetplayCode ? "Room code from the host"
                                                                : "Enter RetroAchievements Username";
    draw->AddText(ui_font_, 36.0f * scale_, at(576, 230), kInk, title);

    // Input field box
    draw->AddRectFilled(at(576, 282), at(1464, 342), rgba(235, 240, 250, 1.0f), 10.0f * scale_);
    draw->AddRect(at(576, 282), at(1464, 342), rgba(0, 55, 165, 0.55f), 10.0f * scale_, 0, 2.0f * scale_);
    std::string shown;
    if (masked) {
        shown.assign(len, '*');
    } else {
        shown = osk_buf_;
    }
    if (((SDL_GetTicks() / 500) % 2) == 0) shown.push_back('|');
    draw->PushClipRect(at(590, 286), at(1450, 338), true);
    draw->AddText(font_, 30.0f * scale_, at(594, 296), kInk, shown.c_str());
    draw->PopClipRect();

    static const char* const kLayers[3][4] = {
        {"1234567890", "qwertyuiop", "asdfghjkl_", "zxcvbnm-.@"},
        {"1234567890", "QWERTYUIOP", "ASDFGHJKL_", "ZXCVBNM-.@"},
        {"!@#$%^&*()", "-_=+[]{};:", "'\",.<>/?\\|", "~`12345678"},
    };

    for (int r = 0; r < 4; ++r) {
        const char* row_chars = kLayers[osk_layer_][r];
        for (int c = 0; c < 10; ++c) {
            const float kx = 576.0f + c * 89.6f;
            const float ky = 362.0f + r * 72.0f;
            ImGui::SetCursorScreenPos(at(kx, ky));
            ImGui::PushID(r * 10 + c);
            const bool pressed = ImGui::InvisibleButton("##k", ImVec2(82 * scale_, 62 * scale_), kNav);
            if (osk_focus_pending_ && r == 1 && c == 0) {
                focus_last_item();
                osk_focus_pending_ = false;
            }
            const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
            ImGui::PopID();
            const ImVec2 kmin = ImGui::GetItemRectMin(), kmax = ImGui::GetItemRectMax();
            draw->AddRectFilled(kmin, kmax, focused ? rgba(248, 184, 0, 0.95f) : rgba(232, 237, 248, 1.0f),
                                8.0f * scale_);
            draw->AddRect(kmin, kmax, focused ? rgba(30, 40, 70, 0.9f) : rgba(40, 52, 80, 0.22f), 8.0f * scale_, 0,
                          (focused ? 2.5f : 1.2f) * scale_);
            char label[2] = {row_chars[c], '\0'};
            const ImVec2 tsz = ui_font_->CalcTextSizeA(30.0f * scale_, FLT_MAX, 0.0f, label);
            draw->AddText(ui_font_, 30.0f * scale_,
                          ImVec2((kmin.x + kmax.x - tsz.x) * 0.5f, (kmin.y + kmax.y - tsz.y) * 0.5f), kInk, label);
            if (pressed && len + 1 < sizeof(osk_buf_)) {
                sfx_.play(Sfx::Toggle);
                osk_buf_[len++] = row_chars[c];
                osk_buf_[len] = '\0';
            }
        }
    }

    // Bottom action row
    struct ActBtn {
        const char* label;
        float w;
        int id;
    };
    const char* mode_lbl = osk_layer_ == 0 ? "ABC" : (osk_layer_ == 1 ? "#+=" : "abc");
    const ActBtn acts[] = {{mode_lbl, 130.0f, 100}, {"Space", 160.0f, 101}, {"Backspace", 185.0f, 102},
                           {"Clear", 125.0f, 103},  {masked ? "Sign In" : "Done", 150.0f, 104},
                           {"Cancel", 110.0f, 105}};
    float ax = 576.0f;
    for (const ActBtn& ab : acts) {
        ImGui::SetCursorScreenPos(at(ax, 662.0f));
        ImGui::PushID(ab.id);
        const bool pressed = ImGui::InvisibleButton("##act", ImVec2(ab.w * scale_, 58 * scale_), kNav);
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        ImGui::PopID();
        const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
        const bool primary = (ab.id == 104);
        draw->AddRectFilled(bmin, bmax,
                            focused ? rgba(248, 184, 0, 0.95f)
                                    : (primary ? rgba(16, 140, 56, 0.90f) : rgba(224, 231, 244, 1.0f)),
                            8.0f * scale_);
        draw->AddRect(bmin, bmax, focused ? rgba(30, 40, 70, 0.95f) : rgba(40, 52, 80, 0.25f), 8.0f * scale_, 0,
                      (focused ? 2.5f : 1.2f) * scale_);
        const ImVec2 tsz = ui_font_->CalcTextSizeA(26.0f * scale_, FLT_MAX, 0.0f, ab.label);
        draw->AddText(ui_font_, 26.0f * scale_,
                      ImVec2((bmin.x + bmax.x - tsz.x) * 0.5f, (bmin.y + bmax.y - tsz.y) * 0.5f),
                      (primary && !focused) ? IM_COL32_WHITE : kInk, ab.label);
        if (pressed) {
            if (ab.id == 100) { sfx_.play(Sfx::Toggle); osk_layer_ = (osk_layer_ + 1) % 3; }
            else if (ab.id == 101 && len + 1 < sizeof(osk_buf_)) { sfx_.play(Sfx::Toggle); osk_buf_[len++] = ' '; osk_buf_[len] = '\0'; }
            else if (ab.id == 102 && len > 0) { sfx_.play(Sfx::Back); osk_buf_[--len] = '\0'; }
            else if (ab.id == 103) { sfx_.play(Sfx::Back); len = 0; osk_buf_[0] = '\0'; }
            else if (ab.id == 104) { ImGui::End(); commit_osk(); return; }
            else if (ab.id == 105) { ImGui::End(); cancel_osk(); return; }
        }
        ax += ab.w + 5.6f;
    }

    draw_hint_bar(draw, font_, at(576, 742), scale_, 1.0f,
                  {{PadBtn::A, "Type"}, {PadBtn::X, "Backspace"}, {PadBtn::Y, "Shift/Sym"}, {PadBtn::B, "Cancel"}});
    draw->AddText(font_, 22.0f * scale_, at(576, 790), rgba(40, 52, 80, 0.65f),
                  "Physical keyboard typing and Enter/Esc also work directly.");
    ImGui::End();
}

void Shell::open_ra_page() {
    const RASettings s = ra_.settings();
    if (!s.username.empty()) std::snprintf(ra_user_buf_, sizeof(ra_user_buf_), "%s", s.username.c_str());
    page_ = Page::RetroAchievements;
    page_focus_pending_ = true;
}

void Shell::draw_ra_page(bool busy) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const RASettings cfg = ra_.settings();
    const RAUserProfile prof = ra_.profile();

    // Account Banner Card
    draw->AddRectFilled(at(496, 266), at(1730, 386), rgba(242, 246, 254, 0.96f), 14.0f * scale_);
    draw->AddRect(at(496, 266), at(1730, 386), rgba(40, 52, 80, 0.20f), 14.0f * scale_, 0, 1.5f * scale_);

    const ImVec2 av_min = at(516, 284), av_max = at(600, 368);
    const Texture& avatar = prof.logged_in ? badge("user_" + prof.username, prof.avatar_url) : Texture{};
    if (avatar.texture) {
        draw->AddImageRounded(texture_id(avatar.texture), av_min, av_max, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE,
                              10.0f * scale_);
    } else {
        draw_trophy_placeholder(draw, av_min, av_max, prof.logged_in ? 2 : 0, 10.0f * scale_);
    }
    draw->AddRect(av_min, av_max, prof.logged_in ? rgba(246, 184, 12, 0.95f) : rgba(40, 52, 80, 0.30f),
                  10.0f * scale_, 0, 2.5f * scale_);

    if (prof.logged_in) {
        draw->AddText(ui_font_, 34.0f * scale_, at(622, 282), kInk, prof.display_name.c_str());
        // Score pills on the right of the username
        float px = 622.0f + ui_font_->CalcTextSizeA(34.0f * scale_, FLT_MAX, 0.0f, prof.display_name.c_str()).x / scale_ + 22.0f;
        auto score_pill = [&](const std::string& txt, int r, int g, int b) {
            const float w = font_->CalcTextSizeA(24.0f * scale_, FLT_MAX, 0.0f, txt.c_str()).x / scale_ + 22.0f;
            draw->AddRectFilled(at(px, 286), at(px + w, 318), rgba(r, g, b, 0.16f), 8.0f * scale_);
            draw->AddRect(at(px, 286), at(px + w, 318), rgba(r, g, b, 0.60f), 8.0f * scale_, 0, 1.5f * scale_);
            draw->AddText(font_, 24.0f * scale_, at(px + 11.0f, 290), rgba(r, g, b, 1.0f), txt.c_str());
            px += w + 12.0f;
        };
        score_pill("Hardcore: " + std::to_string(prof.score) + " pts", 196, 128, 0);
        score_pill("Casual: " + std::to_string(prof.score_softcore) + " pts", 0, 55, 165);
    } else {
        draw->AddText(ui_font_, 34.0f * scale_, at(622, 284), kInk,
                      prof.logging_in ? "Signing in..." : "Not Signed In");
    }

    const bool is_err = !prof.logged_in && !prof.logging_in &&
                        (prof.status_message.find("Invalid") != std::string::npos ||
                         prof.status_message.find("failed") != std::string::npos ||
                         prof.status_message.find("rejected") != std::string::npos ||
                         prof.status_message.find("Enter ") != std::string::npos);
    const std::string sub_msg =
        prof.logged_in ? (prof.status_message + "  -  Trophies unlock live in-game and sync here.")
                       : (prof.status_message == "Not signed in"
                              ? "Sign in with your RetroAchievements.org account to track & unlock N64 trophies."
                              : prof.status_message);
    draw->AddText(font_, 25.0f * scale_, at(622, 332),
                  is_err ? rgba(224, 32, 24, 1.0f) : rgba(40, 52, 80, 0.78f), sub_msg.c_str(), nullptr,
                  1090.0f * scale_);

    // Interactive rows
    ImGui::SetCursorScreenPos(at(480, 400));
    ImGui::BeginChild("##ra_rows", ImVec2(1266 * scale_, 396 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const char* help = nullptr;

    auto ra_row = [&](int idx, const char* label, const std::string& val, bool step_ok, const char* row_help,
                      int& step_out) -> bool {
        step_out = 0;
        ImGui::PushID(idx);
        const bool pressed = ImGui::InvisibleButton("##rarow", ImVec2(1230 * scale_, 58 * scale_), kNav);
        const ImGuiID id = ImGui::GetItemID();
        ImGui::PopID();
        if (page_focus_pending_ && idx == 0) {
            focus_last_item();
            page_focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        if (focused) {
            help = row_help;
            if (step_ok) {
                for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, id);
                if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id))
                    step_out = -1;
                if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, id) ||
                    ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id))
                    step_out = 1;
            }
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            list->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            list->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        const float ty = min.y + 11 * scale_;
        list->AddText(ui_font_, 31.0f * scale_, ImVec2(min.x + 24 * scale_, ty), kInk, label);
        const float vw = rich_text_size(font_, 29.0f * scale_, val.c_str()).x;
        rich_text(list, font_, 29.0f * scale_, ImVec2(max.x - 24 * scale_ - vw, ty + 2 * scale_),
                  rgba(232, 32, 24, 1.0f), val.c_str());
        return pressed && !busy;
    };

    int step = 0;
    if (ra_row(0, "Enable RetroAchievements", cfg.enabled ? "<  On  >" : "<  Off  >", true,
               "Enable in-game achievement unlocking, notifications, and shell trophy sync.", step) ||
        step != 0) {
        sfx_.play(Sfx::Toggle);
        ra_.set_toggles(!cfg.enabled, cfg.hardcore, cfg.challenge, cfg.leaderboard);
    }

    const std::string shown_user = ra_user_buf_[0] ? std::string(ra_user_buf_) : std::string("(press {A} to enter)");
    if (ra_row(1, "Username", shown_user, false, "Your RetroAchievements.org username.", step)) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        open_osk(OskTarget::RaUsername, ra_user_buf_);
    }

    if (!prof.logged_in) {
        if (ra_row(2, "Password & Sign In", prof.logging_in ? "Signing in..." : "Press {A} to enter password", false,
                   "Authenticate with RetroAchievements.org (stores an API token; password is never saved).", step) &&
            !prof.logging_in) {
            sfx_.play(Sfx::Confirm);
            suppress_move_sfx_ = true;
            if (!ra_user_buf_[0]) {
                open_osk(OskTarget::RaUsername, "");
            } else {
                open_osk(OskTarget::RaPassword, "");
            }
        }
    } else {
        if (ra_row(2, "Account Session", "Sign Out (" + prof.username + ")", false,
                   "Disconnect your RetroAchievements account from this device.", step)) {
            sfx_.play(Sfx::Back);
            ra_.logout();
            notice_ = "Signed out of RetroAchievements.";
        }
    }

    if (ra_row(3, "Hardcore Mode", cfg.hardcore ? "<  On  >" : "<  Off  >", true,
               "Earn Hardcore gold badges & points. Disables savestate loading while playing.", step) ||
        step != 0) {
        sfx_.play(Sfx::Toggle);
        ra_.set_toggles(cfg.enabled, !cfg.hardcore, cfg.challenge, cfg.leaderboard);
    }

    if (ra_row(4, "Challenge Indicators", cfg.challenge ? "<  On  >" : "<  Off  >", true,
               "Show an on-screen indicator during active boss/challenge conditions.", step) ||
        step != 0) {
        sfx_.play(Sfx::Toggle);
        ra_.set_toggles(cfg.enabled, cfg.hardcore, !cfg.challenge, cfg.leaderboard);
    }

    if (ra_row(5, "Leaderboard Trackers", cfg.leaderboard ? "<  On  >" : "<  Off  >", true,
               "Submit scores and display live time/score trackers during gameplay.", step) ||
        step != 0) {
        sfx_.play(Sfx::Toggle);
        ra_.set_toggles(cfg.enabled, cfg.hardcore, cfg.challenge, !cfg.leaderboard);
    }

    ImGui::EndChild();
    draw_help(draw, font_, at(500, 800), scale_, help);

    draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                  {{PadBtn::LeftRight, "Toggle"}, {PadBtn::A, "Select / Edit"}, {PadBtn::B, "Back"}});
}

void Shell::open_game_trophies(size_t game_index) {
    if (game_index >= games_.size()) return;
    selected_game_ = game_index;
    trophy_filter_ = 0;
    ra_.request_game(games_[selected_game_]);
    page_ = Page::GameTrophies;
    page_focus_pending_ = true;
}

void Shell::draw_game_trophies(bool busy) {
    if (selected_game_ >= games_.size()) {
        page_ = Page::Games;
        focus_pending_ = true;
        return;
    }
    const Game& game = games_[selected_game_];
    const GameMetadata meta = metadata_.get(game);
    const RAGameData ra_game = ra_.get_game(game);
    const RAUserProfile prof = ra_.profile();
    const bool loading = ra_.is_busy_for(game);

    ImDrawList* draw = ImGui::GetWindowDrawList();

    // Header: 92x92 RA Game Badge (or cover fallback), title, progress bar, points & filter pills.
    const ImVec2 icon_min = at(496, 200), icon_max = at(588, 292);
    const Texture& gbadge = (ra_game.game_id != 0)
                                ? badge("game_" + std::to_string(ra_game.game_id), ra_game.badge_url)
                                : Texture{};
    if (gbadge.texture) {
        draw->AddImageRounded(texture_id(gbadge.texture), icon_min, icon_max, ImVec2(0, 0), ImVec2(1, 1),
                              IM_COL32_WHITE, 10.0f * scale_);
    } else if (const Texture& art = cover(game); art.texture) {
        draw_cover_art(draw, art.texture, art.width, art.height, icon_min, icon_max, 10.0f * scale_, IM_COL32_WHITE);
    } else {
        draw_trophy_placeholder(draw, icon_min, icon_max, 2, 10.0f * scale_);
    }
    draw->AddRect(icon_min, icon_max, rgba(246, 184, 12, 0.85f), 10.0f * scale_, 0, 2.5f * scale_);

    const std::string fallback_title = !meta.display_title.empty() ? meta.display_title : clean_game_title(game.title);
    const std::string shown_title =
        !ra_game.title.empty() ? ra_game.title : (fallback_title.empty() ? game.title : fallback_title);
    draw->AddText(ui_font_, 40.0f * scale_, at(610, 198), kInk, shown_title.c_str(), nullptr, 1120.0f * scale_);

    const uint32_t tot = ra_game.total_count();
    const uint32_t unl = ra_game.unlocked_count();
    const uint32_t hc = ra_game.hardcore_count();
    const float pct = tot > 0 ? (static_cast<float>(unl) / static_cast<float>(tot)) : 0.0f;

    // Progress bar
    const ImVec2 bar_min = at(610, 254), bar_max = at(1130, 286);
    draw->AddRectFilled(bar_min, bar_max, rgba(222, 229, 242, 1.0f), 8.0f * scale_);
    if (pct > 0.0f) {
        const float fw = std::max(16.0f * scale_, (bar_max.x - bar_min.x) * pct);
        const ImU32 bar_col = (hc > 0 && hc == unl) ? rgba(242, 178, 12, 1.0f) : rgba(32, 168, 72, 1.0f);
        draw->AddRectFilled(bar_min, ImVec2(bar_min.x + fw, bar_max.y), bar_col, 8.0f * scale_);
    }
    draw->AddRect(bar_min, bar_max, rgba(40, 52, 80, 0.25f), 8.0f * scale_, 0, 1.5f * scale_);
    char prog_txt[96];
    if (tot > 0) {
        std::snprintf(prog_txt, sizeof(prog_txt), "%u / %u Trophies (%d%%)", unl, tot,
                      static_cast<int>(pct * 100.0f + 0.5f));
    } else {
        std::snprintf(prog_txt, sizeof(prog_txt), "%s", loading ? "Syncing..." : "0 Trophies");
    }
    draw->AddText(font_, 23.0f * scale_, at(624, 258), kInk, prog_txt);

    // Points & Filter pills
    float px = 1148.0f;
    auto header_pill = [&](const std::string& txt, int r, int g, int b) {
        const float w = font_->CalcTextSizeA(24.0f * scale_, FLT_MAX, 0.0f, txt.c_str()).x / scale_ + 22.0f;
        draw->AddRectFilled(at(px, 254), at(px + w, 286), rgba(r, g, b, 0.16f), 8.0f * scale_);
        draw->AddRect(at(px, 254), at(px + w, 286), rgba(r, g, b, 0.60f), 8.0f * scale_, 0, 1.5f * scale_);
        draw->AddText(font_, 24.0f * scale_, at(px + 11.0f, 258), rgba(r, g, b, 1.0f), txt.c_str());
        px += w + 12.0f;
    };
    if (tot > 0) {
        header_pill(std::to_string(ra_game.unlocked_points()) + " / " + std::to_string(ra_game.total_points()) + " pts",
                    196, 128, 0);
    }
    static const char* const kFilterNames[] = {"Filter: All", "Filter: Earned", "Filter: Locked"};
    header_pill(kFilterNames[trophy_filter_], 0, 55, 165);

    draw->AddLine(at(492, 308), at(1734, 308), rgba(40, 52, 80, 0.16f), 2.0f * scale_);

    // Body
    ImGui::SetCursorScreenPos(at(484, 320));
    ImGui::BeginChild("##trophies_list", ImVec2(1262 * scale_, 502 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImDrawList* list = ImGui::GetWindowDrawList();

    if (!prof.logged_in && ra_game.achievements.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        list->AddText(font_, 29.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 24 * scale_), kInk,
                      "Sign in to RetroAchievements to view and unlock trophies & badge icons for this game.", nullptr,
                      1180.0f * scale_);
        ImGui::SetCursorPos(ImVec2(20 * scale_, 110 * scale_));
        const bool sign_btn = ImGui::InvisibleButton("##goto_ra", ImVec2(460 * scale_, 62 * scale_), kNav);
        if (page_focus_pending_) {
            focus_last_item();
            page_focus_pending_ = false;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
        list->AddRectFilled(bmin, bmax, focused ? rgba(248, 184, 0, 0.95f) : rgba(0, 55, 165, 0.90f), 10.0f * scale_);
        list->AddText(ui_font_, 30.0f * scale_, ImVec2(bmin.x + 28 * scale_, bmin.y + 14 * scale_),
                      focused ? kInk : IM_COL32_WHITE, "Sign In to RetroAchievements  >");
        if (sign_btn && !busy) {
            sfx_.play(Sfx::Confirm);
            suppress_move_sfx_ = true;
            ImGui::EndChild();
            open_ra_page();
            return;
        }
    } else if (loading && ra_game.achievements.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        list->AddText(font_, 29.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 32 * scale_), rgba(40, 52, 80, 0.80f),
                      "Hashing ROM and downloading RetroAchievements trophy list...");
    } else if (ra_game.status == RAGameData::Status::NoSet) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const std::string msg = "No official RetroAchievements set was found for this ROM." +
                                (ra_game.rom_md5.empty() ? std::string() : ("\nROM MD5: " + ra_game.rom_md5));
        list->AddText(font_, 28.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 32 * scale_), rgba(40, 52, 80, 0.78f),
                      msg.c_str(), nullptr, 1180.0f * scale_);
    } else if (ra_game.status == RAGameData::Status::Error && ra_game.achievements.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const std::string msg = "RetroAchievements error: " + ra_game.error + "\nPress {Y} to retry.";
        rich_text(list, font_, 28.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 32 * scale_), rgba(224, 32, 24, 1.0f),
                  msg.c_str(), 1180.0f * scale_);
    } else if (ra_game.status == RAGameData::Status::Unknown && ra_game.achievements.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        rich_text(list, font_, 28.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 32 * scale_), rgba(40, 52, 80, 0.78f),
                  "RetroAchievements data has not been synced for this game yet.\nPress {Y} to refresh.", 1180.0f * scale_);
    } else {
        size_t shown_count = 0;
        for (size_t i = 0; i < ra_game.achievements.size(); ++i) {
            const RAAchievement& ach = ra_game.achievements[i];
            if (trophy_filter_ == 1 && !ach.unlocked()) continue;
            if (trophy_filter_ == 2 && ach.unlocked()) continue;

            ImGui::PushID(static_cast<int>(ach.id ? ach.id : i));
            ImGui::InvisibleButton("##ach_row", ImVec2(1242 * scale_, 88 * scale_), kNav);
            ImGui::PopID();
            if (page_focus_pending_ && shown_count == 0) {
                focus_last_item();
                page_focus_pending_ = false;
            }
            ++shown_count;
            const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const int tier = ach.unlocked_hardcore ? 2 : (ach.unlocked_casual ? 1 : 0);

            const ImU32 card_bg = tier == 2 ? rgba(255, 248, 224, 0.96f)
                                : tier == 1 ? rgba(235, 250, 240, 0.96f)
                                            : rgba(243, 246, 252, 0.94f);
            list->AddRectFilled(min, max, card_bg, 12.0f * scale_);
            if (focused) {
                list->AddRect(min, max, rgba(255, 152, 0, 1.0f), 12.0f * scale_, 0, 3.0f * scale_);
            } else {
                list->AddRect(min, max,
                              tier == 2 ? rgba(226, 168, 12, 0.45f)
                                        : (tier == 1 ? rgba(32, 158, 72, 0.40f) : rgba(40, 52, 80, 0.16f)),
                              12.0f * scale_, 0, 1.5f * scale_);
            }

            // 64x64 Trophy Badge Icon (unlocked color vs locked greyscale)
            const ImVec2 bmin(min.x + 14 * scale_, min.y + 12 * scale_);
            const ImVec2 bmax(bmin.x + 64 * scale_, bmin.y + 64 * scale_);
            const std::string bkey =
                ach.badge_name.empty()
                    ? std::string()
                    : (ach.unlocked() ? ("ach_" + ach.badge_name) : ("ach_" + ach.badge_name + "_lock"));
            const std::string& burl = ach.unlocked() ? ach.badge_url : ach.badge_locked_url;
            const Texture& btex = badge(bkey, burl);
            if (btex.texture) {
                list->AddImageRounded(texture_id(btex.texture), bmin, bmax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE,
                                      8.0f * scale_);
            } else {
                draw_trophy_placeholder(list, bmin, bmax, tier, 8.0f * scale_);
            }
            const ImU32 rim_col = tier == 2 ? rgba(242, 178, 12, 1.0f)
                                : tier == 1 ? rgba(36, 168, 76, 1.0f)
                                            : rgba(110, 120, 142, 0.55f);
            list->AddRect(bmin, bmax, rim_col, 8.0f * scale_, 0, 2.2f * scale_);

            // Title + optional type tag
            const float text_x = min.x + 94 * scale_;
            const float right_limit = max.x - 210 * scale_;
            list->PushClipRect(ImVec2(text_x, min.y), ImVec2(right_limit, min.y + 44 * scale_), true);
            list->AddText(ui_font_, 28.0f * scale_, ImVec2(text_x, min.y + 11 * scale_),
                          tier > 0 ? kInk : rgba(40, 52, 80, 0.78f), ach.title.c_str());
            const float title_w = ui_font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, ach.title.c_str()).x;
            if (ach.type != RAAchievementType::Standard) {
                const char* tname = ach.type == RAAchievementType::Missable      ? "Missable"
                                  : ach.type == RAAchievementType::Progression ? "Progression"
                                                                               : "Win";
                const ImU32 tcol = ach.type == RAAchievementType::Missable      ? rgba(220, 48, 32, 1.0f)
                                 : ach.type == RAAchievementType::Progression ? rgba(0, 88, 186, 1.0f)
                                                                              : rgba(138, 48, 186, 1.0f);
                const float tw = font_->CalcTextSizeA(20.0f * scale_, FLT_MAX, 0.0f, tname).x + 16 * scale_;
                const float tx0 = text_x + title_w + 12 * scale_;
                list->AddRectFilled(ImVec2(tx0, min.y + 14 * scale_), ImVec2(tx0 + tw, min.y + 38 * scale_),
                                    (tcol & 0x00FFFFFFu) | (42u << 24), 6.0f * scale_);
                list->AddText(font_, 20.0f * scale_, ImVec2(tx0 + 8 * scale_, min.y + 16 * scale_), tcol, tname);
            }
            list->PopClipRect();

            // Description
            list->PushClipRect(ImVec2(text_x, min.y + 44 * scale_), ImVec2(right_limit, max.y - 6 * scale_), true);
            list->AddText(font_, 23.0f * scale_, ImVec2(text_x, min.y + 47 * scale_), rgba(40, 52, 80, 0.78f),
                          ach.description.c_str(), nullptr, right_limit - text_x);
            list->PopClipRect();

            // Right side: Points + Status/Rarity
            const std::string pts_str = std::to_string(ach.points) + " pts";
            const float pw = font_->CalcTextSizeA(25.0f * scale_, FLT_MAX, 0.0f, pts_str.c_str()).x;
            list->AddText(font_, 25.0f * scale_, ImVec2(max.x - 20 * scale_ - pw, min.y + 13 * scale_),
                          rgba(0, 55, 165, 1.0f), pts_str.c_str());

            char state_buf[48];
            ImU32 state_col = rgba(96, 108, 130, 0.85f);
            if (tier == 2) {
                std::snprintf(state_buf, sizeof(state_buf), "HARDCORE");
                state_col = rgba(196, 128, 0, 1.0f);
            } else if (tier == 1) {
                std::snprintf(state_buf, sizeof(state_buf), "UNLOCKED");
                state_col = rgba(22, 142, 60, 1.0f);
            } else {
                std::snprintf(state_buf, sizeof(state_buf), "LOCKED (%.0f%%)", ach.rarity);
            }
            const float sw = font_->CalcTextSizeA(22.0f * scale_, FLT_MAX, 0.0f, state_buf).x;
            list->AddText(font_, 22.0f * scale_, ImVec2(max.x - 20 * scale_ - sw, min.y + 49 * scale_), state_col,
                          state_buf);
            ImGui::Dummy(ImVec2(1, 4 * scale_));
        }
        if (shown_count == 0) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const char* empty_msg = trophy_filter_ == 1   ? "No trophies unlocked yet for this game. Keep playing!"
                                    : trophy_filter_ == 2 ? "All trophies unlocked! Congratulations!"
                                                          : "No trophies found for this game.";
            list->AddText(font_, 28.0f * scale_, ImVec2(p.x + 20 * scale_, p.y + 32 * scale_), rgba(40, 52, 80, 0.65f),
                          empty_msg);
        }
    }
    ImGui::Dummy(ImVec2(1, 10 * scale_));
    ImGui::EndChild();

    draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                  {{PadBtn::DPad, "Scroll"}, {PadBtn::X, "Filter"}, {PadBtn::Y, "Refresh"}, {PadBtn::B, "Back"}});

    if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)) {
        sfx_.play(Sfx::Toggle);
        suppress_move_sfx_ = true;
        trophy_filter_ = (trophy_filter_ + 1) % 3;
        page_focus_pending_ = true;
    } else if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) {
        sfx_.play(Sfx::Toggle);
        ra_.request_game(game, true);
        notice_ = "Refreshing RetroAchievements for " + game.title + "...";
    } else if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
        page_ = Page::GameDetails;
        page_focus_pending_ = true;
    }
}

void Shell::draw_page() {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(255, 255, 255, 0.93f), 18.0f * scale_);
    draw->AddRect(at(456, 180), at(1770, 885), rgba(40, 52, 80, 0.25f), 18.0f * scale_, 0, 2.0f * scale_);
    const bool busy = false;
    switch (page_) {
    case Page::Settings:
        draw_settings_page(busy);
        return;
    case Page::Input:
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Input");
        draw_input_page(busy);
        return;
    case Page::Cheats:
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Cheats");
        draw_cheats(busy);
        return;
    case Page::RetroAchievements:
        draw->AddText(ui_font_, 52.0f * scale_, at(500, 198), kInk, "RetroAchievements");
        draw_ra_page(busy);
        return;
    case Page::GameTrophies:
        draw_game_trophies(busy);
        return;
    case Page::Netplay:
        draw_netplay_page(busy);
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

        // Subtle pulsing radial halo + live rotating 3D low-poly Gopher mascot on the right of the hero banner.
        const float secs = (SDL_GetTicks() - about_open_ticks_) / 1000.0f;
        const float pulse = 0.5f + 0.5f * std::sin(secs * 2.2f);
        draw->AddCircleFilled(at(1635, 284), (72.0f + 8.0f * pulse) * scale_, rgba(248, 184, 0, 0.10f + 0.06f * pulse));
        draw->AddCircle(at(1635, 284), (76.0f + 6.0f * pulse) * scale_, rgba(0, 40, 160, 0.18f), 0, 2.0f * scale_);
        draw_gopher_logo(draw, at(1635, 286), 148.0f * scale_, -0.45f + secs * 1.05f,
                         -0.08f + 0.08f * std::sin(secs * 1.4f));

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
            "Trophies: RetroAchievements (rcheevos)\n\n"
            "Box Art & Info: Libretro Thumbnails & Wikipedia\n\n"
            "Browser Icons: Tela icon theme (vinceliuice,\n"
            "  GPL-3.0)";
        draw->AddText(font_, 24.0f * scale_, at(1146, 466), rgba(40, 52, 80, 0.88f), tech_body, nullptr, 560.0f * scale_);
        break;
    }
    case Page::Games:
    case Page::Browser:
    case Page::GameDetails:
    case Page::Welcome:
        break;
    }
    draw_hint_bar(draw, font_, at(500, 836), scale_, 1.0f, {{PadBtn::B, "Back"}});
}

void Shell::open_welcome() {
    welcome_active_ = true;
    welcome_step_ = 0;
    page_ = Page::Welcome;
    page_focus_pending_ = true;
    suppress_move_sfx_ = true;
}

void Shell::finish_welcome() {
    std::ofstream(options_.local_root / L"shell-welcome.txt", std::ios::trunc) << 1;
    welcome_active_ = false;
    settings_.clear();
    page_ = Page::Games;
    focus_pending_ = true;
}

void Shell::draw_welcome(bool busy) {
    constexpr int kSteps = 5;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(255, 255, 255, 0.95f), 18.0f * scale_);
    draw->AddRect(at(456, 180), at(1770, 885), rgba(40, 52, 80, 0.25f), 18.0f * scale_, 0, 2.0f * scale_);
    for (int i = 0; i < kSteps; ++i)
        draw->AddCircleFilled(at(1590.0f + i * 32.0f, 232.0f), 9.0f * scale_,
                              i == welcome_step_ ? rgba(232, 32, 24, 1.0f) : rgba(40, 52, 80, 0.22f));

    static const char* const kTitles[kSteps] = {"Welcome to Gopher 64", "Your games", "Picture", "Controls", "Ready to play"};
    draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, kTitles[welcome_step_]);
    auto body = [&](float y, const std::string& text) {
        rich_text(draw, font_, 32.0f * scale_, at(504, y), rgba(40, 52, 80, 0.9f), text.c_str(), 1220.0f * scale_);
    };

    int next_step = welcome_step_;
    bool finish = false;
    int row_index = 0;
    // Returns 1 for A or Right, -1 for Left. Rows without a value only react to A.
    auto row = [&](float y, const char* label, const std::string& value) {
        ImGui::SetCursorScreenPos(at(498, y));
        ImGui::PushID(welcome_step_ * 10 + row_index);
        const bool pressed = ImGui::InvisibleButton("##welcome", ImVec2(1230 * scale_, 60 * scale_), kNav);
        const ImGuiID id = ImGui::GetItemID();
        ImGui::PopID();
        if (page_focus_pending_ && row_index == 0) {
            focus_last_item();
            page_focus_pending_ = false;
            focus_pending_ = false;
        }
        ++row_index;
        int step = pressed ? 1 : 0;
        if (ImGui::IsItemFocused()) {
            for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, id);
            if (!value.empty()) {
                for (int k = 0; k < 6; ++k)
                    if (ImGui::IsKeyPressed(kStepKeys[k], ImGuiInputFlags_Repeat, id)) step = k % 2 ? 1 : -1;
            }
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (ImGui::IsItemFocused() || ImGui::IsItemHovered()) {
            draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
            draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        }
        draw->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 24 * scale_, min.y + 12 * scale_), kInk, label);
        if (!value.empty()) {
            const std::string shown = "<  " + value + "  >";
            const float width = font_->CalcTextSizeA(32.0f * scale_, FLT_MAX, 0.0f, shown.c_str()).x;
            draw->AddText(font_, 32.0f * scale_, ImVec2(max.x - 24 * scale_ - width, min.y + 13 * scale_),
                          rgba(232, 32, 24, 1.0f), shown.c_str());
        }
        return busy ? 0 : step;
    };
    auto option = [&](float y, const OptionRow& info) {
        const std::optional<int64_t> value = setting(info.pointer);
        const int count = static_cast<int>(info.values.size());
        int index = 0;
        while (value && index < count && info.values[index].first != *value) ++index;
        const bool known = value && index < count;
        const int step = row(y, info.label, known ? info.values[index].second : "n/a");
        if (!step || !value) return;
        const int64_t next = info.values[known ? (index + step + count) % count : 0].first;
        if (gopher64_uwp_config_set_int(info.pointer, next)) {
            sfx_.play(Sfx::Toggle);
            settings_[info.pointer] = next;
        } else {
            notice_ = std::string("Cannot save ") + info.label + ": " + gopher64_uwp_last_error();
        }
    };

    switch (welcome_step_) {
    case 0:
        if (mascot_.texture) draw->AddImage(texture_id(mascot_.texture), at(1490, 300), at(1709, 544));
        draw->AddText(font_, 32.0f * scale_, at(504, 300), rgba(40, 52, 80, 0.9f),
                      "Play your Nintendo 64 games on Xbox.\n\nThis short guide helps you add your games, choose how the "
                      "picture looks and learn the controls.\n\nGopher 64 does not include games. You need your own ROM files.",
                      nullptr, 940.0f * scale_);
        if (row(660, "Start", "")) next_step = 1;
        if (row(730, "Skip the guide", "")) finish = true;
        break;
    case 1: {
        body(300, "Put your ROMs in a folder on a USB drive or on this device, then add that folder here. Subfolders are "
                  "included.\n\nSupported files: .z64  .n64  .v64  .zip  .7z");
        const std::vector<std::string> folders = library_.folders();
        std::string found = "No folder added yet.";
        if (!folders.empty()) {
            found = folders.size() == 1 ? folders[0] : std::to_string(folders.size()) + " folders added";
            found += library_.scanning() ? "\nLooking for games..."
                                         : "\n" + std::to_string(games_.size()) + (games_.size() == 1 ? " game found." : " games found.");
        }
        draw->AddText(font_, 32.0f * scale_, at(504, 510), folders.empty() ? rgba(40, 52, 80, 0.6f) : rgba(16, 120, 48, 1.0f),
                      found.c_str(), nullptr, 1220.0f * scale_);
        if (row(660, folders.empty() ? "Add a ROM folder" : "Add another folder", "")) {
            sfx_.play(Sfx::Confirm);
            suppress_move_sfx_ = true;
            open_browser(BrowserMode::AddFolder);
            return;
        }
        if (row(730, folders.empty() ? "Do this later" : "Continue", "")) next_step = 2;
        break;
    }
    case 2:
        body(300, "The defaults work well. A higher resolution looks sharper but can slow down some games. You can change these "
                  "during a game too.");
        option(430, kVideoRows[0]);
        option(500, kVideoRows[1]);
        option(570, kVideoRows[2]);
        if (row(730, "Continue", "")) next_step = 3;
        break;
    case 3: {
        static const char* const kControls[][2] = {
            {"{LS}  {DPad}", "Control Stick / D-pad"}, {"{A}", "A"}, {"{X}", "B"}, {"{RS}", "C buttons"},
            {"{LT}", "Z"}, {"{LB}  {RB}", "L / R"}, {"{Menu}", "Start"}};
        draw->AddText(ui_font_, 28.0f * scale_, at(504, 290), rgba(232, 32, 24, 1.0f), "Xbox controller");
        draw->AddText(ui_font_, 28.0f * scale_, at(850, 290), rgba(232, 32, 24, 1.0f), "Nintendo 64");
        float y = 336;
        for (const auto& control : kControls) {
            rich_text(draw, font_, 32.0f * scale_, at(504, y), kInk, control[0]);
            draw->AddText(font_, 32.0f * scale_, at(850, y), kInk, control[1]);
            y += 42;
        }
        draw->AddRectFilled(at(1250, 290), at(1728, 650), rgba(0, 55, 165, 0.10f), 14.0f * scale_);
        draw->AddText(ui_font_, 30.0f * scale_, at(1274, 308), rgba(0, 55, 165, 1.0f), "During a game");
        rich_text(draw, font_, 30.0f * scale_, at(1274, 360), kInk,
                  "{View}\nPause menu: save, load, settings and exit\n\nHold {View} + {LB}\nQuick save\n\nHold {View} + {RB}\nQuick load",
                  430.0f * scale_);
        if (row(730, "Continue", "")) next_step = 4;
        break;
    }
    default:
        body(300, games_.empty() ? "You have no games in the library yet. Choose Browse in the menu on the left whenever you want to "
                                   "add a folder, or Open to play a single ROM."
                                 : "Choose a game and press {A} to play.");
        body(420, "In the library, press {Y} on a game for its details, cover and trophies.\n\nTo see this guide again, open "
                  "Settings, then Library & System.");
        if (row(730, "Go to my games", "")) finish = true;
        break;
    }
    if (welcome_step_ > 0)
        draw_hint_bar(draw, font_, at(500, 836), scale_, 1.0f, {{PadBtn::A, "Select"}, {PadBtn::B, "Previous"}});
    else
        draw_hint_bar(draw, font_, at(500, 836), scale_, 1.0f, {{PadBtn::A, "Select"}});
    if (!busy && welcome_step_ > 0 && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) next_step = welcome_step_ - 1;

    if (finish) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        finish_welcome();
    } else if (next_step != welcome_step_) {
        sfx_.play(next_step > welcome_step_ ? Sfx::Confirm : Sfx::Back);
        suppress_move_sfx_ = true;
        welcome_step_ = next_step;
        page_focus_pending_ = true;
    }
}

namespace {
std::string normalize_browser_path(std::string path) {
    std::replace(path.begin(), path.end(), '/', '\\');
    while (path.size() > 3 && path.back() == '\\') path.pop_back();
    if (path.size() == 2 && path[1] == ':') path.push_back('\\');
    for (char& ch : path) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return path;
}

bool same_browser_path(const std::string& a, const std::string& b) {
    return !a.empty() && !b.empty() && normalize_browser_path(a) == normalize_browser_path(b);
}
}  // namespace

void Shell::open_browser(BrowserMode mode) {
    browser_mode_ = mode;
    page_ = Page::Browser;
    std::string last;
    const wchar_t* state_name = mode == BrowserMode::PickCover ? L"shell-cover-browser.txt" : L"shell-browser.txt";
    std::ifstream file(options_.local_root / state_name);
    std::getline(file, last);
    browse_to(last);
}

void Shell::browse_to(const std::string& folder, const std::string& focus_path) {
    browser_rows_.clear();
    page_focus_pending_ = true;
    browser_focus_pending_ = true;
    browser_focus_index_ = 0;
    browser_scroll_ = BrowserScroll::Top;
    using Kind = BrowserRow::Kind;
    auto select_initial_focus = [&]() {
        if (!focus_path.empty()) {
            for (size_t i = 0; i < browser_rows_.size(); ++i) {
                if (same_browser_path(browser_rows_[i].path, focus_path)) {
                    browser_focus_index_ = i;
                    browser_scroll_ = BrowserScroll::Center;
                    return;
                }
            }
        }
        if (browser_mode_ == BrowserMode::AddFolder && !browser_dir_.empty()) {
            for (size_t i = 0; i < browser_rows_.size(); ++i) {
                if (browser_rows_[i].kind == Kind::AddFolder) {
                    browser_focus_index_ = i;
                    browser_scroll_ = BrowserScroll::Top;
                    return;
                }
            }
        }
        browser_focus_index_ = 0;
        browser_scroll_ = BrowserScroll::Top;
    };
    if (!folder.empty()) {
        bool ok = false;
        const BrowseFilter filter = browser_mode_ == BrowserMode::PickCover    ? BrowseFilter::Images
                                    : browser_mode_ == BrowserMode::PickGbRom  ? BrowseFilter::GameBoyRom
                                    : browser_mode_ == BrowserMode::PickGbSave ? BrowseFilter::GameBoySave
                                                                               : BrowseFilter::Roms;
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
                else if (entry.kind == DirEntry::Kind::File) kind = Kind::File;
                else if (entry.kind == DirEntry::Kind::Rom) kind = is_archive(entry.path) ? Kind::Archive : Kind::Rom;
                browser_rows_.push_back({kind, entry.name, entry.path});
            }
            select_initial_focus();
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
    if (browser_mode_ != BrowserMode::PickGbRom && browser_mode_ != BrowserMode::PickGbSave) {
        browser_rows_.push_back({Kind::Picker, "Windows file picker...", ""});
    }
    select_initial_focus();
}

Action Shell::draw_browser(bool busy) {
    using Kind = BrowserRow::Kind;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(255, 255, 255, 0.92f), 18.0f * scale_);
    draw->AddRect(at(456, 180), at(1770, 885), rgba(40, 52, 80, 0.25f), 18.0f * scale_, 0, 2.0f * scale_);
    const char* title = browser_mode_ == BrowserMode::AddFolder    ? "Browse"
                        : browser_mode_ == BrowserMode::PickCover  ? "Choose Cover"
                        : browser_mode_ == BrowserMode::PickGbRom  ? "Choose GB ROM"
                        : browser_mode_ == BrowserMode::PickGbSave ? "Choose GB Save"
                                                                   : "Open";
    std::string subtitle = browser_mode_ == BrowserMode::AddFolder ? "Add a ROM folder to the library"
                           : browser_mode_ == BrowserMode::PickCover
                               ? ("Pick PNG / JPG / BMP for " +
                                  (selected_game_ < games_.size() ? games_[selected_game_].title : std::string("game")))
                           : browser_mode_ == BrowserMode::PickGbRom
                               ? ("Pick .gb / .gbc for Player " + std::to_string(transfer_pak_player_ + 1))
                           : browser_mode_ == BrowserMode::PickGbSave
                               ? ("Pick .sav / .ram for Player " + std::to_string(transfer_pak_player_ + 1))
                               : "Pick one ROM to play";
    draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, title);
    const float title_w = ui_font_->CalcTextSizeA(54.0f * scale_, FLT_MAX, 0.0f, title).x;
    draw->AddText(font_, 28.0f * scale_, ImVec2(at(500, 0).x + title_w + 28 * scale_, at(0, 224).y), rgba(40, 52, 80, 0.7f),
                  subtitle.c_str());
    draw->AddText(font_, 28.0f * scale_, at(500, 262), rgba(232, 32, 24, 1.0f), browser_dir_.empty() ? "Drives" : browser_dir_.c_str());

    ImGui::SetCursorScreenPos(at(480, 305));
    ImGui::BeginChild("##browser", ImVec2(1266 * scale_, 495 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    if (browser_scroll_ == BrowserScroll::Top) {
        ImGui::SetScrollY(0.0f);
    }
    ImDrawList* list = ImGui::GetWindowDrawList();
    int chosen = -1;
    const size_t target_focus = browser_rows_.empty() ? 0 : std::min(browser_focus_index_, browser_rows_.size() - 1);
    for (size_t i = 0; i < browser_rows_.size(); ++i) {
        const BrowserRow& row = browser_rows_[i];
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::InvisibleButton("##entry", ImVec2(1230 * scale_, 68 * scale_), kNav);
        ImGui::PopID();
        if ((browser_focus_pending_ || page_focus_pending_) && i == target_focus) {
            focus_last_item();
            if (browser_scroll_ == BrowserScroll::Top) ImGui::SetScrollY(0.0f);
            else if (browser_scroll_ == BrowserScroll::Center) ImGui::SetScrollHereY(0.5f);
            browser_focus_pending_ = false;
            page_focus_pending_ = false;
            browser_scroll_ = BrowserScroll::None;
        }
        const bool focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (focused) {
            list->AddRectFilled(min, max, rgba(255, 152, 0, row.kind == Kind::AddFolder ? 0.24f : 0.18f), 10.0f * scale_);
            list->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
        } else if (row.kind == Kind::AddFolder) {
            list->AddRectFilled(min, max, rgba(232, 32, 24, 0.08f), 10.0f * scale_);
            list->AddRect(min, max, rgba(232, 32, 24, 0.35f), 10.0f * scale_, 0, 2.0f * scale_);
        }
        static const char* const kIcon[] = {"go-up", "folder-games", "home", "drive", "folder", "rom", "archive", "rom", "rom", "computer"};
        const Texture& icon = tela_[kIcon[static_cast<int>(row.kind)]];
        if (icon.texture) {
            const float size = 52.0f * scale_;
            const ImVec2 p(min.x + 16 * scale_, min.y + 8 * scale_);
            list->AddImage(texture_id(icon.texture), p, ImVec2(p.x + size, p.y + size));
        }
        const bool action_row = row.kind == Kind::AddFolder || row.kind == Kind::Picker;
        list->AddText(ui_font_, 32.0f * scale_, ImVec2(min.x + 88 * scale_, min.y + 15 * scale_),
                      action_row ? rgba(232, 32, 24, 1.0f) : kInk, row.name.c_str());
        if (row.kind == Kind::AddFolder) {
            const float badge_h = 28.0f * scale_;
            const float badge_w = pad_btn_width(badge_h, PadBtn::X);
            draw_pad_btn(list, font_, ImVec2(max.x - badge_w - 22 * scale_, min.y + (max.y - min.y - badge_h) * 0.5f),
                         badge_h, PadBtn::X, 1.0f);
        }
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
    const bool can_quick_add = browser_mode_ == BrowserMode::AddFolder && !browser_dir_.empty();
    if (can_quick_add) {
        draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                      {{PadBtn::A, "Open"}, {PadBtn::X, "Add this folder"}, {PadBtn::B, "Up / Back"}});
    } else {
        draw_hint_bar(draw, font_, at(500, 844), scale_, 1.0f,
                      {{PadBtn::A, "Open"}, {PadBtn::B, "Up / Back"}});
    }

    auto add_folder_and_close = [&](const std::string& path) {
        sfx_.play(Sfx::Confirm);
        suppress_move_sfx_ = true;
        library_.add_folder(path);
        notice_ = "Added " + path + " to the library.";
        page_ = welcome_active_ ? Page::Welcome : Page::Games;
        (welcome_active_ ? page_focus_pending_ : focus_pending_) = true;
    };

    Action action = Action::None;
    if (chosen >= 0) {
        const BrowserRow row = browser_rows_[static_cast<size_t>(chosen)];  // copy: browse_to rebuilds the list
        suppress_move_sfx_ = true;
        switch (row.kind) {
        case Kind::Parent: {
            sfx_.play(Sfx::Back);
            const std::string previous_dir = browser_dir_;
            const std::filesystem::path path = widen(previous_dir);
            browse_to(path == path.root_path() ? std::string() : narrow(path.parent_path().wstring()), previous_dir);
            break;
        }
        case Kind::AddFolder:
            add_folder_and_close(row.path);
            break;
        case Kind::Home:
        case Kind::Drive:
        case Kind::Folder:
            sfx_.play(Sfx::Confirm);
            browse_to(row.path);
            break;
        case Kind::Rom:
        case Kind::Archive:
            sfx_.play(Sfx::Launch);
            launch_path_ = row.path;
            action = Action::Launch;
            break;
        case Kind::Image:
            sfx_.play(Sfx::Confirm);
            apply_picked_cover(row.path);
            break;
        case Kind::File: {
            const bool is_ram = (browser_mode_ == BrowserMode::PickGbSave);
            std::string err;
            const std::string staged =
                stage_transfer_pak_file(options_.local_root, transfer_pak_player_, is_ram, row.path, err);
            if (staged.empty()) {
                notice_ = err;
            } else {
                const std::string ptr = (is_ram ? "/input/gb_ram_path/" : "/input/gb_rom_path/") +
                                        std::to_string(transfer_pak_player_);
                if (gopher64_uwp_config_set_str(ptr.c_str(), staged.c_str())) {
                    sfx_.play(Sfx::Confirm);
                    settings_str_[ptr] = staged;
                    notice_ = "Updated Player " + std::to_string(transfer_pak_player_ + 1) +
                              (is_ram ? " GB Save." : " GB ROM.");
                } else {
                    notice_ = std::string("Cannot save Transfer Pak path: ") + gopher64_uwp_last_error();
                }
            }
            page_ = Page::Input;
            page_focus_pending_ = true;
            break;
        }
        case Kind::Picker:
            sfx_.play(Sfx::Confirm);
            action = browser_mode_ == BrowserMode::PickCover ? Action::PickCover : Action::OpenRom;
            break;
        }
    } else if (!busy && can_quick_add && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)) {
        add_folder_and_close(browser_dir_);
    } else if (!busy && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
        if (browser_dir_.empty()) {
            if (browser_mode_ == BrowserMode::PickCover) {
                page_ = Page::GameDetails;
                page_focus_pending_ = true;
            } else if (browser_mode_ == BrowserMode::PickGbRom || browser_mode_ == BrowserMode::PickGbSave) {
                page_ = Page::Input;
                page_focus_pending_ = true;
            } else if (welcome_active_) {
                page_ = Page::Welcome;
                page_focus_pending_ = true;
            } else {
                page_ = Page::Games;
                focus_pending_ = true;
            }
        } else {
            const std::string previous_dir = browser_dir_;
            const std::filesystem::path path = widen(previous_dir);
            browse_to(path == path.root_path() ? std::string() : narrow(path.parent_path().wstring()), previous_dir);
        }
    }
    return action;
}
}  // namespace g64shell
