// Port-owned: drives the pause menu through its C ABI and checks every action. Writes pause-*.bmp with
// the menu blended over a synthetic picture. Run through scripts/uwp/shell-preview.ps1.
//   pause_menu_test <out_dir> <assets_root>
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../pause_menu.h"

namespace {
int failures = 0;
uint64_t now_ms = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
}

int32_t frame(G64PauseState& state, uint32_t buttons) {
    now_ms += 16;
    return g64_pause_frame(&state, buttons, now_ms, 1920, 1080);
}
int32_t press(G64PauseState& state, uint32_t button) {
    const int32_t action = frame(state, button);
    frame(state, 0);
    return action;
}

constexpr const char* kLongTitle = "The Legend of Zelda - Ocarina of Time (USA) (Rev 2) with a deliberately long file name.z64";

void open(G64PauseState& state, const char* title = kLongTitle) {
    state = {};
    state.slot = 1;
    state.saved_at[1] = 1798000000;
    state.settings[G64_SET_UPSCALE] = 2;
    state.settings[G64_SET_FILTER] = 2;
    state.settings[G64_SET_VSYNC] = 1;
    check(g64_pause_open(&state, title), "open");
    frame(state, 0);
}

// A made-up race track, so the pictures need no commercial game.
void scene(int x, int y, int w, int h, int out[3]) {
    const float u = (x - w * 0.5f) / h, v = static_cast<float>(y) / h;
    const auto set = [&](int r, int g, int b) { out[0] = r, out[1] = g, out[2] = b; };
    const float hills = 0.46f - 0.07f * std::sin(u * 3.1f + 0.6f) - 0.03f * std::sin(u * 9.0f);
    if (v < hills) return set(70 + static_cast<int>(150 * v), 140 + static_cast<int>(130 * v), 235);
    if (v < 0.52f) return set(46, 118, 76);
    const float depth = 1.0f / (v - 0.50f);
    const float road = std::fabs(u - 0.02f * depth * 0.4f) * depth;
    const bool stripe = std::fmod(depth * 2.0f, 2.0f) < 1.0f;
    if (road < 0.06f && stripe) return set(240, 240, 240);
    if (road < 1.5f) return set(92, 94, 104);
    if (road < 1.7f) return stripe ? set(220, 48, 40) : set(240, 240, 240);
    stripe ? set(74, 168, 72) : set(62, 150, 62);
}

void save(const std::string& path) {
    int32_t w = 0, h = 0;
    uint64_t generation = 0;
    const uint8_t* src = g64_uwp_pause_pixels(&w, &h, &generation);
    if (!src) {
        check(false, "pixels");
        return;
    }
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t* s = src + (static_cast<size_t>(y) * w + x) * 4;
            uint8_t* d = &out[(static_cast<size_t>(y) * w + x) * 4];
            int bg[3];
            scene(x, y, w, h, bg);
            for (int c = 0; c < 3; ++c) {
                check(s[c] <= s[3], "premultiplied");
                d[2 - c] = static_cast<uint8_t>(s[c] + bg[c] * (255 - s[3]) / 255);
            }
            d[3] = 255;
        }
    }
    BITMAPFILEHEADER file = {};
    BITMAPINFOHEADER info = {};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(out.size());
    info.biSize = sizeof(info);
    info.biWidth = w;
    info.biHeight = -h;
    info.biPlanes = 1;
    info.biBitCount = 32;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        check(false, "write bmp");
        return;
    }
    std::fwrite(&file, sizeof(file), 1, f);
    std::fwrite(&info, sizeof(info), 1, f);
    std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string out = argv[1];
    g64_pause_set_assets(argv[2]);
    G64PauseState s;
    int32_t w, h;
    uint64_t first = 0, second = 0;

    open(s);
    check(g64_uwp_pause_pixels(&w, &h, &first) && w == 1920 && h == 1080, "size");
    frame(s, 0);
    g64_uwp_pause_pixels(&w, &h, &second);
    check(first == second, "an idle menu is not redrawn");
    save(out + "/pause-main.bmp");
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_RESUME, "A resumes");
    g64_pause_close();
    check(!g64_uwp_pause_pixels(&w, &h, &first), "closed menu has no pixels");

    open(s);
    check(press(s, G64_PAUSE_BACK) == G64_PAUSE_RESUME, "B resumes");
    check(press(s, G64_PAUSE_CLOSE) == G64_PAUSE_RESUME, "View resumes");
    g64_pause_close();

    open(s);
    press(s, G64_PAUSE_DOWN);
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_NONE, "overwriting asks first");
    save(out + "/pause-overwrite.bmp");
    check(press(s, G64_PAUSE_BACK) == G64_PAUSE_NONE, "B cancels the question");
    press(s, G64_PAUSE_ACCEPT);
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_SAVE && s.slot == 1, "second A saves");
    press(s, G64_PAUSE_RIGHT);
    check(s.slot == 2 && press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_SAVE, "an empty slot saves at once");
    press(s, G64_PAUSE_DOWN);
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_NONE && press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_NONE, "an empty slot never loads");
    press(s, G64_PAUSE_LEFT);
    press(s, G64_PAUSE_ACCEPT);
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_LOAD && s.slot == 1, "load after confirming");
    press(s, G64_PAUSE_LEFT);
    press(s, G64_PAUSE_LEFT);
    check(s.slot == 9, "slots wrap");
    g64_pause_close();

    open(s);
    press(s, G64_PAUSE_UP);
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_EXIT, "last row exits");
    press(s, G64_PAUSE_UP);
    press(s, G64_PAUSE_ACCEPT);
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_RESET, "reset after confirming");
    g64_pause_close();

    open(s);
    for (int i = 0; i < 5; ++i) press(s, G64_PAUSE_DOWN);
    press(s, G64_PAUSE_ACCEPT);
    save(out + "/pause-settings.bmp");
    press(s, G64_PAUSE_DOWN);
    check(press(s, G64_PAUSE_RIGHT) == G64_PAUSE_CHANGED && s.settings[G64_SET_FILTER] == 1, "filter changes");
    check(press(s, G64_PAUSE_BACK) == G64_PAUSE_NONE, "live settings need no restart");
    press(s, G64_PAUSE_ACCEPT);
    press(s, G64_PAUSE_RIGHT);
    check(s.settings[G64_SET_UPSCALE] == 4, "resolution changes");
    save(out + "/pause-restart.bmp");
    press(s, G64_PAUSE_LEFT);
    check(press(s, G64_PAUSE_BACK) == G64_PAUSE_NONE, "undoing the change cancels the restart");
    press(s, G64_PAUSE_ACCEPT);
    press(s, G64_PAUSE_RIGHT);
    check(press(s, G64_PAUSE_BACK) == G64_PAUSE_RESTART, "a new resolution restarts");
    check(press(s, G64_PAUSE_CLOSE) == G64_PAUSE_RESTART, "View applies it too");
    g64_pause_close();

    open(s);
    const char* const lives[] = {"1 Life", "50 Lives", "99 Lives with a very long option name that has to be shortened"};
    for (int i = 0; i < 30; ++i) {
        const std::string name = "Have\\Cheat number " + std::to_string(i) + (i % 3 == 1 ? " with a name that is far too long for a single row of this menu" : "");
        g64_pause_add_cheat(name.c_str(), i % 3 == 1 ? "Press L in the game to use it. This note is long enough to need shortening: it goes on, and on, and on, past the second line of the help text, where the buttons are drawn." : "",
                            lives, i == 1 ? 3 : 0, i == 2 ? 1 : 0);
    }
    for (int i = 0; i < 40; ++i)
        g64_pause_add_achievement(("Achievement number " + std::to_string(i)).c_str(), "Collect every star in the first course without losing a life",
                                  i == 1 ? "3/8" : "", 5, i >= 28);
    frame(s, 0);
    for (int i = 0; i < 3; ++i) press(s, G64_PAUSE_DOWN);
    save(out + "/pause-main-lists.bmp");
    press(s, G64_PAUSE_ACCEPT);
    check(g64_pause_cheat_choice(0) == 0 && g64_pause_cheat_choice(2) == 1 && g64_pause_cheat_choice(99) == 0, "initial cheats");
    check(press(s, G64_PAUSE_ACCEPT) == G64_PAUSE_NONE && g64_pause_cheat_choice(0) == 1, "A turns a cheat on");
    press(s, G64_PAUSE_DOWN);
    press(s, G64_PAUSE_LEFT);
    check(g64_pause_cheat_choice(1) == 3, "Left wraps to the last option");
    save(out + "/pause-cheats.bmp");
    press(s, G64_PAUSE_ACCEPT);
    check(g64_pause_cheat_choice(1) == 0, "A turns it off");
    press(s, G64_PAUSE_ACCEPT);
    check(g64_pause_cheat_choice(1) == 3, "A brings the same option back");
    press(s, G64_PAUSE_RIGHT);
    check(g64_pause_cheat_choice(1) == 0, "Right wraps to off");
    save(out + "/pause-cheats-off.bmp");
    for (int i = 0; i < 2; ++i) press(s, G64_PAUSE_UP);
    press(s, G64_PAUSE_ACCEPT);
    check(g64_pause_cheat_choice(29) == 1, "Up wraps to the last cheat");
    save(out + "/pause-cheats-end.bmp");
    check(press(s, G64_PAUSE_BACK) == G64_PAUSE_NONE, "B goes back to the menu");
    press(s, G64_PAUSE_DOWN);
    press(s, G64_PAUSE_ACCEPT);
    save(out + "/pause-achievements.bmp");
    press(s, G64_PAUSE_LEFT);
    press(s, G64_PAUSE_DOWN);
    save(out + "/pause-achievements-done.bmp");
    check(press(s, G64_PAUSE_CLOSE) == G64_PAUSE_RESUME, "View resumes from a list");
    g64_pause_close();

    // Pictures for README.md.
    open(s, "Alpha Racer");
    const char* const cars[] = {"Turbo Van", "Hover Bike", "Gopher Kart"};
    const struct { const char *name, *note; int options, choice; } demo_cheats[] = {
        {"Always First Place", "", 0, 0}, {"Infinite\\Boost", "Hold Z to boost for as long as you like.", 0, 1},
        {"Infinite\\Continues", "", 0, 1}, {"Moon Gravity", "Press L in a race.", 0, 0}, {"Play As", "Choose the car before the race starts.", 3, 3},
        {"Unlock\\All Cups", "", 0, 0}, {"Unlock\\All Tracks", "", 0, 0}, {"Unlock\\Mirror Mode", "", 0, 0}, {"Weather\\Always Snow", "", 0, 0}};
    for (const auto& c : demo_cheats) g64_pause_add_cheat(c.name, c.note, cars, c.options, c.choice);
    const struct { const char *title, *description, *progress; uint32_t points; bool unlocked; } demo_trophies[] = {
        {"Secret Shortcut", "Take the hidden canyon shortcut on lap 3", "", 25, false}, {"Grand Prix Champion", "Win all 4 cups in Master class", "2/4", 50, false},
        {"Collector", "Find every golden acorn", "37/64", 10, false}, {"Untouchable", "Win a race without touching a wall", "", 10, false},
        {"Pole Position", "Qualify first on Neon Speedway", "", 5, true}, {"Supersonic Lap", "Finish a lap in under 42 seconds", "", 10, true},
        {"First Trophy", "Win any cup", "", 5, true}};
    for (const auto& a : demo_trophies) g64_pause_add_achievement(a.title, a.description, a.progress, a.points, a.unlocked);
    for (int i = 0; i < 3; ++i) press(s, G64_PAUSE_DOWN);
    save(out + "/pause-readme-menu.bmp");
    press(s, G64_PAUSE_ACCEPT);
    press(s, G64_PAUSE_DOWN);
    save(out + "/pause-readme-cheats.bmp");
    press(s, G64_PAUSE_BACK);
    press(s, G64_PAUSE_DOWN);
    press(s, G64_PAUSE_ACCEPT);
    press(s, G64_PAUSE_DOWN);
    save(out + "/pause-readme-achievements.bmp");
    g64_pause_close();

    // Empty lists explain why, and no button does anything unexpected there.
    open(s);
    g64_pause_set_achievements_message("You are not signed in to RetroAchievements. Exit to the library to sign in, then start the game again.");
    for (int i = 0; i < 3; ++i) press(s, G64_PAUSE_DOWN);
    for (int page = 0; page < 2; ++page) {
        press(s, G64_PAUSE_ACCEPT);
        for (uint32_t button : {G64_PAUSE_UP, G64_PAUSE_DOWN, G64_PAUSE_LEFT, G64_PAUSE_RIGHT, G64_PAUSE_ACCEPT})
            check(press(s, button) == G64_PAUSE_NONE, "empty list");
        if (page) save(out + "/pause-achievements-empty.bmp");
        press(s, G64_PAUSE_BACK);
        press(s, G64_PAUSE_DOWN);
    }
    g64_pause_close();

    // Buttons held while opening are ignored until released; held directions repeat.
    s = {};
    g64_pause_open(&s, nullptr);
    check(frame(s, G64_PAUSE_ACCEPT) == G64_PAUSE_NONE && frame(s, G64_PAUSE_ACCEPT) == G64_PAUSE_NONE, "held A is ignored");
    frame(s, 0);
    press(s, G64_PAUSE_DOWN);
    for (int i = 0; i < 40; ++i) frame(s, G64_PAUSE_RIGHT);
    check(s.slot >= 3 && s.slot <= 4, "held direction repeats");
    LARGE_INTEGER a, b, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    for (int i = 0; i < 10; ++i) press(s, G64_PAUSE_DOWN);
    QueryPerformanceCounter(&b);
    std::printf("pause menu redraw: %.1f ms\n", (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart / 10);
    g64_pause_close();

    std::printf("pause_menu_test: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
