// Port-owned. See pause_menu.h.
#include "pause_menu.h"

#include <algorithm>
#include <cfloat>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "pad_glyphs.h"
#include "soft_raster.h"

namespace {

constexpr float kCanvasW = 1920.0f, kCanvasH = 1080.0f;
constexpr float kLeft = 540.0f, kRight = 1380.0f, kTop = 150.0f, kBottom = 930.0f;
constexpr float kRowTop = 316.0f, kRowH = 60.0f;
constexpr int kListRows = 8;
constexpr uint64_t kRepeatDelayMs = 380, kRepeatMs = 110, kFastRepeatMs = 40;
constexpr int kFastRepeatAfter = 8;
constexpr uint32_t kRepeatable = G64_PAUSE_UP | G64_PAUSE_DOWN | G64_PAUSE_LEFT | G64_PAUSE_RIGHT;

constexpr ImU32 kInk = IM_COL32(40, 52, 80, 255);
constexpr ImU32 kRed = IM_COL32(232, 32, 24, 255);
constexpr ImU32 kMuted = IM_COL32(40, 52, 80, 190);
constexpr ImU32 kGreen = IM_COL32(16, 130, 52, 255);

enum MainRow { kResume, kSave, kLoad, kCheats, kAchievements, kSettings, kReset, kExit, kMainRows };
enum class Page { Main, Settings, Cheats, Achievements };
enum Filter { kAll, kToDo, kDone, kFilters };

struct Cheat {
    std::string name, note;
    std::vector<std::string> options;
    int32_t choice = 0;
    int32_t last_choice = 1;  // what A turns back on
};
struct Achievement {
    std::string title, description, progress;
    uint32_t points;
    bool unlocked;
};

struct Setting {
    const char* label;
    std::vector<std::pair<int32_t, const char*>> values;
    bool needs_restart;
    const char* help;
};
const std::vector<std::pair<int32_t, const char*>> kOnOff = {{0, "Off"}, {1, "On"}};
// Same order as G64PauseSetting.
const Setting kSettingRows[G64_SET_COUNT] = {
    {"Resolution", {{1, "1x"}, {2, "2x"}, {4, "4x"}, {8, "8x"}}, true, "2x and above can slow down some games. 4x and 8x are the heaviest."},
    {"Scaling Filter", {{0, "Nearest"}, {2, "Sharp Bilinear"}, {1, "Bilinear"}}, false, "How the picture is enlarged to fill the screen."},
    {"CRT Shader", kOnOff, false, "CRT-style scanlines on the game picture."},
    {"SSAA Downscaling", kOnOff, true, "Renders at the higher resolution, then scales down for smoother edges."},
    {"Integer Scaling", kOnOff, false, "Scales by whole numbers only: sharp pixels, black borders."},
    {"Widescreen (stretch)", kOnOff, false, "Stretches the 4:3 picture to 16:9."},
    {"VSync", kOnOff, true, "Presents in step with the TV refresh."},
    {"Show FPS", kOnOff, false, "Shows the frame rate in a corner of the picture."},
};

std::filesystem::path assets_root;
bool exit_to_frontend = false;

struct Menu {
    ImGuiContext* context = nullptr;
    ImFont* text = nullptr;
    ImFont* title_font = nullptr;
    g64shell::SoftRaster raster;
    uint64_t generation = 0;
    std::string title;
    int32_t applied[G64_SET_COUNT] = {};
    std::vector<Cheat> cheats;
    std::vector<Achievement> achievements;
    std::string achievements_message = "This game has no achievements yet.";
    int filter = kAll;
    std::vector<int> shown;  // achievements that pass the filter
    bool cheat_turned_off = false;
    Page page = Page::Main;
    int row = 0;
    int scroll = 0;
    int confirm = -1;  // main row waiting for a second press
    bool dirty = true;
    int drawn_w = 0, drawn_h = 0;
    uint32_t held = ~0u;  // buttons still down from before the menu opened are ignored
    uint64_t repeat_at = 0;
    int repeats = 0;
};
std::unique_ptr<Menu> menu;
uint64_t next_generation = 0;

class ContextScope {
public:
    explicit ContextScope(ImGuiContext* context) : previous_(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(context); }
    ~ContextScope() { ImGui::SetCurrentContext(previous_); }

private:
    ImGuiContext* previous_;
};

ImFont* load_font(const wchar_t* name, float size) {
    std::ifstream file(assets_root / L"fonts" / name, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return ImGui::GetIO().Fonts->AddFontDefault();
    void* owned = IM_ALLOC(bytes.size());  // the atlas frees it
    std::memcpy(owned, bytes.data(), bytes.size());
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(owned, static_cast<int>(bytes.size()), size);
}

bool restart_pending(const G64PauseState& state) {
    for (int i = 0; i < G64_SET_COUNT; ++i)
        if (kSettingRows[i].needs_restart && state.settings[i] != menu->applied[i]) return true;
    return false;
}

std::string slot_text(const G64PauseState& state) {
    std::string text = "<  Slot " + std::to_string(state.slot) + "  >   ";
    const time_t saved = static_cast<time_t>(state.saved_at[state.slot]);
    tm local = {};
    char date[32] = {};
    if (!saved || localtime_s(&local, &saved) || !std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local)) return text + "Empty";
    return text + date;
}

const char* setting_text(int index, int32_t value) {
    for (const auto& option : kSettingRows[index].values)
        if (option.first == value) return option.second;
    return "Custom";
}

void step_setting(int index, int step, int32_t& value) {
    const auto& values = kSettingRows[index].values;
    const int count = static_cast<int>(values.size());
    int current = 0;
    while (current < count && values[current].first != value) ++current;
    value = values[current == count ? 0 : (current + step + count) % count].first;
}

// Presses since the last frame, with auto-repeat for the directions.
uint32_t pressed_buttons(uint32_t buttons, uint64_t now) {
    uint32_t pressed = buttons & ~menu->held;
    if (pressed) {
        menu->repeat_at = now + kRepeatDelayMs;
        menu->repeats = 0;
    } else if ((buttons & kRepeatable & menu->held) && menu->repeat_at && now >= menu->repeat_at) {
        pressed = buttons & kRepeatable;
        // Long lists speed up while Up or Down is held.
        const bool fast = (pressed & (G64_PAUSE_UP | G64_PAUSE_DOWN)) && ++menu->repeats > kFastRepeatAfter;
        menu->repeat_at = now + (fast ? kFastRepeatMs : kRepeatMs);
    }
    menu->held = buttons;
    return pressed;
}

void open_page(Page page) {
    menu->page = page;
    menu->cheat_turned_off = false;
    menu->row = 0;
    menu->scroll = 0;
}

void filter_achievements() {
    menu->shown.clear();
    for (size_t i = 0; i < menu->achievements.size(); ++i)
        if (menu->filter == kAll || menu->achievements[i].unlocked == (menu->filter == kDone)) menu->shown.push_back(static_cast<int>(i));
    menu->row = menu->scroll = 0;
}

int cheats_on() {
    return static_cast<int>(std::count_if(menu->cheats.begin(), menu->cheats.end(), [](const Cheat& cheat) { return cheat.choice > 0; }));
}
int achievements_done() {
    return static_cast<int>(std::count_if(menu->achievements.begin(), menu->achievements.end(), [](const Achievement& item) { return item.unlocked; }));
}

int row_count() {
    switch (menu->page) {
    case Page::Settings: return G64_SET_COUNT;
    case Page::Cheats: return static_cast<int>(menu->cheats.size());
    case Page::Achievements: return static_cast<int>(menu->shown.size());
    default: return kMainRows;
    }
}

G64PauseAction update_main(G64PauseState& state, uint32_t pressed) {
    const int step = (pressed & G64_PAUSE_RIGHT) ? 1 : (pressed & G64_PAUSE_LEFT) ? -1 : 0;
    if (step && (menu->row == kSave || menu->row == kLoad)) {
        state.slot = (state.slot + step + 10) % 10;
        menu->confirm = -1;
    }
    if (pressed & G64_PAUSE_BACK) {
        if (menu->confirm < 0) return G64_PAUSE_RESUME;
        menu->confirm = -1;
        return G64_PAUSE_NONE;
    }
    if (!(pressed & G64_PAUSE_ACCEPT)) return G64_PAUSE_NONE;
    const bool confirmed = menu->confirm == menu->row;
    switch (menu->row) {
    case kResume: return G64_PAUSE_RESUME;
    case kSave:
        if (!state.saved_at[state.slot] || confirmed) return G64_PAUSE_SAVE;
        break;
    case kLoad:
        if (!state.saved_at[state.slot]) return G64_PAUSE_NONE;
        if (confirmed) return G64_PAUSE_LOAD;
        break;
    case kSettings:
        open_page(Page::Settings);
        return G64_PAUSE_NONE;
    case kCheats:
        open_page(Page::Cheats);
        return G64_PAUSE_NONE;
    case kAchievements:
        open_page(Page::Achievements);
        filter_achievements();
        return G64_PAUSE_NONE;
    case kReset:
        if (confirmed) return G64_PAUSE_RESET;
        break;
    case kExit: return G64_PAUSE_EXIT;
    default: return G64_PAUSE_NONE;
    }
    menu->confirm = menu->row;
    return G64_PAUSE_NONE;
}

G64PauseAction update_settings(G64PauseState& state, uint32_t pressed) {
    if (pressed & G64_PAUSE_BACK) {
        if (restart_pending(state)) return G64_PAUSE_RESTART;
        open_page(Page::Main);
        menu->row = kSettings;
        return G64_PAUSE_NONE;
    }
    const int step = (pressed & (G64_PAUSE_RIGHT | G64_PAUSE_ACCEPT)) ? 1 : (pressed & G64_PAUSE_LEFT) ? -1 : 0;
    if (!step) return G64_PAUSE_NONE;
    step_setting(menu->row, step, state.settings[menu->row]);
    return G64_PAUSE_CHANGED;
}

void update_cheats(uint32_t pressed) {
    if (pressed & G64_PAUSE_BACK) {
        open_page(Page::Main);
        menu->row = kCheats;
        return;
    }
    if (menu->cheats.empty()) return;
    Cheat& cheat = menu->cheats[menu->row];
    const int choices = std::max<int>(1, static_cast<int>(cheat.options.size())) + 1;
    const bool was_on = cheat.choice > 0;
    if (pressed & G64_PAUSE_ACCEPT) cheat.choice = was_on ? 0 : cheat.last_choice;
    else if (pressed & G64_PAUSE_RIGHT) cheat.choice = (cheat.choice + 1) % choices;
    else if (pressed & G64_PAUSE_LEFT) cheat.choice = (cheat.choice + choices - 1) % choices;
    if (cheat.choice) cheat.last_choice = cheat.choice;
    menu->cheat_turned_off = was_on && !cheat.choice;
}

void update_achievements(uint32_t pressed) {
    if (pressed & G64_PAUSE_BACK) {
        open_page(Page::Main);
        menu->row = kAchievements;
        return;
    }
    const int step = (pressed & (G64_PAUSE_RIGHT | G64_PAUSE_ACCEPT)) ? 1 : (pressed & G64_PAUSE_LEFT) ? kFilters - 1 : 0;
    if (!step || menu->achievements.empty()) return;
    menu->filter = (menu->filter + step) % kFilters;
    filter_achievements();
}

G64PauseAction update(G64PauseState& state, uint32_t pressed) {
    if (!pressed) return G64_PAUSE_NONE;
    menu->dirty = true;
    if (pressed & G64_PAUSE_CLOSE) return restart_pending(state) ? G64_PAUSE_RESTART : G64_PAUSE_RESUME;
    const int rows = row_count();
    if (pressed & (G64_PAUSE_UP | G64_PAUSE_DOWN)) {
        if (!rows) return G64_PAUSE_NONE;
        menu->row = (menu->row + ((pressed & G64_PAUSE_DOWN) ? 1 : rows - 1)) % rows;
        menu->scroll = std::clamp(menu->scroll, std::max(0, menu->row - kListRows + 1), menu->row);
        menu->confirm = -1;
        menu->cheat_turned_off = false;
        return G64_PAUSE_NONE;
    }
    switch (menu->page) {
    case Page::Settings: return update_settings(state, pressed);
    case Page::Cheats: update_cheats(pressed); return G64_PAUSE_NONE;
    case Page::Achievements: update_achievements(pressed); return G64_PAUSE_NONE;
    default: return update_main(state, pressed);
    }
}

struct Painter {
    ImDrawList* draw;
    float scale;
    ImVec2 origin;
    ImVec2 at(float x, float y) const { return ImVec2(origin.x + x * scale, origin.y + y * scale); }
    float text_width(ImFont* font, float size, const char* text) const {
        return font->CalcTextSizeA(size * scale, FLT_MAX, 0.0f, text).x / scale;
    }
    void text(ImFont* font, float size, float x, float y, ImU32 color, const std::string& value, float wrap = 0.0f) const {
        const ImVec2 p = at(x, y);
        g64shell::rich_text(draw, font, size * scale, ImVec2(std::floor(p.x), std::floor(p.y)), color, value.c_str(), wrap * scale);
    }
    // Returns the x after the hint.
    float hint(float x, float y, g64shell::PadBtn button, const char* label) const {
        const float width = g64shell::draw_pad_btn(draw, menu->text, at(x, y), 32.0f * scale, button, 1.0f) / scale;
        text(menu->text, 26.0f, x + width + 10, y + 2, kInk, label);
        return x + width + 10 + text_width(menu->text, 26.0f, label) + 30;
    }
    void row(int index, const std::string& label, const std::string& value, ImU32 color, ImU32 value_color = kRed) const {
        const float top = kRowTop + (index - menu->scroll) * kRowH;
        if (menu->row == index) {
            draw->AddRectFilled(at(kLeft + 24, top), at(kRight - 24, top + kRowH - 6), IM_COL32(255, 152, 0, 46), 10.0f * scale);
            draw->AddRect(at(kLeft + 24, top), at(kRight - 24, top + kRowH - 6), IM_COL32(255, 152, 0, 255), 10.0f * scale, 0, 3.0f * scale);
        }
        text(menu->title_font, 32.0f, kLeft + 48, top + 10, color, label);
        if (!value.empty()) text(menu->text, 30.0f, kRight - 48 - text_width(menu->text, 30.0f, value.c_str()), top + 11, value_color, value);
    }
};

std::string fit(const Painter& p, ImFont* font, float size, std::string text, float width) {
    if (p.text_width(font, size, text.c_str()) <= width) return text;
    while (!text.empty() && p.text_width(font, size, (text + "...").c_str()) > width) {
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
        if (!text.empty()) text.pop_back();
    }
    return text + "...";
}

// Shortens text until it wraps to at most two lines.
std::string two_lines(const Painter& p, ImFont* font, float size, std::string text, float width) {
    const float limit = font->CalcTextSizeA(size * p.scale, FLT_MAX, 0.0f, "A\nA").y + 1.0f;
    const auto fits = [&](const std::string& value) {
        return g64shell::rich_text_size(font, size * p.scale, value.c_str(), width * p.scale).y <= limit;
    };
    if (fits(text)) return text;
    while (!text.empty() && !fits(text + "...")) {
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
        if (!text.empty()) text.pop_back();
    }
    return text + "...";
}

// A list row whose label is shortened to leave room for the value. True when it was shortened.
bool list_row(const Painter& p, int index, const std::string& label, std::string value, ImU32 color, ImU32 value_color) {
    constexpr float kInner = kRight - kLeft - 96;
    value = fit(p, menu->text, 30.0f, value, kInner * 0.45f);
    const std::string shown = fit(p, menu->title_font, 32.0f, label, kInner - p.text_width(menu->text, 30.0f, value.c_str()) - 24);
    p.row(index, shown, value, color, value_color);
    return shown != label;
}

void list_frame(const Painter& p, int count) {
    if (!count) return;
    const std::string position = std::to_string(menu->row + 1) + " / " + std::to_string(count);
    p.text(menu->text, 28.0f, kRight - 48 - p.text_width(menu->text, 28.0f, position.c_str()), kTop + 62, kMuted, position);
    if (count <= kListRows) return;
    const float height = kListRows * kRowH - 6, bar = std::max(30.0f, height * kListRows / count);
    const float top = kRowTop + (height - bar) * menu->scroll / (count - kListRows);
    p.draw->AddRectFilled(p.at(kRight - 16, kRowTop), p.at(kRight - 10, kRowTop + height), IM_COL32(40, 52, 80, 40), 3.0f * p.scale);
    p.draw->AddRectFilled(p.at(kRight - 16, top), p.at(kRight - 10, top + bar), IM_COL32(255, 152, 0, 255), 3.0f * p.scale);
}

void empty_message(const Painter& p, const std::string& message) {
    p.text(menu->text, 30.0f, kLeft + 48, kRowTop + 20, kInk, message, kRight - kLeft - 96);
}

std::string paint_cheats(const Painter& p) {
    const int count = static_cast<int>(menu->cheats.size());
    list_frame(p, count);
    if (!count) {
        empty_message(p, "There are no cheats for this version of the game.");
        return "";
    }
    std::string help;
    for (int i = menu->scroll; i < std::min(count, menu->scroll + kListRows); ++i) {
        const Cheat& cheat = menu->cheats[i];
        const std::string choice = !cheat.choice ? "Off" : cheat.options.empty() ? "On" : cheat.options[cheat.choice - 1];
        const bool shortened = list_row(p, i, cheat.name, "<  " + choice + "  >", kInk, cheat.choice ? kGreen : kMuted);
        if (i == menu->row) help = shortened && !cheat.note.empty() ? cheat.name + ": " + cheat.note : shortened ? cheat.name : cheat.note;
    }
    if (menu->cheat_turned_off) return "Off. Some effects can stay until you reset the game or load a state.";
    return help.empty() ? "Changes start when you go back to the game." : help;
}

std::string paint_achievements(const Painter& p) {
    if (menu->achievements.empty()) {
        empty_message(p, menu->achievements_message);
        return "";
    }
    const int count = static_cast<int>(menu->shown.size());
    list_frame(p, count);
    if (!count) {
        empty_message(p, menu->filter == kDone ? "None unlocked yet." : "All done. You unlocked every achievement in this game.");
        return "";
    }
    std::string help;
    for (int i = menu->scroll; i < std::min(count, menu->scroll + kListRows); ++i) {
        const Achievement& item = menu->achievements[menu->shown[i]];
        const std::string value = item.unlocked ? "Unlocked" : !item.progress.empty() ? item.progress : std::to_string(item.points) + " pts";
        const bool shortened = list_row(p, i, item.title, value, item.unlocked ? kGreen : kInk, item.unlocked ? kGreen : kMuted);
        if (i == menu->row) help = (shortened ? item.title + ": " : "") + item.description + " (" + std::to_string(item.points) + " points)";
    }
    return help;
}

std::string subtitle() {
    if (menu->page == Page::Cheats && !menu->cheats.empty()) return std::to_string(cheats_on()) + " of " + std::to_string(menu->cheats.size()) + " on";
    if (menu->page != Page::Achievements || menu->achievements.empty()) return menu->title;
    uint32_t earned = 0, total = 0;
    for (const Achievement& item : menu->achievements) {
        total += item.points;
        if (item.unlocked) earned += item.points;
    }
    static const char* const kFilterNames[kFilters] = {"All", "To do", "Unlocked"};
    return std::to_string(achievements_done()) + " of " + std::to_string(menu->achievements.size()) + " unlocked,  " + std::to_string(earned) + " of " +
           std::to_string(total) + " points     <  " + kFilterNames[menu->filter] + "  >";
}

void paint(const Painter& p, const G64PauseState& state) {
    p.draw->AddRectFilled(p.at(kLeft + 8, kTop + 12), p.at(kRight + 8, kBottom + 12), IM_COL32(0, 0, 0, 90), 18.0f * p.scale);
    p.draw->AddRectFilled(p.at(kLeft, kTop), p.at(kRight, kBottom), IM_COL32(248, 250, 255, 246), 18.0f * p.scale);
    static constexpr ImU32 kBar[4] = {IM_COL32(0, 40, 160, 255), IM_COL32(16, 140, 56, 255), IM_COL32(232, 32, 24, 255), IM_COL32(248, 184, 0, 255)};
    const float segment = (kRight - kLeft - 48) / 4;
    for (int i = 0; i < 4; ++i)
        p.draw->AddRectFilled(p.at(kLeft + 24 + i * segment, kTop + 20), p.at(kLeft + 24 + (i + 1) * segment, kTop + 28), kBar[i]);

    static const char* const kTitles[] = {"Paused", "Settings", "Cheats", "Achievements"};
    p.text(menu->title_font, 54.0f, kLeft + 46, kTop + 46, kInk, kTitles[static_cast<int>(menu->page)]);
    p.text(menu->text, 28.0f, kLeft + 48, kTop + 110, kMuted, fit(p, menu->text, 28.0f, subtitle(), kRight - kLeft - 96));

    std::string help;
    if (menu->page == Page::Settings) {
        for (int i = 0; i < G64_SET_COUNT; ++i)
            p.row(i, kSettingRows[i].label, std::string("<  ") + setting_text(i, state.settings[i]) + "  >", kInk);
        help = kSettingRows[menu->row].help;
        if (restart_pending(state)) {
            help = "Press {B} to apply. The picture restarts and your game continues from this point.";
            if (menu->row == G64_SET_UPSCALE && state.settings[G64_SET_UPSCALE] > menu->applied[G64_SET_UPSCALE])
                help = "This can slow down some games. Press {B} to apply and continue from this point.";
        }
        else if (kSettingRows[menu->row].needs_restart) help += " Changing this restarts the picture.";
    } else if (menu->page == Page::Cheats) {
        help = paint_cheats(p);
    } else if (menu->page == Page::Achievements) {
        help = paint_achievements(p);
    } else {
        const bool empty = !state.saved_at[state.slot];
        p.row(kResume, "Resume", "", kInk);
        p.row(kSave, "Save State", slot_text(state), kInk);
        p.row(kLoad, "Load State", slot_text(state), empty ? IM_COL32(40, 52, 80, 110) : kInk);
        const int on = cheats_on();
        p.row(kCheats, "Cheats", menu->cheats.empty() ? "None for this game" : on ? std::to_string(on) + " on" : "Off", kInk, on ? kGreen : kMuted);
        p.row(kAchievements, "Achievements",
              menu->achievements.empty() ? "" : std::to_string(achievements_done()) + " / " + std::to_string(menu->achievements.size()), kInk, kGreen);
        p.row(kSettings, "Settings", "", kInk);
        p.row(kReset, "Reset Game", "", kInk);
        p.row(kExit, exit_to_frontend ? "Exit to Frontend" : "Exit to Library", "", kInk);
        static const char* const kHelp[kMainRows] = {
            "Continue playing.", "Left and Right choose the slot.", "Left and Right choose the slot.",
            "Turn cheats on or off without leaving the game.", "See what you unlocked and what is left.",
            "Picture options for all games.", "Restart the game, like the console's Reset button.",
            "Go back to your games. Choose Resume there to continue from this point."};
        help = (menu->row == kExit && exit_to_frontend) ? "Close the game and return to the frontend." : kHelp[menu->row];
        if (menu->row == kLoad && empty) help = "This slot is empty. Left and Right choose another one.";
        if (menu->confirm == kSave) help = "This slot already has a save. Press {A} again to replace it.";
        if (menu->confirm == kLoad) help = "Progress since your last save will be lost. Press {A} again to load.";
        if (menu->confirm == kReset) help = "Unsaved progress will be lost. Press {A} again to reset.";
    }
    p.text(menu->text, 26.0f, kLeft + 48, kBottom - 118, menu->confirm >= 0 || menu->cheat_turned_off ? kRed : kMuted,
           two_lines(p, menu->text, 26.0f, help, kRight - kLeft - 96), kRight - kLeft - 96);
    static const char* const kAccept[] = {"Select", "Change", "On / Off", "Filter"};
    float x = p.hint(kLeft + 48, kBottom - 52, g64shell::PadBtn::A, kAccept[static_cast<int>(menu->page)]);
    const bool apply = restart_pending(state);
    x = p.hint(x, kBottom - 52, g64shell::PadBtn::B, apply ? "Apply" : menu->page != Page::Main ? "Back" : "Resume");
    p.hint(x, kBottom - 52, g64shell::PadBtn::View, apply ? "Apply" : "Resume");
}

void render(const G64PauseState& state, int width, int height) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    const float scale = std::min(width / kCanvasW, height / kCanvasH);
    paint({ImGui::GetForegroundDrawList(), scale, ImVec2((width - kCanvasW * scale) * 0.5f, (height - kCanvasH * scale) * 0.5f)}, state);
    ImGui::Render();
    g64shell::SoftRaster::update_textures();
    menu->raster.begin(width, height, 0.55f);
    menu->raster.draw(ImGui::GetDrawData());
    menu->generation = ++next_generation;
}

}  // namespace

extern "C" {

void g64_pause_set_assets(const char* root) { assets_root = std::filesystem::u8path(root ? root : ""); }
void g64_pause_set_exit_to_frontend(bool enabled) { exit_to_frontend = enabled; }

bool g64_pause_open(const G64PauseState* state, const char* title) {
    if (!state || menu) return false;
    menu = std::make_unique<Menu>();
    std::copy(std::begin(state->settings), std::end(state->settings), menu->applied);
    menu->title = title ? title : "";
    ImGuiContext* previous = ImGui::GetCurrentContext();
    menu->context = ImGui::CreateContext();
    ImGui::SetCurrentContext(previous);
    ContextScope scope(menu->context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    menu->text = load_font(L"ChiKareGo2.ttf", 32.0f);
    menu->title_font = load_font(L"contm.ttf", 36.0f);
    return true;
}

int32_t g64_pause_frame(G64PauseState* state, uint32_t buttons, uint64_t now_ms, int32_t width, int32_t height) {
    if (!menu || !state || width <= 0 || height <= 0) return G64_PAUSE_NONE;
    state->slot = std::clamp(state->slot, 0, 9);
    ContextScope scope(menu->context);
    const G64PauseAction action = update(*state, pressed_buttons(buttons, now_ms));
    // The GPU scales the image up on a 4K output.
    const float fit_scale = std::min({1.0f, kCanvasW / width, kCanvasH / height});
    const int w = std::max(1, static_cast<int>(width * fit_scale)), h = std::max(1, static_cast<int>(height * fit_scale));
    if (menu->dirty || w != menu->drawn_w || h != menu->drawn_h) {
        render(*state, w, h);
        menu->dirty = false;
        menu->drawn_w = w;
        menu->drawn_h = h;
    }
    return action;
}

void g64_pause_close() {
    if (!menu) return;
    {
        ContextScope scope(menu->context);
        g64shell::SoftRaster::update_textures(true);
    }
    ImGui::DestroyContext(menu->context);
    menu.reset();
}

void g64_pause_add_cheat(const char* name, const char* note, const char* const* options, int32_t option_count, int32_t choice) {
    if (!menu || !name) return;
    Cheat cheat;
    for (const char* c = name; *c; ++c) cheat.name += *c == '\\' ? std::string(" / ") : std::string(1, *c);
    cheat.note = note ? note : "";
    if (option_count > 0) cheat.options.assign(options, options + option_count);
    cheat.choice = std::clamp(choice, 0, std::max(1, option_count));
    if (cheat.choice) cheat.last_choice = cheat.choice;
    menu->cheats.push_back(std::move(cheat));
}

int32_t g64_pause_cheat_choice(int32_t index) {
    return menu && index >= 0 && index < static_cast<int32_t>(menu->cheats.size()) ? menu->cheats[index].choice : 0;
}

void g64_pause_add_achievement(const char* title, const char* description, const char* progress, uint32_t points, bool unlocked) {
    if (menu) menu->achievements.push_back({title ? title : "", description ? description : "", progress ? progress : "", points, unlocked});
}

void g64_pause_set_achievements_message(const char* message) {
    if (menu && message) menu->achievements_message = message;
}

const uint8_t* g64_uwp_pause_pixels(int32_t* width, int32_t* height, uint64_t* generation) {
    if (!menu || !menu->generation) return nullptr;
    *width = menu->raster.width();
    *height = menu->raster.height();
    *generation = menu->generation;
    return menu->raster.pixels();
}
}
