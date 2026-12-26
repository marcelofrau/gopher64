// UWP-PORT: Lightweight HTTP live-probe server for PC/Xbox diagnostics (D-07).
// Listens on TCP port 8765 (requires privateNetworkClientServer capability on UWP).
// Read: /status, /config, /perf, /logs, /mem, /analyze, /dump, /probe, /state, /games. Live switches: /mode.
// Control (POST with X-G64-Control: 1): /launch, /resume, /exit, /input, /message.
#pragma once

#include <cstdint>
#include <string>

struct ProbeHostInfo {
    std::wstring local_state_dir;
    std::string package_version;
    std::string device_family;
    std::string configuration;
    uint16_t port = 8765;
    void (*get_memory_usage)(uint64_t* used_bytes, uint64_t* limit_bytes) = nullptr;
};

void probe_server_start(const ProbeHostInfo& info);
void probe_server_stop();
