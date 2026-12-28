// Port-owned: the Netplay page. The rooms themselves live in src/ui/uwp/netplay. (D-46)
#include "netplay_abi.h"
#include "shell.h"
#include "shell_draw.h"

#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>

namespace g64shell {
namespace {
constexpr int kRowHeight = 58;
constexpr int kStartLine = 2;       // room page, after the two lines of players
constexpr uint64_t kRequestArmMs = 500;  // a press meant for the row below must not answer a new request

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
    bool focus_next = false;   // on the next frame: a row drawn later in this one must not take it
    // Focus order: Up and Down change the line, Left and Right the column. ImGui's own directional
    // search picks the nearest item on screen, which skipped rows here.
    struct Spot {
        int line = 0, column = 0;
        bool operator==(const Spot& other) const { return line == other.line && column == other.column; }
    };
    std::vector<Spot> spots, last_spots;
    Spot focus, next;
    bool spot_focused = false, moved = false;
    std::string request_id;    // the join request on screen
    uint64_t request_ms = 0;
    int last_phase = kNetplayNone;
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
    netplay_->focus = {};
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
        page.focus = view.phase == kNetplayInside ? NetplayPage::Spot{view.host ? kStartLine : 0, 0} : NetplayPage::Spot{};
        page.last_phase = view.phase;
        suppress_move_sfx_ = true;
    }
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

// One focusable place of this page. 1 = A or Right, -1 = Left, 2 = X.
int Shell::netplay_spot(const char* id, ImVec2 pos, ImVec2 size, int line, int column, bool stepped, bool& focused) {
    NetplayPage& page = *netplay_;
    ImGui::SetCursorScreenPos(at(pos.x, pos.y));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(size.x * scale_, size.y * scale_), kNav);
    const ImGuiID item = ImGui::GetItemID();
    const NetplayPage::Spot spot{line, column};
    page.spots.push_back(spot);
    if (page_focus_pending_ && !page.moved && spot == page.focus) {
        focus_last_item();
        page_focus_pending_ = false;
        focus_pending_ = false;
    }
    const bool has_focus = ImGui::IsItemFocused();
    focused = has_focus || (ImGui::IsItemHovered() && page.request_id.empty());
    if (!has_focus) return pressed ? 1 : 0;

    if (page_focus_pending_) return 0;  // the focus is about to move to another place
    page.spot_focused = true;
    if (!page.moved) page.focus = spot;
    const auto hit = [&](ImGuiKey pad, ImGuiKey stick, ImGuiKey key) {
        bool down = false;
        for (ImGuiKey k : {pad, stick, key}) {
            ImGui::SetKeyOwner(k, item);
            down |= ImGui::IsKeyPressed(k, ImGuiInputFlags_Repeat, item);
        }
        return down;
    };
    const bool up = hit(ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp, ImGuiKey_UpArrow);
    const bool down = hit(ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow);
    const bool left = hit(ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow);
    const bool right = hit(ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow);
    if (!page.request_id.empty()) return 0;  // the request takes every button
    if (stepped && (left || right)) return right ? 1 : -1;
    if (up || down) {
        // The nearest line that way, then its nearest column.
        const NetplayPage::Spot* best = nullptr;
        const auto distance = [&](const NetplayPage::Spot& s) { return std::abs(s.line - line) * 10 + std::abs(s.column - column); };
        for (const NetplayPage::Spot& s : page.last_spots)
            if ((down ? s.line > line : s.line < line) && (!best || distance(s) < distance(*best))) best = &s;
        if (best) {
            page.next = *best;
            page.moved = true;
        }
    } else if (left || right) {
        const NetplayPage::Spot beside{line, column + (right ? 1 : -1)};
        if (std::find(page.last_spots.begin(), page.last_spots.end(), beside) != page.last_spots.end()) {
            page.next = beside;
            page.moved = true;
        } else if (left && column == 0 && !netplay_in_room()) {
            menu_focus_pending_ = true;
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false)) return 2;
    return pressed ? 1 : 0;
}

// Keeps the focus on this page when the place that had it is gone.
void Shell::netplay_end_spots() {
    NetplayPage& page = *netplay_;
    const bool in_sidebar = menu_focused_ && !netplay_in_room();
    if (osk_target_ == OskTarget::None && !page.moved && !menu_focus_pending_ && !page.spots.empty() &&
        (page_focus_pending_ || (!page.spot_focused && !in_sidebar))) {
        const auto distance = [&](const NetplayPage::Spot& s) {
            return std::abs(s.line - page.focus.line) * 10 + std::abs(s.column - page.focus.column);
        };
        page.focus = *std::min_element(page.spots.begin(), page.spots.end(),
                                       [&](const auto& a, const auto& b) { return distance(a) < distance(b); });
        page.focus_next = true;
    }
    if (page.moved) {
        page.focus = page.next;
        page.focus_next = true;
    }
    page.moved = page.spot_focused = false;
    page.last_spots.swap(page.spots);
    page.spots.clear();
}

int Shell::netplay_row(const NetplayRow& row, bool& focused) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const int result = netplay_spot(row.id, ImVec2(row.x, row.y), ImVec2(row.width, kRowHeight), row.line, 0, row.stepped, focused);
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const float round = 10.0f * scale_;
    const bool solid = row.fill != 0;
    draw->AddRectFilled(min, max, solid ? row.fill : rgba(40, 52, 80, 0.045f), round);
    if (focused) {
        if (!solid) draw->AddRectFilled(min, max, rgba(255, 152, 0, 0.18f), round);
        draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), round, 0, (solid ? 5.0f : 3.0f) * scale_);
    }
    const float label_size = 31.0f * scale_, value_size = 29.0f * scale_;
    const float label_width = ui_font_->CalcTextSizeA(label_size, FLT_MAX, 0.0f, row.label.c_str()).x;
    draw->AddText(ui_font_, label_size, ImVec2(min.x + 24 * scale_, min.y + 11 * scale_), solid ? IM_COL32_WHITE : kInk, row.label.c_str());
    if (!row.value.empty()) {
        std::string shown = shorten(font_, value_size, max.x - min.x - label_width - (row.stepped ? 150 : 80) * scale_, row.value);
        if (row.stepped) shown = "<  " + shown + "  >";
        const float value_width = font_->CalcTextSizeA(value_size, FLT_MAX, 0.0f, shown.c_str()).x;
        draw->AddText(font_, value_size, ImVec2(max.x - 24 * scale_ - value_width, min.y + 13 * scale_), solid ? IM_COL32_WHITE : row.color,
                      shown.c_str());
    }
    return result;
}

void Shell::netplay_spinner(float x, float y, float radius, ImU32 color) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float start = static_cast<float>(SDL_GetTicks() % 1000) / 1000.0f * 6.2832f;
    draw->AddCircle(at(x, y), radius * scale_, (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 50), 0, radius * 0.28f * scale_);
    draw->PathArcTo(at(x, y), radius * scale_, start, start + 1.9f);
    draw->PathStroke(color, 0, radius * 0.28f * scale_);
}

// Centered text; returns the y below it.
float Shell::netplay_centered(ImFont* font, float size, float y, ImU32 color, const std::string& text, float width) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (size_t start = 0; start <= text.size();) {
        const char* from = text.c_str() + start;
        const char* stop = std::strchr(from, '\n');
        if (!stop) stop = text.c_str() + text.size();
        const char* end = font->CalcWordWrapPosition(size * scale_, from, stop, width * scale_);
        if (end == from && end < stop) ++end;
        const std::string line(from, end);
        const ImVec2 extent = rich_text_size(font, size * scale_, line.c_str());
        rich_text(draw, font, size * scale_, ImVec2(std::floor(at(1113, 0).x - extent.x * 0.5f), at(0, y).y), color, line.c_str());
        y += extent.y / scale_;
        start = end - text.c_str();
        if (start >= text.size()) break;
        if (text[start] == ' ' || text[start] == '\n') ++start;
    }
    return y;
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
    busy |= osk_target_ != OskTarget::None;
    if (netplay_->focus_next) page_focus_pending_ = true;
    netplay_->focus_next = false;
    NetplayView view;
    gopher64_uwp_netplay_view(&view);
    if (view.phase != kNetplayNone) {
        draw_netplay_room(view, busy);
        netplay_end_spots();
        return;
    }
    NetplayPage& page = *netplay_;
    page.request_id.clear();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 red = rgba(232, 32, 24, 1.0f), soft = rgba(40, 52, 80, 0.85f), blue = rgba(0, 55, 165, 1.0f);
    const ImU32 green = rgba(16, 120, 48, 1.0f);
    const char* help = nullptr;
    bool focused = false, steps = false;
    const bool back = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    const auto open = [&](NetplayPage::View next, bool forward, int line = 0) {
        sfx_.play(forward ? Sfx::Confirm : Sfx::Back);
        suppress_move_sfx_ = true;
        page.view = next;
        page.set(page.error, "");
        page.focus = {line, 0};
        page.moved = false;
        page.focus_next = true;
        page.spots.clear();
    };
    NetplayRoom rooms[4];
    const int room_count = gopher64_uwp_netplay_rooms(rooms, 4);
    const std::string error = page.get(page.error);

    if (page.view == NetplayPage::View::Landing) {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Netplay");
        draw->AddText(font_, 30.0f * scale_, at(504, 268), soft,
                      "Play multiplayer games with friends, each on their own Xbox or PC and their own TV.");
        // Two big choices, side by side.
        const auto card = [&](const char* id, int column, ImU32 color, const char* title, const char* text, const std::string& badge) {
            const float x = 500.0f + column * 624.0f;
            const int action = netplay_spot(id, ImVec2(x, 322), ImVec2(604, 206), 0, column, false, focused);
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const float round = 16.0f * scale_;
            const ImU32 tint = color & ~IM_COL32_A_MASK;
            draw->AddRectFilled(min, max, tint | IM_COL32(0, 0, 0, focused ? 40 : 20), round);
            draw->AddRect(min, max, focused ? rgba(255, 152, 0, 1.0f) : (tint | IM_COL32(0, 0, 0, 90)), round, 0, (focused ? 5.0f : 2.0f) * scale_);
            const ImVec2 c = at(x + 68, 392);
            const float r = 40.0f * scale_, bar = 5.0f * scale_, arm = 19.0f * scale_;
            draw->AddCircleFilled(c, r, color, 48);
            draw->AddRectFilled(ImVec2(c.x - arm, c.y - bar), ImVec2(c.x + arm * (column ? 0.35f : 1.0f), c.y + bar), IM_COL32_WHITE, 2.0f * scale_);
            if (column) {
                draw->AddTriangleFilled(ImVec2(c.x + arm * 0.1f, c.y - arm * 0.85f), ImVec2(c.x + arm * 1.15f, c.y), ImVec2(c.x + arm * 0.1f, c.y + arm * 0.85f), IM_COL32_WHITE);
            } else {
                draw->AddRectFilled(ImVec2(c.x - bar, c.y - arm), ImVec2(c.x + bar, c.y + arm), IM_COL32_WHITE, 2.0f * scale_);
            }
            draw->AddText(ui_font_, 40.0f * scale_, at(x + 128, 346), color, title);
            draw->AddText(font_, 28.0f * scale_, at(x + 128, 396), kInk, text, nullptr, 456.0f * scale_);
            if (!badge.empty()) {
                const float width = font_->CalcTextSizeA(26.0f * scale_, FLT_MAX, 0.0f, badge.c_str()).x;
                draw->AddRectFilled(at(x + 126, 478), ImVec2(at(x + 156, 0).x + width, at(0, 514).y), green, 18.0f * scale_);
                draw->AddText(font_, 26.0f * scale_, at(x + 141, 483), IM_COL32_WHITE, badge.c_str());
            }
            return action == 1 && !busy;
        };
        if (card("create", 0, red, "Create a room", "You pick the game and choose who may join.", "")) {
            page.game_picked = false;
            open(NetplayPage::View::PickGame, true);
        }
        if (focused) help = "You are the host and player 1. The room runs on this device, with no account.";
        const std::string nearby = !room_count ? "" : room_count == 1 ? "1 room on this network" : std::to_string(room_count) + " rooms on this network";
        if (card("join", 1, blue, "Join a room", "A friend already has a room open.", nearby)) open(NetplayPage::View::Join, true);
        if (focused) help = "Pick a room of your network, or type the code a friend gave you.";
        if (netplay_row({"name", 500, 546, 1228, 1, "Your name", page.name, red}, focused) == 1 && !busy) {
            sfx_.play(Sfx::Confirm);
            open_osk(OskTarget::NetplayName, page.name == "Player" ? "" : page.name.c_str());
        }
        if (focused) help = "The other players see this name.";

        static const char* const kSteps[3] = {"One player creates a room and picks the game.", "Friends join: they see the room, or type its code.",
                                              "The host lets them in and starts the game."};
        static constexpr int kColors[3][3] = {{232, 32, 24}, {0, 55, 165}, {16, 140, 56}};
        draw->AddText(ui_font_, 28.0f * scale_, at(504, 622), soft, "How it works");
        for (int i = 0; i < 3; ++i) {
            const float x = 500.0f + i * 414.0f;
            const int* c = kColors[i];
            draw->AddCircleFilled(at(x + 22, 688), 18.0f * scale_, rgba(c[0], c[1], c[2], 1.0f), 32);
            const char number[2] = {static_cast<char>('1' + i), 0};
            const float nw = ui_font_->CalcTextSizeA(24.0f * scale_, FLT_MAX, 0.0f, number).x;
            draw->AddText(ui_font_, 24.0f * scale_, ImVec2(at(x + 22, 0).x - nw * 0.5f, at(0, 675).y), IM_COL32_WHITE, number);
            draw->AddText(font_, 26.0f * scale_, at(x + 52, 664), kInk, kSteps[i], nullptr, 340.0f * scale_);
        }
        draw->AddText(font_, 25.0f * scale_, at(504, 754), soft,
                      "Everyone needs the same game file and the same version of Gopher 64. A network cable works best.");
        draw_help(draw, font_, at(500, 796), scale_, help);
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::DPad, "Move"}, {PadBtn::A, "Select"}, {PadBtn::B, "Back"}});
        if (back && !busy) {
            sfx_.play(Sfx::Back);
            suppress_move_sfx_ = true;
            gopher64_uwp_netplay_discover(false);
            page_ = Page::Games;
            focus_pending_ = true;
            page.focus_next = false;
            return;
        }
        netplay_end_spots();
        return;
    }

    if (page.view == NetplayPage::View::PickGame) {
        const bool chosen = draw_netplay_games(busy);
        draw_help(draw, font_, at(500, 796), scale_, "Everyone in the room needs this same game file.");
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::DPad, "Move"}, {PadBtn::A, "Choose"}, {PadBtn::B, "Back"}});
        if (chosen) {
            page.game_picked = true;
            open(NetplayPage::View::Create, true, 3);  // the usual next press opens the room
        } else if (back && !busy) {
            open(page.game_picked ? NetplayPage::View::Create : NetplayPage::View::Landing, false);
        }
        return;
    }

    const bool create = page.view == NetplayPage::View::Create;
    if (create) {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Create a room");
        draw->AddText(font_, 30.0f * scale_, at(504, 268), soft, "Choose what to play and who can join.");
        const bool working = page.working;
        const Game* game = games_.empty() ? nullptr : &games_[std::min(selected_game_, games_.size() - 1)];
        const ImVec2 min = at(500, 322), max = at(766, 504);
        if (game) {
            const Texture& art = cover(*game);
            if (art.texture) {
                draw_cover_art(draw, art.texture, art.width, art.height, min, max, 12.0f * scale_, IM_COL32_WHITE);
            } else {
                draw->AddRectFilled(min, max, rgba(0, 40, 160, 1.0f), 12.0f * scale_);
                draw->PushClipRect(min, max, true);
                draw->AddText(ui_font_, 28.0f * scale_, at(518, 342), IM_COL32_WHITE, game->title.c_str(), nullptr, 230.0f * scale_);
                draw->PopClipRect();
            }
        }
        if (netplay_row({"game", 784, 322, 944, 0, "Game", game ? game->title : "No games yet", red}, focused) == 1 && !busy && !working)
            open(NetplayPage::View::PickGame, true);
        if (focused) help = "Press {A} to choose another game.";
        int step = netplay_row({"max", 784, 384, 944, 1, "Players", std::to_string(page.max_players), red, true}, focused);
        steps |= focused;
        if (focused) help = "Everyone in the room, including you. Fewer players means a smoother game.";
        if ((step == 1 || step == -1) && !working && !busy) {
            sfx_.play(Sfx::Toggle);
            page.max_players = 2 + (page.max_players - 2 + 3 + step) % 3;
        }
        step = netplay_row({"internet", 784, 446, 944, 2, "Who can join", page.internet ? "Internet and this network" : "This network only", red, true}, focused);
        steps |= focused;
        if (focused)
            help = page.internet ? "Friends anywhere can join with the code." : "Only devices on your home network can join. Works without internet.";
        if ((step == 1 || step == -1) && !working && !busy) {
            sfx_.play(Sfx::Toggle);
            page.internet = !page.internet;
        }
        if (netplay_row({"open", 500, 522, 1228, 3, working ? page.get(page.progress) : "Open the room", "", red, false, green}, focused) == 1 && !busy &&
            !working && game) {
            sfx_.play(Sfx::Confirm);
            netplay_create(std::min(selected_game_, games_.size() - 1), page.max_players, page.internet);
        }
        if (focused) help = "You get a code to share, and you accept each player yourself.";
        const bool failed = !error.empty();
        draw->AddRectFilled(at(500, 598), at(1728, 782), failed ? rgba(232, 32, 24, 0.08f) : rgba(0, 55, 165, 0.07f), 14.0f * scale_);
        draw->AddText(ui_font_, 28.0f * scale_, at(524, 610), failed ? red : blue, failed ? "The room could not open" : "Good to know");
        draw->AddText(font_, 27.0f * scale_, at(524, 648), kInk,
                      failed ? error.c_str()
                      : page.internet
                          ? "Players connect directly to each other, so they can see each other's internet address. Public relays only help "
                            "them meet, and everything they carry is encrypted with the room code.\nYour cheats and emulation settings are used by everyone."
                          : "Friends on this network find the room by themselves in Netplay, Join a room.\n"
                            "Your cheats and emulation settings are used by everyone.",
                      nullptr, 1180.0f * scale_);
    } else {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Join a room");
        draw->AddText(ui_font_, 30.0f * scale_, at(504, 278), blue, "Rooms on this network");
        float y = 322;
        for (int i = 0; i < room_count; ++i, y += 62) {
            const NetplayRoom& room = rooms[i];
            const bool full = room.players >= room.max;
            const std::string state = !room.same_version ? "Different version"
                                      : full             ? "Full"
                                                         : std::to_string(room.players) + " of " + std::to_string(room.max) + " players";
            const std::string label = shorten(ui_font_, 31.0f * scale_, 860.0f * scale_, std::string(room.host) + ":  " + room.game);
            if (netplay_row({room.code, 500, y, 1228, i, label, state, room.same_version && !full ? green : red}, focused) == 1 && !busy) {
                sfx_.play(Sfx::Confirm);
                netplay_join(room.code);
            }
            if (focused)
                help = !room.same_version ? "The host uses another version of Gopher 64. Install the same one."
                       : full             ? "Every place in this room is taken."
                                          : "Press {A} to ask the host to let you in.";
        }
        if (!room_count) {
            draw->AddRectFilled(at(500, y), at(1728, y + kRowHeight), rgba(40, 52, 80, 0.045f), 10.0f * scale_);
            netplay_spinner(534, y + 29, 12, blue);
            draw->AddText(font_, 28.0f * scale_, at(566, y + 14), soft, "Looking for rooms. A room appears here when a friend on this network opens it.");
            y += 62;
        }
        y += 20;
        draw->AddText(ui_font_, 30.0f * scale_, at(504, y), blue, "Friends far away");
        y += 44;
        const bool typed = netplay_row({"code", 500, y, 1228, 10, "Enter the room code", "8 letters and numbers", red}, focused) == 1;
        if (focused) help = "The host sees the code on the TV. Ask for it by phone or message.";
        if ((typed || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) && !busy) {
            sfx_.play(Sfx::Confirm);
            page.focus = {10, 0};
            open_osk(OskTarget::NetplayCode, "");
        }
        y += 68;
        if (!page.code_text.empty()) {
            draw->AddText(font_, 28.0f * scale_, at(524, y), red, (page.code_text + " is not a valid code. It has 8 letters and numbers.").c_str());
            y += 40;
        }
        if (y < 620) {
            draw->AddRectFilled(at(500, y + 10), at(1728, y + 142), rgba(0, 55, 165, 0.07f), 14.0f * scale_);
            draw->AddText(ui_font_, 28.0f * scale_, at(524, y + 22), blue, "Good to know");
            draw->AddText(font_, 27.0f * scale_, at(524, y + 58), kInk,
                          "The host has to let you in. You need the same game file in your library: it is found by its content, so the "
                          "file name does not matter.",
                          nullptr, 1180.0f * scale_);
        }
    }
    draw_help(draw, font_, at(500, 796), scale_, help);
    if (!create)
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Select"}, {PadBtn::Y, "Enter a code"}, {PadBtn::B, "Back"}});
    else if (steps)
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::LeftRight, "Change"}, {PadBtn::B, "Back"}});
    else
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Select"}, {PadBtn::B, "Back"}});
    if (back && !busy && !page.working) {
        page.code_text.clear();
        page.game_picked = false;
        open(create ? NetplayPage::View::PickGame : NetplayPage::View::Landing, false);
        if (!create) page.focus = {0, 1};
        return;
    }
    if (page.view == (create ? NetplayPage::View::Create : NetplayPage::View::Join)) netplay_end_spots();
}

// A player asks to come in: it covers the room, and one button answers it from anywhere.
void Shell::draw_netplay_request(const NetplayView& view, bool busy) {
    NetplayPage& page = *netplay_;
    const NetplayMember& member = view.pending[0];
    const uint64_t now = SDL_GetTicks();
    if (page.request_id != member.id) {
        page.request_id = member.id;
        page.request_ms = now;
        sfx_.play(Sfx::Toggle);
    }
    const bool full = view.member_count >= view.max;
    const bool armed = now - page.request_ms >= kRequestArmMs;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at(456, 180), at(1770, 885), rgba(16, 24, 44, 0.62f), 18.0f * scale_);
    draw->AddRectFilled(at(709, 328), at(1529, 748), rgba(0, 0, 0, 0.30f), 20.0f * scale_);
    draw->AddRectFilled(at(703, 320), at(1523, 740), rgba(250, 251, 255, 1.0f), 20.0f * scale_);
    draw->AddRectFilled(at(703, 320), at(1523, 332), rgba(248, 184, 0, 1.0f), 20.0f * scale_, ImDrawFlags_RoundCornersTop);
    // A little person.
    draw->AddCircleFilled(at(1113, 396), 40.0f * scale_, rgba(0, 55, 165, 1.0f), 48);
    draw->AddCircleFilled(at(1113, 385), 12.0f * scale_, IM_COL32_WHITE, 32);
    draw->PathArcTo(at(1113, 420), 20.0f * scale_, 3.1416f, 6.2832f);
    draw->PathFillConvex(IM_COL32_WHITE);
    netplay_centered(ui_font_, 46, 450, kInk, shorten(ui_font_, 46.0f * scale_, 740.0f * scale_, std::string(member.name) + " wants to join"), 760);
    netplay_centered(font_, 28, 512, rgba(40, 52, 80, 0.85f),
                     full ? "Every place in this room is taken." : "Only accept people you know.", 740);
    if (view.pending_count > 1)
        netplay_centered(font_, 26, 552, rgba(176, 100, 0, 1.0f), std::to_string(view.pending_count - 1) + " more waiting", 740);

    const auto button = [&](float x, PadBtn glyph, const char* label, ImU32 color, bool enabled) {
        const ImVec2 min = at(x, 604), max = at(x + 360, 690);
        const float alpha = !enabled ? 0.35f : armed ? 1.0f : 0.55f;
        const bool hovered = enabled && ImGui::IsMouseHoveringRect(min, max);
        draw->AddRectFilled(min, max, (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, static_cast<int>(255 * alpha)), 14.0f * scale_);
        if (hovered) draw->AddRect(min, max, rgba(255, 152, 0, 1.0f), 14.0f * scale_, 0, 5.0f * scale_);
        const float glyph_size = 46.0f * scale_, size = 38.0f * scale_;
        const ImVec2 extent = ui_font_->CalcTextSizeA(size, FLT_MAX, 0.0f, label);
        const float width = pad_btn_width(glyph_size, glyph) + 16.0f * scale_ + extent.x;
        const float left = (min.x + max.x - width) * 0.5f, middle = (min.y + max.y) * 0.5f;
        draw->AddCircleFilled(ImVec2(left + glyph_size * 0.48f, middle), glyph_size * 0.56f, rgba(255, 255, 255, alpha), 40);
        draw_pad_btn(draw, font_, ImVec2(left, middle - glyph_size * 0.5f), glyph_size, glyph, alpha);
        draw->AddText(ui_font_, size, ImVec2(left + width - extent.x, middle - extent.y * 0.5f), rgba(255, 255, 255, alpha), label);
        return hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    };
    const bool accept = button(743, PadBtn::A, "Accept", rgba(16, 120, 48, 1.0f), !full) ||
                        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    const bool decline = button(1123, PadBtn::X, "Decline", rgba(200, 32, 28, 1.0f), true) ||
                         ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false);
    if (busy || !armed || (!decline && (!accept || full))) return;
    sfx_.play(decline ? Sfx::Back : Sfx::Confirm);
    gopher64_uwp_netplay_command(decline ? "refuse" : "accept", member.id, 0);
}

void Shell::draw_netplay_room(const NetplayView& view, bool busy) {
    NetplayPage& page = *netplay_;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 red = rgba(232, 32, 24, 1.0f), green = rgba(16, 120, 48, 1.0f), blue = rgba(0, 55, 165, 1.0f);
    const ImU32 soft = rgba(40, 52, 80, 0.85f), amber = rgba(176, 100, 0, 1.0f);
    const auto command = [&](const char* name, const char* id = "", int value = 0) { gopher64_uwp_netplay_command(name, id, value); };
    const char* help = nullptr;
    bool focused = false;
    const bool inside = view.phase == kNetplayInside;
    const bool request = inside && view.host && view.pending_count > 0;
    if (!request) page.request_id.clear();
    const bool blocked = busy || request;  // the request on top takes the buttons
    const bool back = !blocked && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false));
    const auto leave_room = [&] {
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
        page.view = NetplayPage::View::Landing;
        page.focus = {};
        page.moved = false;
        page.focus_next = true;
        gopher64_uwp_netplay_discover(true);
    };

    if (view.phase == kNetplayEnded) {
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Room closed");
        draw->AddRectFilled(at(703, 330), at(1523, 720), rgba(40, 52, 80, 0.06f), 18.0f * scale_);
        draw->AddCircleFilled(at(1113, 416), 44.0f * scale_, amber, 48);
        draw->AddRectFilled(at(1108, 390), at(1118, 424), IM_COL32_WHITE, 3.0f * scale_);
        draw->AddRectFilled(at(1108, 432), at(1118, 442), IM_COL32_WHITE, 3.0f * scale_);
        netplay_centered(font_, 34, 486, kInk, view.message[0] ? view.message : "You left the room.", 740);
        const bool done = netplay_row({"done", 743, 632, 740, 0, "Back to Netplay", "", red, false, blue}, focused) == 1;
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Back to Netplay"}});
        if ((done || back) && !busy) {
            gopher64_uwp_netplay_dismiss();
            leave_room();
        }
        return;
    }

    const std::string progress = page.get(page.progress), error = page.get(page.error);
    bool ready = view.host;
    std::string host_name = "the host";
    for (int i = 0; i < view.member_count; ++i) {
        if (view.members[i].is_self) ready = view.members[i].ready;
        if (view.members[i].is_host) host_name = view.members[i].name;
    }

    if (!inside) {
        // On the way in: one thing happens, and one button stops it.
        const bool searching = view.phase == kNetplaySearching, offline = searching && view.internet == kNetplayFailed;
        draw->AddText(ui_font_, 54.0f * scale_, at(500, 200), kInk, "Join a room");
        draw->AddRectFilled(at(703, 310), at(1523, 740), rgba(0, 55, 165, 0.07f), 18.0f * scale_);
        netplay_spinner(1113, 390, 34, offline ? amber : blue);
        float y = netplay_centered(ui_font_, 40, 454, kInk,
                                   searching ? "Looking for the room " + pretty_code(view.code) : "Waiting for " + host_name + " to let you in", 760);
        if (view.game[0]) y = netplay_centered(font_, 30, y + 6, red, shorten(font_, 30.0f * scale_, 740.0f * scale_, view.game), 760);
        netplay_centered(font_, 28, y + 12, offline || !error.empty() ? red : soft,
                         offline         ? "No public relay answers. Check the internet connection of this device."
                         : searching     ? "The host must have the room open. Check the code if this takes more than a minute."
                         : !error.empty() ? error
                         : page.working  ? progress
                         : ready         ? "The game is in your library. You are ready."
                                         : "The host sees your name on the screen.",
                         740);
        const bool cancel = netplay_row({"cancel", 743, 662, 740, 0, "Cancel", "", red}, focused) == 1;
        draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::B, "Cancel"}});
        if ((cancel || back) && !busy) {
            command("leave");
            leave_room();
        }
        return;
    }

    draw->AddText(ui_font_, 54.0f * scale_, at(500, 196), kInk, view.host ? "Your room" : (host_name + "'s room").c_str());
    draw->AddText(font_, 30.0f * scale_, at(504, 258), soft, shorten(font_, 30.0f * scale_, 1220.0f * scale_, view.game).c_str());

    // One line that always says what happens now.
    std::string status;
    ImU32 status_color = amber;
    bool waiting = false;
    if (view.host) {
        status = view.blocker[0] ? view.blocker : "Everyone is connected. You can start the game!";
        if (!view.blocker[0]) status_color = green;
        waiting = view.blocker[0] != 0;
    } else if (!error.empty()) {
        status = error;
        status_color = red;
    } else if (!ready) {
        status = progress.empty() ? "Checking your library..." : progress;
        waiting = true;
    } else {
        status = "Ready! " + host_name + " starts the game when everyone is connected.";
        status_color = green;
    }
    draw->AddRectFilled(at(500, 300), at(1728, 352), (status_color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 26), 12.0f * scale_);
    if (waiting) netplay_spinner(530, 326, 11, status_color);
    else draw->AddCircleFilled(at(530, 326), 9.0f * scale_, status_color, 24);
    float status_size = 29.0f * scale_;
    while (status_size > 18.0f * scale_ && font_->CalcTextSizeA(status_size, FLT_MAX, 0.0f, status.c_str()).x > 1160.0f * scale_) status_size -= scale_;
    const float status_height = font_->CalcTextSizeA(status_size, FLT_MAX, 0.0f, status.c_str()).y;
    draw->AddText(font_, status_size, ImVec2(at(556, 0).x, at(0, 326).y - status_height * 0.5f), status_color, status.c_str());

    // Four places, in the colors of the N64 logo.
    static constexpr int kPlayer[4][3] = {{232, 32, 24}, {0, 55, 165}, {16, 140, 56}, {216, 150, 0}};
    bool on_player = false;
    for (int i = 0; i < view.max; ++i) {
        const float x = 500.0f + (i % 2) * 388.0f, y = 368.0f + (i / 2) * 98.0f, w = 378.0f, h = 88.0f;
        const int* c = kPlayer[i % 4];
        const std::string number = "P" + std::to_string(i + 1);
        const auto badge = [&](float alpha) {
            draw->AddCircleFilled(at(x + 46, y + 44), 27.0f * scale_, rgba(c[0], c[1], c[2], alpha), 40);
            const ImVec2 extent = ui_font_->CalcTextSizeA(27.0f * scale_, FLT_MAX, 0.0f, number.c_str());
            draw->AddText(ui_font_, 27.0f * scale_, ImVec2(at(x + 46, 0).x - extent.x * 0.5f, at(0, y + 44).y - extent.y * 0.5f), IM_COL32_WHITE, number.c_str());
        };
        if (i >= view.member_count) {
            draw->AddRect(at(x, y), at(x + w, y + h), rgba(40, 52, 80, 0.20f), 12.0f * scale_, 0, 2.0f * scale_);
            badge(0.28f);
            draw->AddText(font_, 28.0f * scale_, at(x + 88, y + 29), rgba(40, 52, 80, 0.55f), "Free place");
            continue;
        }
        const NetplayMember& member = view.members[i];
        const bool stuck = member.trouble && member.ping_ms < 0;
        const int action = netplay_spot(member.id, ImVec2(x, y), ImVec2(w, h), i / 2, i % 2, false, focused);
        draw->AddRectFilled(at(x, y), at(x + w, y + h), focused ? rgba(255, 152, 0, 0.18f) : rgba(c[0], c[1], c[2], 0.08f), 12.0f * scale_);
        draw->AddRect(at(x, y), at(x + w, y + h), focused ? rgba(255, 152, 0, 1.0f) : rgba(c[0], c[1], c[2], 0.35f), 12.0f * scale_, 0, (focused ? 3.0f : 1.5f) * scale_);
        badge(1.0f);
        std::string value;
        ImU32 color = green;
        int bars = 0;
        if (member.is_self) {
            value = view.host ? "You, the host" : ready ? "You, ready" : "You";
        } else if (stuck) {
            value = "Cannot connect";
            color = red;
        } else if (member.ping_ms < 0) {
            value = "Connecting...";
            color = amber;
        } else {
            bars = member.ping_ms <= 60 ? 3 : member.ping_ms <= 120 ? 2 : 1;
            color = bars == 3 ? green : bars == 2 ? amber : red;
            value = (bars == 3 ? "Good, " : bars == 2 ? "Fair, " : "Slow, ") + std::to_string(member.ping_ms) + " ms";
            if (!member.ready && !member.is_host) {
                value = "Checking the game";
                color = amber;
            }
        }
        draw->AddText(ui_font_, 31.0f * scale_, at(x + 88, y + 11), kInk, shorten(ui_font_, 31.0f * scale_, 220.0f * scale_, member.name).c_str());
        draw->AddText(font_, 26.0f * scale_, at(x + 88, y + 49), color, value.c_str());
        for (int b = 0; bars && b < 3; ++b)
            draw->AddRectFilled(at(x + w - 54 + b * 13, y + 52 - (b + 1) * 10), at(x + w - 45 + b * 13, y + 52), b < bars ? color : rgba(40, 52, 80, 0.18f), 2.0f * scale_);
        if (focused) {
            on_player = view.host && !member.is_self;
            help = stuck            ? "The two networks block a direct connection. Try another network, such as a phone hotspot, or the same network."
                   : member.is_self ? "This is you. Player 1 is always the host."
                                    : "How long a message takes to go there and back. Lower is better.";
        }
        if (action == 2 && on_player && focused && !blocked) {
            sfx_.play(Sfx::Back);
            command("kick", member.id);
        }
    }

    float y = view.max > 2 ? 576.0f : 478.0f;
    const auto next_row = [&] { const float now = y; y += 66.0f; return now; };
    if (view.host) {
        const bool can_start = !view.blocker[0];
        if (netplay_row({"start", 500, next_row(), 766, kStartLine, "Start the game", can_start ? "" : "Not yet", amber, false, can_start ? green : 0}, focused) == 1 && !blocked) {
            sfx_.play(can_start ? Sfx::Confirm : Sfx::Error);
            if (can_start) command("start");
        }
        if (focused) help = can_start ? "Starts the game for everyone in the room." : view.blocker;
        const std::string delay = (view.delay_automatic ? "Automatic, " : "") + std::to_string(view.delay) + (view.delay == 1 ? " frame" : " frames");
        const int step = netplay_row({"delay", 500, next_row(), 766, kStartLine + 1, "Input delay", delay, red, true}, focused);
        if (focused) help = "More delay makes slow connections smoother, but buttons react later. Automatic fits most games.";
        if ((step == 1 || step == -1) && !blocked) {
            sfx_.play(Sfx::Toggle);
            const int current = view.delay_automatic ? -1 : view.delay;
            command("delay", "", (current + 1 + step + 12) % 12 - 1);  // -1 (automatic) to 10
        }
    }
    constexpr int kLeaveLine = kStartLine + 2;
    const bool leave = netplay_row({"leave", 500, next_row(), 766, kLeaveLine, view.host ? "Close the room" : "Leave the room", "", red}, focused) == 1;
    const bool on_leave = focused;
    if (focused) help = view.host ? "The room ends for everyone." : "You can join again later with the same code.";

    // Right side: how friends get in, or what a guest should know.
    draw->AddRectFilled(at(1290, 368), at(1728, 788), rgba(0, 55, 165, 0.07f), 14.0f * scale_);
    draw->AddText(ui_font_, 29.0f * scale_, at(1312, 380), blue, view.host ? "Invite friends" : "Good to know");
    if (view.host) {
        const std::string code = pretty_code(view.code);
        draw->AddRectFilled(at(1310, 416), at(1708, 480), IM_COL32_WHITE, 10.0f * scale_);
        draw->AddRect(at(1310, 416), at(1708, 480), rgba(232, 32, 24, 0.45f), 10.0f * scale_, 0, 2.0f * scale_);
        const ImVec2 code_size = ui_font_->CalcTextSizeA(50.0f * scale_, FLT_MAX, 0.0f, code.c_str());
        draw->AddText(ui_font_, 50.0f * scale_, ImVec2(at(1509, 0).x - code_size.x * 0.5f, at(0, 448).y - code_size.y * 0.5f), red, code.c_str());
        const bool online = view.internet != kNetplayOff;
        std::string text = std::string("Let's play ") + view.game + " on Gopher 64! Open Netplay, choose Join a room and type the code " + code;
        if (text != page.qr_text) {
            page.qr_text = text;
            page.qr_size = gopher64_uwp_netplay_qr(text.c_str(), page.qr.data(), static_cast<int32_t>(page.qr.size()));
        }
        float text_y = 494;
        if (online && page.qr_size > 0) {
            // Whole pixels, or a phone cannot read it.
            const float module = std::max(1.0f, std::floor(176.0f * scale_ / page.qr_size));
            const float side = module * page.qr_size, quiet = module * 3;
            const ImVec2 corner(std::floor(at(1310, 0).x), std::floor(at(0, 494).y));
            draw->AddRectFilled(corner, ImVec2(corner.x + side + quiet * 2, corner.y + side + quiet * 2), IM_COL32_WHITE, 4.0f * scale_);
            for (int qy = 0; qy < page.qr_size; ++qy) {
                for (int qx = 0; qx < page.qr_size;) {
                    int end = qx;
                    while (end < page.qr_size && page.qr[qy * page.qr_size + end]) ++end;
                    if (end > qx) {
                        const ImVec2 min(corner.x + quiet + qx * module, corner.y + quiet + qy * module);
                        draw->AddRectFilled(min, ImVec2(min.x + (end - qx) * module, min.y + module), IM_COL32(0, 0, 0, 255));
                    }
                    qx = std::max(end, qx + 1);
                }
            }
            const float beside = (corner.x + side + quiet * 2 - origin_.x) / scale_ + 16.0f;
            draw->AddText(font_, 24.0f * scale_, at(beside, 496), kInk, "Scan with your phone to copy an invitation and send it to a friend.", nullptr,
                          (1716.0f - beside) * scale_);
            text_y = (corner.y + side + quiet * 2 - origin_.y) / scale_ + 8.0f;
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
        info += "\n\nYour saved games are not changed. The game uses the host's save.\n\nDuring the game, press {View} twice to leave. The game cannot be paused.";
        rich_text(draw, font_, 27.0f * scale_, at(1312, 424), kInk, info.c_str(), 400.0f * scale_);
    }

    draw_help(draw, font_, at(500, 796), scale_, help);
    if (on_player) draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::X, "Remove this player"}, {PadBtn::B, view.host ? "Close room" : "Leave"}});
    else draw_hint_bar(draw, font_, at(500, 846), scale_, 1.0f, {{PadBtn::A, "Select"}, {PadBtn::B, view.host ? "Close room" : "Leave"}});
    if (back) {
        // B never closes a room by accident: it goes to that choice, and A confirms it.
        sfx_.play(Sfx::Back);
        suppress_move_sfx_ = true;
        page.next = {kLeaveLine, 0};
        page.moved = true;
        show_toast(view.host ? "Press {A} to close the room." : "Press {A} to leave the room.");
    }
    if (leave && on_leave && !blocked) {
        command("leave");
        leave_room();
    }
    if (request) draw_netplay_request(view, busy);
}
void Shell::netplay_osk_done(const std::string& text) {
    if (osk_target_ == OskTarget::NetplayName) {
        netplay_set_name(text);
    } else if (!text.empty()) {
        netplay_->code_text = netplay_join(text) ? "" : text;
    }
}

}  // namespace g64shell
