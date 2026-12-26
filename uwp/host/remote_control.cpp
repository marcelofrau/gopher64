// UWP-PORT: remote control state shared by the probe server, the host loop and the core (D-42).
#include "remote_control.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <utility>

namespace {
constexpr size_t kMaxSteps = 64;
constexpr long kMaxStepMs = 10000;
constexpr long kMaxTotalMs = 60000;
constexpr uint32_t kStickMask = 0xFFFF0000u;

using Clock = std::chrono::steady_clock;

std::mutex state_mutex;
std::string phase = "starting", title, message;
std::vector<RemoteGame> game_list;
RemoteCommand command;
std::deque<RemoteInputStep> input;
bool step_started = false;
Clock::time_point step_end;
Clock::time_point last_user_input = Clock::now();

std::string lower(std::string text) {
    for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string escape(const std::string& text) {
    std::string out;
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c >= 0x20) out.push_back(char(c));
    }
    return out;
}

bool parse_number(const std::string& text, long& value) {
    if (text.empty()) return false;
    char* end = nullptr;
    value = std::strtol(text.c_str(), &end, 10);
    return *end == '\0';
}

bool parse_token(const std::string& token, uint32_t& keys) {
    static const std::pair<const char*, int> buttons[] = {
        {"dr", 0}, {"dl", 1}, {"dd", 2}, {"du", 3}, {"start", 4}, {"z", 5},   {"b", 6},
        {"a", 7},  {"cr", 8}, {"cl", 9}, {"cd", 10}, {"cu", 11}, {"r", 12}, {"l", 13}};
    if (token == "none") return true;
    for (const auto& [name, bit] : buttons) {
        if (token == name) {
            keys |= 1u << bit;
            return true;
        }
    }
    long value = 0;
    if (token.size() < 2 || (token[0] != 'x' && token[0] != 'y') || !parse_number(token.substr(1), value) ||
        value < -85 || value > 85)
        return false;
    const int shift = token[0] == 'x' ? 16 : 24;
    keys = (keys & ~(0xFFu << shift)) | (uint32_t(uint8_t(int8_t(value))) << shift);
    return true;
}
} // namespace

bool remote_parse_input(const std::string& text, std::vector<RemoteInputStep>& steps, std::string& error) {
    steps.clear();
    long total = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t comma = std::min(text.find(',', pos), text.size());
        const std::string part = lower(text.substr(pos, comma - pos));
        const size_t colon = part.find(':');
        RemoteInputStep step;
        long ms = 0;
        bool ok = colon != std::string::npos && parse_number(part.substr(colon + 1), ms) && ms > 0 && ms <= kMaxStepMs;
        for (size_t at = 0; ok && at <= colon;) {
            const size_t plus = std::min(part.find('+', at), colon);
            ok = parse_token(part.substr(at, plus - at), step.keys);
            at = plus + 1;
        }
        total += ms;
        if (!ok || total > kMaxTotalMs || steps.size() == kMaxSteps) {
            error = "invalid input step: " + part;
            steps.clear();
            return false;
        }
        step.ms = uint32_t(ms);
        steps.push_back(step);
        pos = comma + 1;
    }
    return true;
}

std::string remote_url_decode(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
            out.push_back(char(std::strtol(text.substr(i + 1, 2).c_str(), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

void remote_set_phase(const char* new_phase, const std::string& new_title) {
    std::lock_guard<std::mutex> lock(state_mutex);
    phase = new_phase;
    title = new_title;
    input.clear();
    step_started = false;
}

bool remote_in_game() {
    std::lock_guard<std::mutex> lock(state_mutex);
    return phase == "game";
}

void remote_set_games(std::vector<RemoteGame> games) {
    std::lock_guard<std::mutex> lock(state_mutex);
    game_list = std::move(games);
}

std::vector<RemoteGame> remote_games() {
    std::lock_guard<std::mutex> lock(state_mutex);
    return game_list;
}

bool remote_find_game(const std::string& query, RemoteGame& game, std::string& error) {
    const std::vector<RemoteGame> games = remote_games();
    const std::string wanted = lower(query);
    if (wanted.empty()) {
        error = "missing game";
        return false;
    }
    if (std::all_of(wanted.begin(), wanted.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
        const size_t index = std::strtoul(wanted.c_str(), nullptr, 10);
        if (index < games.size()) {
            game = games[index];
            return true;
        }
    }
    int matches = 0;
    for (const RemoteGame& candidate : games) {
        const std::string name = lower(candidate.title);
        if (name == wanted) {
            game = candidate;
            return true;
        }
        if (name.find(wanted) != std::string::npos) {
            if (matches++ == 0) game = candidate;
        }
    }
    if (matches != 1) error = matches ? "more than one game matches" : "game not found";
    return matches == 1;
}

void remote_post_command(RemoteCommand next) {
    std::lock_guard<std::mutex> lock(state_mutex);
    command = std::move(next);
}

RemoteCommand remote_take_command() {
    std::lock_guard<std::mutex> lock(state_mutex);
    return std::exchange(command, {});
}

void remote_queue_input(std::vector<RemoteInputStep> steps) {
    std::lock_guard<std::mutex> lock(state_mutex);
    input.assign(steps.begin(), steps.end());
    step_started = false;
}

void remote_set_message(const std::string& text) {
    std::lock_guard<std::mutex> lock(state_mutex);
    message = text;
}

bool remote_take_message(std::string& text) {
    std::lock_guard<std::mutex> lock(state_mutex);
    if (message.empty()) return false;
    text = std::exchange(message, {});
    return true;
}

std::string remote_state_json() {
    std::lock_guard<std::mutex> lock(state_mutex);
    const auto idle = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - last_user_input).count();
    return "{\"phase\":\"" + phase + "\",\"title\":\"" + escape(title) + "\",\"games\":" +
           std::to_string(game_list.size()) + ",\"command_pending\":" +
           (command.kind == RemoteCommand::Kind::None ? "false" : "true") + ",\"input_steps\":" +
           std::to_string(input.size()) + ",\"user_idle_ms\":" + std::to_string(idle) + "}";
}

extern "C" uint32_t g64_uwp_remote_input(uint32_t keys) {
    std::lock_guard<std::mutex> lock(state_mutex);
    const auto now = Clock::now();
    if (keys != 0) last_user_input = now;
    // A step starts when the game first reads it, so slow loading cannot swallow a press.
    while (!input.empty() && step_started && now >= step_end) {
        input.pop_front();
        step_started = false;
    }
    if (input.empty()) return keys;
    if (!step_started) {
        step_started = true;
        step_end = now + std::chrono::milliseconds(input.front().ms);
    }
    const uint32_t remote = input.front().keys;
    // The person holding the controller keeps priority over the stick.
    const uint32_t stick = (keys & kStickMask) ? (keys & kStickMask) : (remote & kStickMask);
    return ((keys | remote) & ~kStickMask) | stick;
}
