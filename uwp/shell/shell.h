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
#include <string>
#include <vector>

#include "library.h"

namespace g64shell {

enum class Action { None, OpenRom, AddFolder, Launch, Quit };

struct ShellOptions {
    std::filesystem::path local_root;   // LocalState: library list, covers/, staging
    std::filesystem::path assets_root;  // packaged shell art and fonts
    std::string version;
    bool intro = true;                  // boot animation; off when returning from a game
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
    const std::string& launch_path() const { return launch_path_; }
    Library& library() { return library_; }

private:
    struct Texture {
        SDL_Texture* texture = nullptr;
        float width = 0, height = 0;
    };
    enum class Page { Games, Settings, Input, Cheats, About };

    Texture load(const std::filesystem::path& path);
    const Texture& cover(const std::string& title);
    void draw_intro(float t);
    Action draw_home(float t, const std::string& status, bool busy);
    Action draw_sidebar(float reveal_t, bool busy);
    Action draw_games(float reveal_t, bool busy);
    void draw_page();

    SDL_Renderer* renderer_;
    ShellOptions options_;
    Library library_;
    std::vector<Game> games_;
    uint64_t games_generation_ = ~0ull;
    std::string launch_path_;
    ImFont* font_ = nullptr;
    Texture background_, sidebar_, mascot_, wordmark_;
    std::vector<Texture> icons_;
    std::map<std::string, Texture> covers_;
    int covers_loaded_this_frame_ = 0;
    uint64_t start_ticks_;
    Page page_ = Page::Games;
    bool focus_pending_ = true;
    // Canvas mapping: the 1920x1080 reference canvas of the concept art, letterboxed.
    float scale_ = 1.0f;
    ImVec2 origin_{0, 0};
    ImVec2 at(float x, float y) const { return ImVec2(origin_.x + x * scale_, origin_.y + y * scale_); }
};

}  // namespace g64shell
