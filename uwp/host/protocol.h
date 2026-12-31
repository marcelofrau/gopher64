#pragma once
// Port-owned: URI protocol activation command-line parser for Xbox frontends
// (LaunchPass, RetroPass, ES-DE). Expects queries in the standard format:
//   gopher64:?cmd=gopher64.exe "E:\Games\N64\Game.z64"&launchOnExit=LaunchPass:

#include <string>
#include <string_view>

// Extracts the ROM path from a UWP protocol `cmd` parameter (UTF-8).
// Returns an empty string when no path is present or the input contains a null byte.
std::string parse_protocol_cmd(std::string_view cmd);

// Returns true when `uri` looks like a valid URI scheme target (e.g. "LaunchPass:", "esde:").
bool is_valid_launch_on_exit(std::string_view uri);
