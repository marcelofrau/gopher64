// UWP-PORT: remote control state shared by the probe server, the host loop and the core (D-42).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct RemoteGame {
    std::string title, path, cart_id, region;
};

struct RemoteInputStep {
    uint32_t keys = 0;  // same layout as the N64 controller word in src/ui/input.rs
    uint32_t ms = 0;
};

struct RemoteCommand {
    enum class Kind { None, Launch, Resume, NetplayCreate, NetplayJoin, NetplayName } kind = Kind::None;
    std::string path;  // NetplayJoin: the room code; NetplayName: the name
    int players = 2;
    bool internet = false;
};

// "start:100,none:500,a+y70:200": buttons joined by '+', then the hold time in milliseconds.
bool remote_parse_input(const std::string& text, std::vector<RemoteInputStep>& steps, std::string& error);
std::string remote_url_decode(const std::string& text);

void remote_set_phase(const char* phase, const std::string& title = {});
bool remote_in_game();
void remote_set_games(std::vector<RemoteGame> games);
std::vector<RemoteGame> remote_games();
// Accepts a list index, an exact title or a unique part of a title.
bool remote_find_game(const std::string& query, RemoteGame& game, std::string& error);

void remote_post_command(RemoteCommand command);
RemoteCommand remote_take_command();
void remote_queue_input(std::vector<RemoteInputStep> steps);
void remote_set_message(const std::string& text);
bool remote_take_message(std::string& text);
std::string remote_state_json();

// Called by the core on every player 1 read. Returns `keys` with the active remote step merged in.
extern "C" uint32_t g64_uwp_remote_input(uint32_t keys);
