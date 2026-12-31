#pragma once
// Port-owned: in-game pause menu. src/ui/uwp/pause.rs owns the loop and applies the actions;
// this side owns navigation and drawing. Keep the types in step with pause.rs. (D-45)

#include <cstdint>

enum G64PauseButton : uint32_t {
    G64_PAUSE_UP = 1 << 0,
    G64_PAUSE_DOWN = 1 << 1,
    G64_PAUSE_LEFT = 1 << 2,
    G64_PAUSE_RIGHT = 1 << 3,
    G64_PAUSE_ACCEPT = 1 << 4,
    G64_PAUSE_BACK = 1 << 5,
    G64_PAUSE_CLOSE = 1 << 6,  // View or Start
};

enum G64PauseAction : int32_t {
    G64_PAUSE_NONE = 0,
    G64_PAUSE_RESUME = 1,
    G64_PAUSE_SAVE = 2,
    G64_PAUSE_LOAD = 3,
    G64_PAUSE_RESET = 4,
    G64_PAUSE_EXIT = 5,
    G64_PAUSE_RESTART = 6,  // a setting needs a new renderer: restart it and restore the game
    G64_PAUSE_CHANGED = 7,  // a setting changed; the menu stays open
};

enum G64PauseSetting {
    G64_SET_UPSCALE,
    G64_SET_FILTER,
    G64_SET_CRT,
    G64_SET_SSAA,
    G64_SET_INTEGER,
    G64_SET_WIDESCREEN,
    G64_SET_VSYNC,
    G64_SET_FPS,
    G64_SET_COUNT
};

struct G64PauseState {
    int64_t saved_at[10];  // Unix seconds of each savestate slot, 0 = empty
    int32_t slot;
    int32_t settings[G64_SET_COUNT];
};

extern "C" {
void g64_pause_set_assets(const char* assets_root);  // UTF-8, the packaged shell folder
void g64_pause_set_exit_to_frontend(bool enabled);   // true when launched from a frontend with launchOnExit
bool g64_pause_open(const G64PauseState* state, const char* title);
int32_t g64_pause_frame(G64PauseState* state, uint32_t buttons, uint64_t now_ms, int32_t width, int32_t height);
void g64_pause_close();
// The lists are filled right after opening. Cheat choice 0 is off, then one choice per option, or 1 for
// a cheat without options. Strings are copied.
void g64_pause_add_cheat(const char* name, const char* note, const char* const* options, int32_t option_count, int32_t choice);
int32_t g64_pause_cheat_choice(int32_t index);
void g64_pause_add_achievement(const char* title, const char* description, const char* progress, uint32_t points, bool unlocked);
void g64_pause_set_achievements_message(const char* message);  // why the list is empty
// Premultiplied RGBA, or null while the menu is closed. `generation` changes with the pixels.
const uint8_t* g64_uwp_pause_pixels(int32_t* width, int32_t* height, uint64_t* generation);
}
