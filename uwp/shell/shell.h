#pragma once
// Port-owned (P5 shell): the gamepad-first launcher drawn with ImGui on the host's SDL renderer.
// Layout follows docs/assets/concept-design.png; behaviour is specified in
// docs/xbox-port/20-gui-design-vision.md. WinRT pickers stay in uwp/host/main.cpp; the shell only
// asks for them through Action.

#include <SDL3/SDL.h>
#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "library.h"
#include "metadata.h"
#include "ra.h"
#include "sfx.h"

struct NetplayView;

namespace g64shell {
struct NetplayPage;

// OpenRom / PickCover = the Windows file picker, kept as a fallback when the in-app browser cannot list a drive.
enum class Action { None, OpenRom, PickCover, Launch, LaunchNetplay, Resume, Quit };
struct OptionRow;  // one config.json setting on the Settings/Input pages (shell.cpp)

struct ShellOptions {
    std::filesystem::path local_root;   // LocalState: library list, covers/, staging
    std::filesystem::path assets_root;  // packaged shell art and fonts
    std::string version;
    bool intro = true;                  // boot animation; off when returning from a game
    bool splash_only = false;           // protocol launch: show 3D N + Gopher64 logo splash on black, then finish
    bool enable_network = true;         // auto-download covers and metadata in the background
    bool can_resume = false;            // show "Resume" at top of sidebar when a suspended game snapshot exists
};

class Shell {
public:
    // Call after the ImGui SDL renderer backend is initialised and before the first NewFrame.
    Shell(SDL_Renderer* renderer, ShellOptions options);
    ~Shell();
    Shell(const Shell&) = delete;
    Shell& operator=(const Shell&) = delete;

    // Builds the whole UI; call between ImGui::NewFrame() and ImGui::Render().
    // `busy` disables every action (a picker or a ROM copy is running).
    Action frame(const std::string& status, bool busy);
    bool splash_done() const { return !options_.splash_only || splash_done_; }
    void cancel_splash_only() { options_.splash_only = false; options_.intro = false; splash_done_ = true; }
    const std::string& launch_path() const { return launch_path_; }
    Library& library() { return library_; }
    MetadataStore& metadata() { return metadata_; }
    RetroAchievementsStore& ra() { return ra_; }

    // Called by the host after Action::PickCover completes with a user-picked image path.
    void apply_picked_cover(const std::string& image_path);

    // Netplay (netplay_page.cpp); also used by the live probe.
    void netplay_create(size_t game_index, int players, bool internet);
    bool netplay_join(const std::string& code);
    void netplay_set_name(const std::string& name);
    void open_netplay();

private:
    struct Texture {
        SDL_Texture* texture = nullptr;
        float width = 0, height = 0;
    };
    enum class Page { Games, Browser, Settings, Input, Cheats, RetroAchievements, About, GameDetails, GameTrophies, Welcome, Netplay };
    enum class BrowserMode { AddFolder, OpenRom, PickCover, PickGbRom, PickGbSave };
    enum class OskTarget { None, RaUsername, RaPassword, NetplayName, NetplayCode };
    struct BrowserRow {
        enum class Kind { Parent, AddFolder, Home, Drive, Folder, Rom, Archive, Image, File, Picker } kind;
        std::string name, path;
    };
    struct CheatItem {
        std::string name;
        std::string note;
        bool enabled = false;
        std::string selected;
        std::vector<std::string> options;
    };
    enum class ToastKind { Info, Success, Warning, Error };
    struct Toast {
        std::string text;
        ToastKind kind = ToastKind::Info;
        uint64_t created_ms = 0;
    };

    Texture load(const std::filesystem::path& path);
    const Texture& cover(const Game& game);
    const Texture& badge(const std::string& key, const std::string& url);
    void clear_cover_cache();
    void show_toast(const std::string& text, ToastKind kind = ToastKind::Info);
    void draw_toasts();
    void draw_intro(float t);
    Action draw_home(float t, const std::string& status, bool busy);
    Action draw_sidebar(float reveal_t, bool busy);
    Action draw_games(float reveal_t, bool busy);
    void draw_details_card(const Game& game, float alpha);
    Action draw_game_details(bool busy);
    void open_game_details(size_t game_index);
    void open_game_trophies(size_t game_index);
    void draw_game_trophies(bool busy);
    void open_ra_page();
    void draw_ra_page(bool busy);
    void open_osk(OskTarget target, const char* initial);
    void draw_osk();
    void open_cheats();
    void load_cheats_for_selected();
    void draw_cheats(bool busy);
    void draw_page();
    void netplay_init();
    bool netplay_in_room() const;
    Action update_netplay(bool busy);
    struct NetplayRow {
        const char* id;
        float x, y, width;
        int line;
        std::string label, value;
        ImU32 color;           // of the value
        bool stepped = false;  // Left and Right change the value
        ImU32 fill = 0;        // the main button of the page
    };
    int netplay_spot(const char* id, ImVec2 pos, ImVec2 size, int line, int column, bool stepped, bool& focused);
    void netplay_end_spots();
    int netplay_row(const NetplayRow& row, bool& focused);
    enum NetplayIcon { kIconCreate, kIconJoin, kIconPick, kIconInvite, kIconPlay, kIconKnock, kIconSearch, kIconClosed };
    void netplay_icon(NetplayIcon icon, float center_x, float center_y, float width, float height);
    void netplay_spinner(float x, float y, float radius, ImU32 color);
    float netplay_centered(ImFont* font, float size, float y, ImU32 color, const std::string& text, float width);
    void draw_netplay_request(const NetplayView& view, bool busy);
    void draw_netplay_page(bool busy);
    bool draw_netplay_games(bool busy);
    void draw_netplay_room(const NetplayView& view, bool busy);
    void netplay_find_game(const std::string& title, const std::string& crc, const std::string& hash);
    void netplay_osk_done(const std::string& text);
    void open_welcome();
    void finish_welcome();
    void draw_welcome(bool busy);
    void open_browser(BrowserMode mode);
    void browse_to(const std::string& folder, const std::string& focus_path = {});
    Action draw_browser(bool busy);
    void draw_options(const OptionRow* rows, size_t count, bool busy, bool show_fps_row = false);
    void draw_settings_page(bool busy);
    void draw_input_page(bool busy);
    void draw_library_system_tab(bool busy);
    void set_show_fps(bool enabled);
    void set_sfx_enabled(bool enabled);
    std::optional<int64_t> setting(const std::string& pointer);
    std::string setting_str(const std::string& pointer);

    SDL_Renderer* renderer_;
    ShellOptions options_;
    Library library_;
    MetadataStore metadata_;
    RetroAchievementsStore ra_;
    SoundEffects sfx_;
    bool sfx_enabled_ = true;  // N64-inspired menu SFX toggle (persisted in shell-sfx.txt)
    std::vector<Game> games_;
    uint64_t games_generation_ = ~0ull;
    uint64_t metadata_generation_ = ~0ull;
    uint64_t ra_generation_ = ~0ull;
    size_t selected_game_ = 0;
    size_t nav_focused_game_ = ~0ull;
    int grid_top_row_ = 0;
    float grid_scroll_y_ = 0.0f;
    bool game_focus_pending_ = false;
    std::string launch_path_;
    std::shared_ptr<NetplayPage> netplay_;
    ImFont* font_ = nullptr;     // ChiKareGo2: descriptions, details card, hints
    ImFont* ui_font_ = nullptr;  // contm: sidebar menu, page titles, headers, row labels
    Texture background_, sidebar_, mascot_, wordmark_, resume_icon_;
    Texture player_icons_[4], netplay_icons_[8];
    std::vector<Texture> icons_;
    std::map<std::string, Texture> tela_;  // Tela icon theme (orange), file browser icons
    std::map<std::string, std::optional<int64_t>> settings_;  // config.json values, read once per page visit
    std::map<std::string, std::string> settings_str_;         // config.json string values (Transfer Pak paths)
    int settings_tab_ = 0;                                    // 0 = Video, 1 = Emulation, 2 = Library & System
    bool show_fps_ = true;                                    // UWP FPS OSD toggle (persisted in shell-fps.txt)
    int transfer_pak_player_ = 0;                             // 0..3 when browsing for GB ROM / Save
    std::string notice_;  // shell-side status line (folder added, setting failed...)
    BrowserMode browser_mode_ = BrowserMode::AddFolder;
    enum class BrowserScroll { None, Top, Center };
    bool browser_ok_ = true;
    size_t browser_focus_index_ = 0;
    bool browser_focus_pending_ = false;
    BrowserScroll browser_scroll_ = BrowserScroll::None;
    bool page_focus_pending_ = false;  // focus the first row of the page just opened
    int menu_focus_ = 0;               // last focused sidebar item
    bool menu_focus_pending_ = false;  // Left from the first grid column returns to it
    bool menu_focused_ = false;        // a sidebar item has the focus now
    std::string browser_dir_;  // empty = the drive list
    std::vector<BrowserRow> browser_rows_;
    std::map<std::string, Texture> covers_;
    std::map<std::string, Texture> badges_;
    int covers_loaded_this_frame_ = 0;
    // GameDetails editing state
    bool editing_description_ = false;
    char desc_buf_[1024] = {};
    // Home details-card description vertical marquee & R-stick scroll state
    std::string desc_scroll_key_;
    float desc_scroll_y_ = 0.0f;
    float desc_scroll_pause_ = 2.0f;
    int desc_scroll_dir_ = 1;
    float desc_manual_hold_ = 0.0f;
    // RetroAchievements & controller on-screen keyboard state
    int trophy_filter_ = 0;  // 0 = All, 1 = Unlocked, 2 = Locked
    OskTarget osk_target_ = OskTarget::None;
    int osk_layer_ = 0;  // 0 = abc, 1 = ABC, 2 = symbols
    bool osk_focus_pending_ = false;
    char osk_buf_[128] = {};
    char ra_user_buf_[128] = {};
    // Cheats page state
    std::string cheats_crc_;
    std::vector<CheatItem> cheats_;
    std::string cheats_error_;
    std::map<std::string, std::string> archive_crc_cache_;
    // Floating overlay toast notifications (3s hold + 0.8s fade)
    std::vector<Toast> toasts_;
    std::string last_status_toast_;
    std::string last_notice_toast_;
    uint64_t start_ticks_;
    uint64_t about_open_ticks_ = 0;
    float intro_time_ = 0.0f;
    bool intro_started_ = false;
    bool intro_chime_played_ = false;
    bool splash_done_ = false;
    ImGuiID last_nav_id_ = 0;
    bool suppress_move_sfx_ = true;
    Page page_ = Page::Games;
    bool welcome_active_ = false;  // first-run guide in progress; the folder browser returns to it
    int welcome_step_ = 0;
    bool focus_pending_ = true;
    // Canvas mapping: the 1920x1080 reference canvas of the concept art, letterboxed.
    float scale_ = 1.0f;
    ImVec2 origin_{0, 0};
    ImVec2 at(float x, float y) const { return ImVec2(origin_.x + x * scale_, origin_.y + y * scale_); }
};

}  // namespace g64shell
