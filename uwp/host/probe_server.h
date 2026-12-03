// UWP-PORT: Lightweight HTTP live-probe server for PC/Xbox diagnostics (D-07).
// Listens on TCP port 8765 (requires privateNetworkClientServer capability on UWP).
// Endpoints: /status, /logs, /mem, /analyze, /dump, /mode, /probe.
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
