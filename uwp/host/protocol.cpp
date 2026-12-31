// Port-owned. See protocol.h.
#include "protocol.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <iomanip>
#include <sstream>
#include <vector>

namespace {

std::string ascii_lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool ends_with(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool is_leading_executable(std::string_view token) {
    const std::string lower = ascii_lower(token);
    if (ends_with(lower, ".exe")) return true;
    return lower == "gopher64" || lower == "gopher64-uwp";
}

}  // namespace

std::string parse_protocol_cmd(std::string_view cmd) {
    if (cmd.empty() || cmd.find('\0') != std::string_view::npos) return {};

    // Gopher64 CLI options that take a separate value token (from src/lib.rs).
    static constexpr std::array<std::string_view, 11> kValueOptions{
        "--overclock",
        "--disable-expansion-pak",
        "--cheats",
        "--netplay-server-addr",
        "--netplay-player-number",
        "--netplay-number-of-players",
        "--netplay-input-delay",
        "--configure-input-profile",
        "--deadzone",
        "--bind-input-profile",
        "--assign-controller",
    };

    std::istringstream stream{std::string(cmd)};
    std::vector<std::string> args;
    // Escape character '\0' preserves Windows backslashes inside double-quoted paths.
    for (std::string token; stream >> std::quoted(token, '"', '\0');) {
        if (!token.empty()) args.push_back(std::move(token));
    }
    if (args.empty()) return {};

    if (is_leading_executable(args.front())) {
        args.erase(args.begin());
    }

    std::string path;
    bool after_double_dash = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (!after_double_dash) {
            if (arg == "--") {
                after_double_dash = true;
                continue;
            }
            if (starts_with(arg, "--exec=")) {
                return arg.substr(7);
            }
            if (arg == "-e" || arg == "--exec") {
                if (i + 1 < args.size()) return args[i + 1];
                continue;
            }
            if (arg == "--port") {
                ++i;
                continue;
            }
            if (starts_with(arg, "-")) {
                if (std::find(kValueOptions.begin(), kValueOptions.end(), arg) != kValueOptions.end()) {
                    ++i;
                }
                continue;
            }
        }
        if (!path.empty()) path += ' ';
        path += arg;
    }
    return path;
}

bool is_valid_launch_on_exit(std::string_view uri) {
    if (uri.empty()) return false;
    const size_t colon = uri.find(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    if (!std::isalpha(static_cast<unsigned char>(uri[0]))) return false;
    for (size_t i = 1; i < colon; ++i) {
        const unsigned char c = static_cast<unsigned char>(uri[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') return false;
    }
    for (unsigned char c : uri) {
        if (c <= 0x20 || c == 0x7F) return false;
    }
    return true;
}
