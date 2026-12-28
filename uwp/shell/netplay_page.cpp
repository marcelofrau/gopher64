// Port-owned: the Netplay page. The rooms themselves live in src/ui/uwp/netplay. (D-46)
#include "netplay_abi.h"
#include "shell.h"
#include "shell_draw.h"

#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>

namespace g64shell {
namespace {
constexpr int kRowHeight = 58;

// Kept while the shell is destroyed for a game: the room stays open and can start another one.
std::string room_game_path;
std::string room_game_hash;

std::string pretty_code(const std::string& code) {
    std::string out;
    for (size_t i = 0; i < code.size(); ++i) {
        if (i == 4) out += '-';
        out += code[i];
    }
    return out;
}

std::string shorten(ImFont* font, float size, float width, std::string text) {
    if (font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x <= width) return text;
    while (!text.empty() && font->CalcTextSizeA(size, FLT_MAX, 0.0f, (text + "...").c_str()).x > width) {
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
        if (!text.empty()) text.pop_back();
    }
    return text + "...";
}
}  // namespace

// Copies and hashes ROMs away from the UI thread.
struct NetplayPage {
    enum class View { Landing, PickGame, Create, Join } view = View::Landing;
    std::string name = "Player";
    int max_players = 2;
    bool internet = true;
    bool game_picked = false;  // Back from the game grid returns to the room options
    float grid_scroll = 0.0f;
    std::string code_text;
    std::string qr_text;
    std::vector<uint8_t> qr = std::vector<uint8_t>(80 * 80);
    int qr_size = 0;
    bool row_focused = false;
    bool focus_next = false;  // on the next frame: a row drawn later in this one must not take it
    int last_phase = kNetplayNone;
    int last_pending = 0;
    std::string last_message;

    std::thread worker;
    std::atomic<bool> working{false}, stop{false};
    std::mutex mutex;
    std::string progress, error;
    std::string searched_hash;  // the room game this worker already looked for

    ~NetplayPage() {
        stop = true;
        if (worker.joinable()) worker.join();
    }
    void run(std::function<void()> task) {
        if (worker.joinable()) worker.join();
        working = true;
        {
            std::lock_guard<std::mutex> lock(mutex);
            error.clear();
            progress.clear();
        }
        worker = std::thread([this, task = std::move(task)] {
            task();
            working = false;
        });
    }
    void set(std::string& target, std::string value) {
        std::lock_guard<std::mutex> lock(mutex);
        target = std::move(value);
    }
    std::string get(const std::string& source) {
        std::lock_guard<std::mutex> lock(mutex);
        return source;
    }
};

namespace {
bool identify(const std::filesystem::path& root, const std::string& path, char (&crc)[40], char (&hash)[72],
              std::string& error) {
    // Its own folder, so it never replaces the ROM another page staged.
    const auto folder = root / L"netplay";
    const std::string staged = stage_rom(folder, path, error);
    if (staged.empty()) return false;
    const bool ok = gopher64_uwp_netplay_identify(staged.c_str(), crc, hash);
    if (!ok) error = "Cannot read this game file.";
    std::error_code ignored;
    std::filesystem::remove(widen(staged), ignored);
    return ok;
}
}  // namespace

void Shell::netplay_init() {
    netplay_ = std::make_shared<NetplayPage>();
    std::ifstream file(options_.local_root / L"netplay-name.txt");
    std::string name;
    if (std::getline(file, name) && !name.empty()) netplay_->name = name;
    NetplayView view;
    gopher64_uwp_netplay_view(&view);
    netplay_->last_phase = view.phase;
    if (view.phase != kNetplayNone) {
        page_ = Page::Netplay;
        page_focus_pending_ = true;
    }
}

bool Shell::netplay_in_room() const {
    return page_ == Page::Netplay && netplay_ && netplay_->last_phase != kNetplayNone;
}

void Shell::open_netplay() {
    page_ = Page::Netplay;
    page_focus_pending_ = true;
    netplay_->view = NetplayPage::View::Landing;
    gopher64_uwp_netplay_discover(true);
}

void Shell::netplay_create(size_t game_index, int players, bool internet) {
    if (game_index >= games_.size() || netplay_->working) return;
    selected_game_ = game_index;
    netplay_->max_players = std::clamp(players, 2, 4);
    netplay_->internet = internet;
    const Game game = games_[game_index];
    NetplayPage* page = netplay_.get();
    page->run([page, game, players = page->max_players, internet, root = options_.local_root, name = page->name] {
        page->set(page->progress, "Checking the game file...");
        char crc[40] = {}, hash[72] = {};
        std::string error;
        if (!identify(root, game.path, crc, hash, error)) {
            page->set(page->error, error);
            return;
        }
        if (page->stop) return;
        room_game_path = game.path;
        room_game_hash = hash;
        gopher64_uwp_netplay_create(name.c_str(), game.title.c_str(), crc, hash, players, internet);
    });
}

bool Shell::netplay_join(const std::string& code) {
    if (netplay_->working || !gopher64_uwp_netplay_join(code.c_str(), netplay_->name.c_str())) return false;
    room_game_path.clear();
    room_game_hash.clear();
    netplay_->searched_hash.clear();
    return true;
}

void Shell::netplay_set_name(const std::string& name) {
    std::string clean;
    for (char c : name)
        if (c >= 32 && c < 127 && clean.size() < 16) clean += c;
    if (clean.find_first_not_of(' ') == std::string::npos) clean = "Player";
    netplay_->name = clean;
    std::ofstream(options_.local_root / L"netplay-name.txt", std::ios::trunc) << clean;
}

// Guest: finds the file the host plays. Names differ between players, so only the content counts.
void Shell::netplay_find_game(const std::string& title, const std::string& crc, const std::string& hash) {
    netplay_->searched_hash = hash;
    std::vector<Game> candidates;
    for (int pass = 0; pass < 3; ++pass) {
        for (const Game& game : games_) {
            // Same header first, then archives (their header is unknown) that share the name, then the rest.
            const int rank = !game.crc.empty() ? (game.crc == crc ? 0 : 3) : (game.title == title ? 1 : 2);
            if (rank == pass) candidates.push_back(game);
        }
    }
    NetplayPage* page = netplay_.get();
    page->run([page, candidates, hash, crc, root = options_.local_root] {
        bool similar = false;
        for (size_t i = 0; i < candidates.size() && !page->stop; ++i) {
            page->set(page->progress, "Looking for this game in your library (" + std::to_string(i + 1) + " of " +
                                          std::to_string(candidates.size()) + ")...");
            char found_crc[40] = {}, found_hash[72] = {};
            std::string error;
            if (!identify(root, candidates[i].path, found_crc, found_hash, error)) continue;
            if (hash == found_hash) {
                room_game_path = candidates[i].path;
                room_game_hash = hash;
                gopher64_uwp_netplay_command("ready", "", 1);
                return;
            }
            similar |= crc == found_crc;
        }
        if (page->stop) return;
        page->set(page->error, similar ? "You have this game, but your file is different from the host's file. Everyone "
                                         "needs exactly the same file."
                                       : "This game is not in your library. Leave the room, add the same game file with "
                                         "Browse, and join again.");
    });
}

// Runs on every page, so an invitation or a problem is never missed.
Action Shell::update_netplay(bool busy) {
    NetplayView view;
    gopher64_uwp_netplay_view(&view);
    NetplayPage& page = *netplay_;
    if (view.phase != page.last_phase) {
        if (view.phase == kNetplayInside) sfx_.play(Sfx::Confirm);
        if (view.phase == kNetplayEnded) sfx_.play(Sfx::Error);
        if (view.phase == kNetplaySearching || view.phase == kNetplayInside) page_ = Page::Netplay;
        if (page_ == Page::Netplay) page_focus_pending_ = true;
        page.last_phase = view.phase;
        suppress_move_sfx_ = true;
    }
    if (view.pending_count > page.last_pending) {
        sfx_.play(Sfx::Toggle);
        show_toast(std::string(view.pending[view.pending_count - 1].name) + " wants to join your room.");
    }
    page.last_pending = view.pending_count;
    if (view.phase == kNetplayInside && view.message[0] && page.last_message != view.message)
        show_toast(view.message, ToastKind::Warning);
    page.last_message = view.message;

    const bool knows_game = (view.phase == kNetplayWaiting || view.phase == kNetplayInside) && !view.host && view.hash[0];
    if (knows_game && !page.working && !library_.scanning() && page.searched_hash != view.hash) {
        if (room_game_hash == view.hash && !room_game_path.empty()) {
            page.searched_hash = view.hash;
            gopher64_uwp_netplay_command("ready", "", 1);
        } else {
            netplay_find_game(view.game, view.crc, view.hash);
        }
    }
    if (!busy && gopher64_uwp_netplay_take_launch()) {
        if (room_game_path.empty()) {
            gopher64_uwp_netplay_launch_failed("The game file was not found on this console.");
            return Action::None;
        }
        sfx_.play(Sfx::Launch);
        launch_path_ = room_game_path;
        return Action::LaunchNetplay;
    }
    return Action::None;
}

// Rows of this page: 1 = A or Right, -1 = Left, 2 = X.
int Shell::netplay_row(const char* id, float width, const std::string& label, const std::string& value, bool stepped,
                       ImU32 value_color, bool& focused) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width * scale_, kRowHeight * scale_), kNav);
    const ImGuiID item = ImGui::GetItemID();
    if (page_focus_pending_) {
        focus_last_item();
        page_focus_pending_ = false;
        focus_pending_ = false;
    }
    focused = ImGui::IsItemFocused() || ImGui::IsItemHovered();
    int result = pressed ? 1 : 0;
    if (ImGui::IsItemFocused()) {
        netplay_->row_focused = true;
        for (ImGuiKey key : kStepKeys) ImGui::SetKeyOwner(key, item);
        for (int k = 0; stepped && k < 6; ++k)
            if (ImGui::IsKeyPressed(kStepKeys[k], ImGuiInputFlags_Repeat, item)) result = k % 2 ? 1 : -1;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false)) result = 2;
    }
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    if (focused) {
        draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), 10.0f * scale_);
        draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 10.0f * scale_, 0, 3.0f * scale_);
    }
    const float label_size = 31.0f * scale_, value_size = 29.0f * scale_;
    const float label_width = ui_font_->CalcTextSizeA(label_size, FLT_MAX, 0.0f, label.c_str()).x;
    draw->AddText(ui_font_, label_size, ImVec2(min.x + 24 * scale_, min.y + 11 * scale_), kInk, label.c_str());
    if (!value.empty()) {
        std::string shown = shorten(font_, value_size, max.x - min.x - label_width - (stepped ? 150 : 80) * scale_, value);
        if (stepped) shown = "<  " + shown + "  >";
        const float value_width = font_->CalcTextSizeA(value_size, FLT_MAX, 0.0f, shown.c_str()).x;
        draw->AddText(font_, value_size, ImVec2(max.x - 24 * scale_ - value_width, min.y + 13 * scale_), value_color, shown.c_str());
    }
    return result;
}

// The library as a grid, to choose what to play. True when a game was chosen.
bool Shell::draw_netplay_games(bool busy) {
    constexpr int kColumns = 5;
    constexpr float kTileW = 226, kTileH = 156, kStepX = 246, kStepY = 178, kPad = 10, kWidth = 1236, kHeight = 444;
    NetplayPage& page = *netplay_;
    ImGui::GetWindowDrawList()->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Choose a game");
    if (games_.empty()) {
        ImGui::GetWindowDrawList()->AddText(font_, 34.0f * scale_, at(504, 330), kInk,
                                            "No games yet. Go back and choose Browse to add a ROM folder.");
        return false;
    }
    const int count = static_cast<int>(games_.size());
    int selected = static_cast<int>(std::min(selected_game_, games_.size() - 1));
    const int rows = (count + kColumns - 1) / kColumns;
    const float max_scroll = std::max(0.0f, rows * kStepY + 2 * kPad - kHeight);

    ImGui::SetCursorScreenPos(at(494, 322));
    ImGui::SetNextWindowScroll(ImVec2(0.0f, page.grid_scroll * scale_));
    ImGui::BeginChild("##netplay_games", ImVec2(kWidth * scale_, kHeight * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    bool chosen = false, moved = false;
    for (int i = 0; i < count; ++i) {
        const Game& game = games_[i];
        const int column = i % kColumns, row = i / kColumns;
        ImGui::SetCursorPos(ImVec2((kPad + column * kStepX) * scale_, (kPad + row * kStepY) * scale_));
        ImGui::PushID(i);
        const bool pressed = ImGui::InvisibleButton("##game", ImVec2(kTileW * scale_, kTileH * scale_), kNav);
        const ImGuiID item = ImGui::GetItemID();
        ImGui::PopID();
        if (page_focus_pending_ && i == selected) {
            focus_last_item();
            page_focus_pending_ = false;
            focus_pending_ = false;
        }
        if (!moved && ImGui::IsItemFocused()) {
            const auto go = [&](ImGuiKey pad, ImGuiKey stick, ImGuiKey key) {
                bool hit = false;
                for (ImGuiKey k : {pad, stick, key}) {
                    ImGui::SetKeyOwner(k, item);
                    hit |= ImGui::IsKeyPressed(k, ImGuiInputFlags_Repeat, item);
                }
                return hit;
            };
            const bool left = go(ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow);
            const bool right = go(ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow);
            const bool up = go(ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp, ImGuiKey_UpArrow);
            const bool down = go(ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow);
            int next = i;
            if (left && column > 0) next = i - 1;
            else if (right && column + 1 < kColumns && i + 1 < count) next = i + 1;
            else if (up && row > 0) next = i - kColumns;
            else if (down && row + 1 < rows) next = std::min(i + kColumns, count - 1);
            if (next != i) {
                selected = next;
                page.focus_next = moved = true;
            }
        }
        if (!moved && ImGui::IsItemHovered() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) selected = i;
        if (pressed && !busy) {
            selected = i;
            chosen = true;
        }

        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (!ImGui::IsRectVisible(min, max)) continue;
        const float round = 10.0f * scale_;
        const Texture& art = cover(game);
        if (art.texture) {
            draw_cover_art(draw, art.texture, art.width, art.height, min, max, round, IM_COL32_WHITE);
        } else {
            draw->AddRectFilled(min, max, rgba(0, 40, 160, 1.0f), round);
            draw->PushClipRect(min, max, true);
            draw->AddText(ui_font_, 25.0f * scale_, ImVec2(min.x + 14 * scale_, min.y + 16 * scale_), IM_COL32_WHITE,
                          game.title.c_str(), nullptr, (kTileW - 28) * scale_);
            draw->PopClipRect();
        }
        if (i == selected) {
            const float grow = 4.0f * scale_;
            draw->AddRect(ImVec2(min.x - grow, min.y - grow), ImVec2(max.x + grow, max.y + grow), rgba(255, 152, 0, 1.0f),
                          round + grow, 0, 5.0f * scale_);
        }
    }
    ImGui::SetCursorPos(ImVec2(0, (max_scroll + kHeight - 1.0f) * scale_));  // the full height, so every row can scroll in
    ImGui::Dummy(ImVec2(1, scale_));
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && io.MouseWheel != 0.0f) {
        selected = std::clamp(selected + (io.MouseWheel > 0.0f ? -kColumns : kColumns), 0, count - 1);
        page.focus_next = true;
    }
    ImGui::EndChild();
    selected_game_ = static_cast<size_t>(selected);

    // Keep the selected row whole, and glide to it.
    const float row_top = (selected / kColumns) * kStepY;
    float target = std::max(std::min(page.grid_scroll, row_top), row_top + kTileH + 2 * kPad - kHeight);
    target = std::clamp(target, 0.0f, max_scroll);
    page.grid_scroll += (target - page.grid_scroll) * (1.0f - std::exp(-20.0f * std::min(io.DeltaTime, 0.05f)));
    if (std::fabs(target - page.grid_scroll) < 0.5f) page.grid_scroll = target;

    draw = ImGui::GetWindowDrawList();
    const Game& game = games_[selected];
    const int players = metadata_.get(game).players;
    const std::string info = std::to_string(selected + 1) + " of " + std::to_string(count) +
                             (players == 1  ? "   -   Made for 1 player"
                              : players > 1 ? "   -   Up to " + std::to_string(players) + " players"
                                            : "");
    draw->AddText(ui_font_, 32.0f * scale_, at(504, 270), rgba(232, 32, 24, 1.0f),
                  shorten(ui_font_, 32.0f * scale_, 820.0f * scale_, game.title).c_str());
    const float info_width = font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, info.c_str()).x;
    draw->AddText(font_, 28.0f * scale_, ImVec2(at(1722, 0).x - info_width, at(0, 274).y), rgba(40, 52, 80, 0.85f), info.c_str());
    return chosen;
}

void Shell::draw_netplay_page(bool busy) {
    if (netplay_->focus_next) page_focus_pending_ = true;
    netplay_->focus_next = false;
    NetplayView view;
    gopher64_uwp_netplay_view(&view);
    if (view.phase != kNetplayNone) {
        draw_netplay_room(view, busy);
        return;
    }
    NetplayPage& page = *netplay_;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 red = rgba(232, 32, 24, 1.0f), soft = rgba(40, 52, 80, 0.85f), blue = rgba(0, 55, 165, 1.0f);
    const char* help = nullptr;
    bool focused = false, steps = false;
    const bool back = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    const auto open = [&](NetplayPage::View next, bool forward) {
        sfx_.play(forward ? Sfx::Confirm : Sfx::Back);
        suppress_move_sfx_ = true;
        page.view = next;
        page.set(page.error, "");
        page.focus_next = true;
    };
    const std::string selected = games_.empty() ? "No games yet" : games_[std::min(selected_game_, games_.size() - 1)].title;
    NetplayRoom rooms[4];
    const int room_count = gopher64_uwp_netplay_rooms(rooms, 4);
    const std::string error = page.get(page.error);

    if (page.view == NetplayPage::View::Landing) {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Netplay");
        draw->AddText(font_, 30.0f * scale_, at(504, 268), soft,
                      "Play multiplayer games with friends, each on their own Xbox or PC and their own TV.");
        static const char* const kSteps[3][2] = {
            {"Create a room", "One player picks a game and opens the room on this device. No account and no server are needed."},
            {"Invite friends", "Friends on the same network see the room by themselves. Friends far away type the room code."},
            {"Play together", "When everybody is connected, the host starts the game. The host is player 1."}};
        static constexpr int kColors[3][3] = {{232, 32, 24}, {0, 55, 165}, {16, 140, 56}};
        for (int i = 0; i < 3; ++i) {
            const float x = 500.0f + i * 414.0f;
            const int* c = kColors[i];
            draw->AddRectFilled(at(x, 318), at(x + 400, 536), rgba(c[0], c[1], c[2], 0.07f), 14.0f * scale_);
            draw->AddRect(at(x, 318), at(x + 400, 536), rgba(c[0], c[1], c[2], 0.35f), 14.0f * scale_, 0, 1.5f * scale_);
            draw->AddCircleFilled(at(x + 40, 356), 22.0f * scale_, rgba(c[0], c[1], c[2], 1.0f), 32);
            const char number[2] = {static_cast<char>('1' + i), 0};
            const float nw = ui_font_->CalcTextSizeA(28.0f * scale_, FLT_MAX, 0.0f, number).x;
            draw->AddText(ui_font_, 28.0f * scale_, ImVec2(at(x + 40, 0).x - nw * 0.5f, at(0, 341).y), IM_COL32_WHITE, number);
            draw->AddText(ui_font_, 29.0f * scale_, at(x + 76, 340), rgba(c[0], c[1], c[2], 1.0f), kSteps[i][0]);
            draw->AddText(font_, 28.0f * scale_, at(x + 22, 392), kInk, kSteps[i][1], nullptr, 360.0f * scale_);
        }
        ImGui::SetCursorScreenPos(at(498, 556));
        ImGui::BeginGroup();
        if (netplay_row("create", 1230, "Create a room", "", false, red, focused) == 1 && !busy) {
            page.game_picked = false;
            open(NetplayPage::View::PickGame, true);
        }
        if (focused) help = "You are the host: you choose the game and who may join.";
        const std::string nearby = room_count == 0   ? "Enter a code"
                                   : room_count == 1 ? "1 room on this network"
                                                     : std::to_string(room_count) + " rooms on this network";
        if (netplay_row("join", 1230, "Join a room", nearby, false, room_count ? rgba(16, 120, 48, 1.0f) : red, focused) == 1 && !busy)
            open(NetplayPage::View::Join, true);
        if (focused) help = "A friend already created a room.";
        if (netplay_row("name", 1230, "Your name", page.name, false, red, focused) == 1 && !busy) {
            sfx_.play(Sfx::Confirm);
            open_osk(OskTarget::NetplayName, page.name == "Player" ? "" : page.name.c_str());
        }
        if (focused) help = "The other players see this name.";
        ImGui::EndGroup();
        draw->AddText(font_, 26.0f * scale_, at(504, 752), soft,
                      "Everyone needs the same game file and the same version of Gopher 64. A network cable works best.");
        draw_help(draw, font_, at(500, 796), scale_, help);
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Select"}, {PadBtn::B, "Back"}});
        if (back && !busy) {
            sfx_.play(Sfx::Back);
            suppress_move_sfx_ = true;
            gopher64_uwp_netplay_discover(false);
            page_ = Page::Games;
            focus_pending_ = true;
        }
        return;
    }

    if (page.view == NetplayPage::View::PickGame) {
        const bool chosen = draw_netplay_games(busy);
        draw_help(draw, font_, at(500, 796), scale_, "Everyone in the room needs this same game file.");
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::DPad, "Move"}, {PadBtn::A, "Choose"}, {PadBtn::B, "Back"}});
        if (chosen) {
            page.game_picked = true;
            open(NetplayPage::View::Create, true);
        } else if (back && !busy) {
            open(page.game_picked ? NetplayPage::View::Create : NetplayPage::View::Landing, false);
        }
        return;
    }

    if (page.view == NetplayPage::View::Create) {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Create a room");
        draw->AddText(font_, 30.0f * scale_, at(504, 268), soft, "Choose what to play and who can join.");
        const bool working = page.working;
        ImGui::SetCursorScreenPos(at(498, 320));
        ImGui::BeginGroup();
        if (netplay_row("game", 1230, "Game", selected, false, red, focused) == 1 && !busy && !working)
            open(NetplayPage::View::PickGame, true);
        if (focused) help = "Press A to choose another game.";
        int step = netplay_row("max", 1230, "Players", std::to_string(page.max_players), true, red, focused);
        steps |= focused;
        if (focused) help = "Everyone in the room, including you. Fewer players means a smoother game.";
        if ((step == 1 || step == -1) && !working) {
            sfx_.play(Sfx::Toggle);
            page.max_players = 2 + (page.max_players - 2 + 3 + step) % 3;
        }
        step = netplay_row("internet", 1230, "Who can join", page.internet ? "Internet and this network" : "This network only", true, red, focused);
        steps |= focused;
        if (focused)
            help = page.internet ? "Friends anywhere can join with the code." : "Only devices on your home network can join. Works without internet.";
        if ((step == 1 || step == -1) && !working) {
            sfx_.play(Sfx::Toggle);
            page.internet = !page.internet;
        }
        if (netplay_row("open", 1230, working ? page.get(page.progress) : "Open the room", "", false, red, focused) == 1 && !busy &&
            !working && !games_.empty()) {
            sfx_.play(Sfx::Confirm);
            netplay_create(std::min(selected_game_, games_.size() - 1), page.max_players, page.internet);
        }
        if (focused) help = "You get a code to share, and you accept each player yourself.";
        ImGui::EndGroup();
        draw->AddRectFilled(at(500, 580), at(1728, 768), rgba(0, 55, 165, 0.07f), 14.0f * scale_);
        draw->AddText(ui_font_, 28.0f * scale_, at(524, 594), blue, "Good to know");
        draw->AddText(font_, 27.0f * scale_, at(524, 634), kInk,
                      page.internet
                          ? "Players connect directly to each other, so they can see each other's internet address. Public relays only help "
                            "them meet, and everything they carry is encrypted with the room code.\nYour cheats and emulation settings are used by everyone."
                          : "Friends on this network find the room by themselves in Netplay, Join a room.\n"
                            "Your cheats and emulation settings are used by everyone.",
                      nullptr, 1180.0f * scale_);
        if (!error.empty()) draw->AddText(font_, 28.0f * scale_, at(504, 554), red, error.c_str());
    } else {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Join a room");
        draw->AddText(ui_font_, 30.0f * scale_, at(504, 280), red, "Rooms on this network");
        ImGui::SetCursorScreenPos(at(498, 326));
        ImGui::BeginGroup();
        for (int i = 0; i < room_count; ++i) {
            const NetplayRoom& room = rooms[i];
            const std::string state = !room.same_version ? "Different version"
                                      : room.players >= room.max ? "Full"
                                                                 : std::to_string(room.players) + " of " + std::to_string(room.max) + " players";
            const std::string label = shorten(ui_font_, 31.0f * scale_, 860.0f * scale_, std::string(room.host) + ":  " + room.game);
            if (netplay_row(room.code, 1230, label, state, false, red, focused) == 1 && !busy) {
                sfx_.play(Sfx::Confirm);
                netplay_join(room.code);
            }
            if (focused) help = room.same_version ? "Press A to ask the host to let you in." : "The host uses another version of Gopher 64. Install the same one.";
        }
        if (!room_count) {
            draw->AddText(font_, 30.0f * scale_, at(522, 338), rgba(40, 52, 80, 0.6f),
                          "Looking for rooms... The room appears here when a friend on this network creates it.");
            ImGui::Dummy(ImVec2(1, kRowHeight * scale_));
        }
        ImGui::EndGroup();
        draw->AddText(ui_font_, 30.0f * scale_, at(504, 590), red, "Friends far away");
        ImGui::SetCursorScreenPos(at(498, 632));
        if (netplay_row("code", 1230, "Enter the room code", "XXXX-XXXX", false, red, focused) == 1 && !busy) {
            sfx_.play(Sfx::Confirm);
            open_osk(OskTarget::NetplayCode, "");
        }
        if (focused) help = "The host sees the code on the TV. Ask for it by phone or message.";
        if (!page.code_text.empty())
            draw->AddText(font_, 28.0f * scale_, at(522, 704), red,
                          (page.code_text + " is not a valid code. It has 8 letters and numbers.").c_str());
    }
    draw_help(draw, font_, at(500, 796), scale_, help);
    draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f,
                  steps
                      ? std::initializer_list<ButtonHint>{{PadBtn::LeftRight, "Change"}, {PadBtn::A, "Select"}, {PadBtn::B, "Back"}}
                      : std::initializer_list<ButtonHint>{{PadBtn::A, "Select"}, {PadBtn::B, "Back"}});
    if (back && !busy && !page.working) {
        page.code_text.clear();
        page.game_picked = false;
        open(page.view == NetplayPage::View::Create ? NetplayPage::View::PickGame : NetplayPage::View::Landing, false);
    }
}

void Shell::draw_netplay_room(const NetplayView& view, bool busy) {
    NetplayPage& page = *netplay_;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 red = rgba(232, 32, 24, 1.0f), green = rgba(16, 120, 48, 1.0f), blue = rgba(0, 55, 165, 1.0f);
    const ImU32 soft = rgba(40, 52, 80, 0.85f), amber = rgba(176, 100, 0, 1.0f);
    const bool back = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    const auto command = [&](const char* name, const char* id = "", int value = 0) { gopher64_uwp_netplay_command(name, id, value); };
    const char* help = nullptr;
    bool focused = false;

    if (view.phase == kNetplayEnded) {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Room closed");
        draw->AddText(font_, 34.0f * scale_, at(504, 300), soft, view.message[0] ? view.message : "You left the room.", nullptr, 1200.0f * scale_);
        ImGui::SetCursorScreenPos(at(498, 660));
        if ((netplay_row("done", 1230, "Back to Netplay", "", false, red, focused) == 1 || back) && !busy) {
            sfx_.play(Sfx::Back);
            suppress_move_sfx_ = true;
            gopher64_uwp_netplay_dismiss();
            page.view = NetplayPage::View::Landing;
            gopher64_uwp_netplay_discover(true);
            page.focus_next = true;
        }
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Back"}});
        return;
    }

    const std::string progress = page.get(page.progress), error = page.get(page.error);
    const bool inside = view.phase == kNetplayInside;
    bool ready = view.host;
    std::string host_name = "the host";
    for (int i = 0; i < view.member_count; ++i) {
        if (view.members[i].is_self) ready = view.members[i].ready;
        if (view.members[i].is_host) host_name = view.members[i].name;
    }
    draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, view.host ? "Your room" : "Room");
    draw->AddText(font_, 30.0f * scale_, at(504, 264), soft,
                  shorten(font_, 30.0f * scale_, 1220.0f * scale_, view.game[0] ? std::string("Game: ") + view.game : "").c_str());

    // One line that always says what happens now.
    std::string status;
    ImU32 status_color = amber;
    if (view.phase == kNetplaySearching) {
        status = view.internet == kNetplayFailed ? "No public relay answers. Check the internet connection of this device."
                                                 : "Looking for the room " + pretty_code(view.code) + "...";
    } else if (view.phase == kNetplayWaiting) {
        status = "Waiting for " + host_name + " to let you in...";
    } else if (view.host) {
        status = view.blocker[0] ? view.blocker : "Everyone is connected. You can start the game!";
        if (!view.blocker[0]) status_color = green;
    } else if (!error.empty()) {
        status = error;
        status_color = red;
    } else if (!ready) {
        status = progress.empty() ? "Checking the game..." : progress;
    } else {
        status = "You are ready. " + host_name + " starts the game.";
        status_color = green;
    }
    draw->AddRectFilled(at(500, 304), at(1728, 356), (status_color & 0x00FFFFFF) | (26u << 24), 10.0f * scale_);
    draw->AddCircleFilled(at(526, 330), 9.0f * scale_, status_color, 24);
    float status_size = 29.0f * scale_;
    while (status_size > 18.0f * scale_ && font_->CalcTextSizeA(status_size, FLT_MAX, 0.0f, status.c_str()).x > 1170.0f * scale_)
        status_size -= scale_;
    const float status_height = font_->CalcTextSizeA(status_size, FLT_MAX, 0.0f, status.c_str()).y;
    draw->AddText(font_, status_size, ImVec2(at(548, 0).x, at(0, 330).y - status_height * 0.5f), status_color, status.c_str());

    ImGui::SetCursorScreenPos(at(490, 368));
    ImGui::BeginChild("##room", ImVec2(784 * scale_, 422 * scale_), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImGui::Dummy(ImVec2(1, 2 * scale_));
    bool on_player = false, on_request = false;
    for (int i = 0; i < view.pending_count; ++i) {
        const NetplayMember& member = view.pending[i];
        const bool full = view.member_count >= view.max;
        ImGui::SetCursorPosX(8 * scale_);
        const int action = netplay_row(member.id, 764, std::string(member.name) + " wants to join", full ? "Room is full" : "A = Yes   X = No", false, amber, focused);
        if (focused) {
            help = "Only accept people you know. A lets the player in, X refuses.";
            on_request = true;
        }
        if (action && !busy) {
            sfx_.play(action == 1 ? Sfx::Confirm : Sfx::Back);
            command(action == 1 ? "accept" : "refuse", member.id);
            page.focus_next = true;
        }
    }
    for (int i = 0; i < view.max && inside; ++i) {
        ImGui::SetCursorPosX(8 * scale_);
        if (i >= view.member_count) {
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddText(font_, 29.0f * scale_, ImVec2(pos.x + 24 * scale_, pos.y + 13 * scale_), rgba(40, 52, 80, 0.45f),
                                                (std::to_string(i + 1) + ".  Free place").c_str());
            ImGui::Dummy(ImVec2(764 * scale_, kRowHeight * scale_));
            continue;
        }
        const NetplayMember& member = view.members[i];
        std::string value;
        ImU32 color = green;
        if (member.is_self) {
            value = "You";
        } else if (member.trouble && member.ping_ms < 0) {
            value = "Cannot connect";
            color = red;
        } else if (member.ping_ms < 0) {
            value = "Connecting...";
            color = amber;
        } else {
            value = (member.ping_ms <= 60 ? "Good, " : member.ping_ms <= 120 ? "Fair, " : "Slow, ") + std::to_string(member.ping_ms) + " ms";
            if (member.ping_ms > 60) color = amber;
            if (member.ping_ms > 120) color = red;
            if (!member.ready && !member.is_host) {
                value = "Checking the game";
                color = amber;
            }
        }
        const int action = netplay_row(member.id, 764, std::to_string(i + 1) + ".  " + member.name + (member.is_host ? "  (host)" : ""), value, false, color, focused);
        if (focused) {
            on_player = view.host && !member.is_self;
            help = member.trouble && member.ping_ms < 0
                       ? "The two networks block a direct connection. Try another network, such as a phone hotspot, or the same network."
                   : member.is_self ? "This is you. Player 1 is always the host."
                   : view.host      ? "The time a message needs to go there and back. X removes this player."
                                    : "The time a message needs to go there and back. Lower is better.";
        }
        if (action == 2 && on_player && focused && !busy) {
            sfx_.play(Sfx::Back);
            command("kick", member.id);
            page.focus_next = true;
        }
    }
    if (view.host) {
        ImGui::SetCursorPosX(8 * scale_);
        if (netplay_row("start", 764, "Start the game", view.blocker[0] ? "Not yet" : "Ready", false, view.blocker[0] ? amber : green, focused) == 1 && !busy) {
            sfx_.play(view.blocker[0] ? Sfx::Error : Sfx::Confirm);
            if (!view.blocker[0]) command("start");
        }
        if (focused) help = view.blocker[0] ? view.blocker : "Starts the game for everyone in the room.";
        ImGui::SetCursorPosX(8 * scale_);
        const std::string delay = (view.delay_automatic ? "Automatic, " : "") + std::to_string(view.delay) + (view.delay == 1 ? " frame" : " frames");
        const int step = netplay_row("delay", 764, "Input delay", delay, true, red, focused);
        if (focused) help = "More delay makes slow connections smoother, but buttons react later. Automatic fits most games.";
        if ((step == 1 || step == -1) && !busy) {
            sfx_.play(Sfx::Toggle);
            const int current = view.delay_automatic ? -1 : view.delay;
            command("delay", "", (current + 1 + step + 12) % 12 - 1);  // -1 (automatic) to 10
        }
    }
    ImGui::SetCursorPosX(8 * scale_);
    const bool leave = netplay_row("leave", 764, view.host ? "Close the room" : "Leave the room", "", false, red, focused) == 1;
    if (focused) help = view.host ? "The room ends for everyone." : "You can join again later with the same code.";
    ImGui::EndChild();

    // Right side: how friends get in, or what a guest should know.
    draw->AddRectFilled(at(1290, 370), at(1728, 788), rgba(0, 55, 165, 0.07f), 14.0f * scale_);
    draw->AddText(ui_font_, 29.0f * scale_, at(1312, 382), blue, view.host ? "Invite friends" : "Good to know");
    if (view.host) {
        const std::string code = pretty_code(view.code);
        draw->AddText(ui_font_, 52.0f * scale_, at(1312, 418), red, code.c_str());
        const bool online = view.internet != kNetplayOff;
        std::string text = std::string("Let's play ") + view.game + " on Gopher 64! Open Netplay, choose Join a room and type the code " + code;
        if (text != page.qr_text) {
            page.qr_text = text;
            page.qr_size = gopher64_uwp_netplay_qr(text.c_str(), page.qr.data(), static_cast<int32_t>(page.qr.size()));
        }
        float text_y = 484;
        if (online && page.qr_size > 0) {
            // Whole pixels, or a phone cannot read it.
            const float module = std::max(1.0f, std::floor(176.0f * scale_ / page.qr_size));
            const float side = module * page.qr_size, quiet = module * 3;
            const ImVec2 corner(std::floor(at(1312, 0).x), std::floor(at(0, 484).y));
            draw->AddRectFilled(corner, ImVec2(corner.x + side + quiet * 2, corner.y + side + quiet * 2), IM_COL32_WHITE, 4.0f * scale_);
            for (int y = 0; y < page.qr_size; ++y) {
                for (int x = 0; x < page.qr_size;) {
                    int end = x;
                    while (end < page.qr_size && page.qr[y * page.qr_size + end]) ++end;
                    if (end > x) {
                        const ImVec2 min(corner.x + quiet + x * module, corner.y + quiet + y * module);
                        draw->AddRectFilled(min, ImVec2(min.x + (end - x) * module, min.y + module), IM_COL32(0, 0, 0, 255));
                    }
                    x = std::max(end, x + 1);
                }
            }
            const float beside = (corner.x + side + quiet * 2 - origin_.x) / scale_ + 16.0f;
            draw->AddText(font_, 24.0f * scale_, at(beside, 486), kInk, "Scan with your phone to copy an invitation and send it to a friend.", nullptr,
                          (1716.0f - beside) * scale_);
            text_y = (corner.y + side + quiet * 2 - origin_.y) / scale_ + 10.0f;
        }
        std::string info = "Same network: friends see it in Join a room.";
        if (online) {
            info += view.internet == kNetplayReady    ? "\nInternet: ready."
                    : view.internet == kNetplayTrying ? "\nInternet: connecting..."
                                                      : "\nInternet: no relay answers. Only this network works now.";
        }
        draw->AddText(font_, 24.0f * scale_, at(1312, text_y), soft, info.c_str(), nullptr, 400.0f * scale_);
    } else {
        std::string info = "The room uses the settings of the host";
        info += view.cheats ? ", with " + std::to_string(view.cheats) + (view.cheats == 1 ? " cheat." : " cheats.") : ".";
        info += "\n\nYour saved games are not changed. The game uses the host's save.\n\nDuring the game, press View twice to leave. The game cannot be paused.";
        draw->AddText(font_, 27.0f * scale_, at(1312, 430), kInk, info.c_str(), nullptr, 400.0f * scale_);
    }

    // The focused player left: the sidebar is locked here, so take the first row again.
    if (!page.row_focused) page.focus_next = true;
    page.row_focused = false;

    draw_help(draw, font_, at(500, 796), scale_, help);
    if (on_request) draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Accept"}, {PadBtn::X, "Refuse"}});
    else if (on_player) draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::X, "Remove player"}});
    else draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Select"}});
    if (back && !busy) {
        // B never closes a room by accident.
        sfx_.play(Sfx::Back);
        show_toast(view.host ? "Choose Close the room to leave this page." : "Choose Leave the room to leave this page.");
    }
    if (leave && !busy) {
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
        command("leave");
        page.view = NetplayPage::View::Landing;
        gopher64_uwp_netplay_discover(true);
        page.focus_next = true;
    }
}

void Shell::netplay_osk_done(const std::string& text) {
    if (osk_target_ == OskTarget::NetplayName) {
        netplay_set_name(text);
    } else if (!text.empty()) {
        netplay_->code_text = netplay_join(text) ? "" : text;
    }
}

}  // namespace g64shell
