// UWP-PORT: Lightweight HTTP live-probe server for PC/Xbox diagnostics (D-07).
#define NOMINMAX
#include "probe_server.h"
#include "host_log.h"
#include "remote_control.h"
#include "../shell/netplay_abi.h"

#include <SDL3/SDL_events.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <share.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

extern "C" {
int g64_uwp_probe_get_status(char* out, int cap);
int g64_uwp_probe_get_perf(char* out, int cap, int reset);
int g64_uwp_probe_set_mode(int blit_mode, int blend_override, int vi_disable_mask, int osd_override);
int g64_uwp_probe_set_scaling_filter(int scaling_filter);
int g64_uwp_probe_set_dynarec(int enabled);
int g64_uwp_probe_exec(const char* kind, const char* arg, uint32_t offset, uint32_t len,
                       uint8_t** out_data, uint32_t* out_size, int* out_is_binary);
void g64_uwp_probe_free(uint8_t* data);
void g64_uwp_probe_message(const char* text);
void gopher64_uwp_string_free(char* ptr);
}

namespace {
std::atomic<bool> server_running{false};
std::thread server_thread;
ProbeHostInfo host_info;
uint64_t start_tick_ms = 0;

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(char(c)); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c >= 0x20) out.push_back(char(c));
    }
    return out;
}

std::string env_str(const char* name) {
    char buf[512] = {};
    const DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));
    return (n > 0 && n < sizeof(buf)) ? std::string(buf, n) : std::string();
}

std::string query_param(const std::string& query, const std::string& key) {
    const std::string needle = key + "=";
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        if (amp - pos >= needle.size() && query.compare(pos, needle.size(), needle) == 0) {
            return query.substr(pos + needle.size(), amp - pos - needle.size());
        }
        pos = amp + 1;
    }
    return {};
}

int parse_vi_disable(const std::string& val) {
    if (val.empty()) return -2;
    if (val == "none" || val == "0") return 0;
    if (val == "all") return 0x3f;
    char* end = nullptr;
    long num = std::strtol(val.c_str(), &end, 0);
    if (end && *end == '\0') return int(num & 0x3f);
    static const char* const tokens[] = {"aa", "scale", "serrate", "dither", "divot", "gamma"};
    int mask = 0;
    const std::string wrapped = "," + val + ",";
    for (int i = 0; i < 6; i++) {
        if (wrapped.find(std::string(",") + tokens[i] + ",") != std::string::npos) mask |= (1 << i);
    }
    return mask;
}

void send_all(SOCKET sock, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = send(sock, data + sent, int(std::min<size_t>(len - sent, 65536)), 0);
        if (n <= 0) break;
        sent += size_t(n);
    }
}

void send_response(SOCKET sock, int code, const char* status, const char* content_type,
                   const void* body, size_t body_len, const std::string& extra_headers = {}) {
    char header[512];
    int n = std::snprintf(
        header, sizeof(header),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\nConnection: close\r\n%s\r\n",
        code, status, content_type, body_len, extra_headers.c_str());
    if (n > 0) send_all(sock, header, size_t(n));
    if (body && body_len) send_all(sock, static_cast<const char*>(body), body_len);
}

void send_json(SOCKET sock, int code, const char* status, const std::string& json) {
    send_response(sock, code, status, "application/json", json.data(), json.size());
}

std::string build_status_json() {
    char core_buf[4096] = "{}";
    if (g64_uwp_probe_get_status(core_buf, sizeof(core_buf)) <= 0) {
        strcpy_s(core_buf, sizeof(core_buf), "{}");
    }
    uint64_t mem_used = 0, mem_limit = 0;
    if (host_info.get_memory_usage) host_info.get_memory_usage(&mem_used, &mem_limit);
    const uint64_t uptime = GetTickCount64() - start_tick_ms;

    char head[2048];
    std::snprintf(
        head, sizeof(head),
        "{\"host\":{\"package\":\"%s\",\"device_family\":\"%s\",\"config\":\"%s\","
        "\"uptime_ms\":%llu,\"mem_used_mb\":%.1f,\"mem_limit_mb\":%.1f,"
        "\"env\":{\"DZN_DEBUG\":\"%s\",\"G64_PRESENT_COPY\":\"%s\",\"G64_VI_DISABLE\":\"%s\","
        "\"G64_UBERSHADER\":\"%s\",\"G64_SHOW_FPS\":\"%s\",\"G64_GAME_TITLE\":\"%s\","
        "\"G64_VI_DUMP_FRAMES\":\"%s\",\"PARALLEL_RDP_SUBGROUP\":\"%s\"}},"
        "\"core\":",
        json_escape(host_info.package_version).c_str(),
        json_escape(host_info.device_family).c_str(),
        json_escape(host_info.configuration).c_str(),
        (unsigned long long)uptime,
        double(mem_used) / (1024.0 * 1024.0),
        double(mem_limit) / (1024.0 * 1024.0),
        json_escape(env_str("DZN_DEBUG")).c_str(),
        json_escape(env_str("G64_PRESENT_COPY")).c_str(),
        json_escape(env_str("G64_VI_DISABLE")).c_str(),
        json_escape(env_str("G64_UBERSHADER")).c_str(),
        json_escape(env_str("G64_SHOW_FPS")).c_str(),
        json_escape(env_str("G64_GAME_TITLE")).c_str(),
        json_escape(env_str("G64_VI_DUMP_FRAMES")).c_str(),
        json_escape(env_str("PARALLEL_RDP_SUBGROUP")).c_str());
    return std::string(head) + core_buf + "}";
}

void handle_config(SOCKET sock) {
    const auto path = std::filesystem::path(host_info.local_state_dir) / L"config" / L"config.json";
    FILE* f = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
    if (!f) {
        send_json(sock, 200, "OK", "{}");
        return;
    }
    _fseeki64(f, 0, SEEK_END);
    const long long total = _ftelli64(f);
    std::string out;
    if (total > 0 && total <= 512 * 1024) {
        _fseeki64(f, 0, SEEK_SET);
        out.resize(size_t(total));
        const size_t got = std::fread(out.data(), 1, size_t(total), f);
        out.resize(got);
    } else {
        out = "{}";
    }
    std::fclose(f);
    send_json(sock, 200, "OK", out);
}

void handle_perf(SOCKET sock, const std::string& query) {
    const int reset = (query_param(query, "reset") == "1") ? 1 : 0;
    char perf_buf[4096] = "{}";
    if (g64_uwp_probe_get_perf(perf_buf, sizeof(perf_buf), reset) <= 0) {
        strcpy_s(perf_buf, sizeof(perf_buf), "{\"error\":\"perf unavailable\"}");
    }
    send_json(sock, 200, "OK", perf_buf);
}

void handle_logs(SOCKET sock, const std::string& query) {
    const std::string which = query_param(query, "file");
    const std::wstring filename = (which == "mesa") ? L"gopher64-mesa.log" : L"gopher64-host.log";
    const auto path = std::filesystem::path(host_info.local_state_dir) / filename;
    FILE* f = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
    if (!f) {
        send_response(sock, 404, "Not Found", "text/plain", "log file not found\n", 19);
        return;
    }
    _fseeki64(f, 0, SEEK_END);
    const long long total = _ftelli64(f);
    const std::string since_str = query_param(query, "since");
    const std::string tail_str = query_param(query, "tail");

    std::string out;
    constexpr long long max_bytes = 512 * 1024;
    if (!since_str.empty()) {
        long long since = std::strtoll(since_str.c_str(), nullptr, 10);
        if (since < 0) since = 0;
        if (since < total) {
            const long long to_read = std::min(total - since, max_bytes);
            _fseeki64(f, since, SEEK_SET);
            out.resize(size_t(to_read));
            const size_t got = std::fread(out.data(), 1, size_t(to_read), f);
            out.resize(got);
        }
    } else {
        const int tail_lines = tail_str.empty() ? 200 : std::clamp(std::atoi(tail_str.c_str()), 1, 5000);
        const long long read_from = std::max<long long>(0, total - max_bytes);
        const long long to_read = total - read_from;
        _fseeki64(f, read_from, SEEK_SET);
        std::string buf(size_t(to_read), '\0');
        const size_t got = std::fread(buf.data(), 1, size_t(to_read), f);
        buf.resize(got);
        int lines = 0;
        size_t pos = buf.size();
        while (pos > 0) {
            --pos;
            if (buf[pos] == '\n' && pos + 1 < buf.size()) {
                if (++lines >= tail_lines) { pos++; break; }
            }
        }
        out = buf.substr(pos);
    }
    std::fclose(f);
    const std::string extra = "X-Log-Size: " + std::to_string(total) + "\r\n";
    send_response(sock, 200, "OK", "text/plain; charset=utf-8", out.data(), out.size(), extra);
}

// Leaves the running game the same way the View button does.
void push_exit_game() {
    SDL_Event event;
    SDL_zero(event);
    event.type = SDL_EVENT_USER;
    event.user.code = 3; // USER_EVENT_EXIT_GAME
    SDL_PushEvent(&event);
}

// Room, connection and rollback figures (D-46).
void handle_netplay(SOCKET sock) {
    char* json = gopher64_uwp_netplay_json();
    send_json(sock, 200, "OK", json ? json : "{}");
    gopher64_uwp_string_free(json);
}

void handle_games(SOCKET sock) {
    std::string out = "[";
    const auto games = remote_games();
    for (size_t i = 0; i < games.size(); ++i) {
        out += (i ? ",{\"index\":" : "{\"index\":") + std::to_string(i) + ",\"title\":\"" + json_escape(games[i].title) +
               "\",\"cart_id\":\"" + json_escape(games[i].cart_id) + "\",\"region\":\"" +
               json_escape(games[i].region) + "\"}";
    }
    send_json(sock, 200, "OK", out + "]");
}

// State-changing routes. The custom header forces a CORS preflight, which this server never approves, so
// a web page open on the same network cannot drive the console.
void handle_control(SOCKET sock, const std::string& path, const std::string& query, const std::string& method,
                    std::string headers) {
    std::transform(headers.begin(), headers.end(), headers.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    if (method != "POST" || headers.find("\r\nx-g64-control: 1\r\n") == std::string::npos) {
        send_json(sock, 403, "Forbidden", "{\"error\":\"control routes need POST and X-G64-Control: 1\"}");
        return;
    }
    const auto fail = [&](const std::string& error) {
        send_json(sock, 409, "Conflict", "{\"error\":\"" + json_escape(error) + "\"}");
    };
    const auto param = [&](const char* name) { return remote_url_decode(query_param(query, name)); };
    std::string error;
    if (path == "/launch") {
        RemoteGame game;
        if (!remote_find_game(param("game"), game, error)) return fail(error);
        remote_post_command({RemoteCommand::Kind::Launch, game.path});
        if (remote_in_game()) push_exit_game();
        host_log("probe", "remote launch: " + game.title);
    } else if (path == "/resume") {
        if (remote_in_game()) return fail("a game is running");
        remote_post_command({RemoteCommand::Kind::Resume, {}});
    } else if (path == "/exit") {
        if (!remote_in_game()) return fail("no game is running");
        push_exit_game();
        host_log("probe", "remote exit");
    } else if (path == "/input") {
        std::vector<RemoteInputStep> steps;
        if (!remote_in_game()) return fail("no game is running");
        if (!remote_parse_input(param("seq"), steps, error)) return fail(error);
        remote_queue_input(std::move(steps));
    } else if (path == "/netplay/do") {
        const std::string action = param("action");
        if (action == "create" || action == "join" || action == "name") {
            if (remote_in_game()) return fail("a game is running");
            RemoteCommand command;
            if (action == "create") {
                RemoteGame game;
                if (!remote_find_game(param("game"), game, error)) return fail(error);
                command.kind = RemoteCommand::Kind::NetplayCreate;
                command.path = game.path;
                if (const int players = std::atoi(param("players").c_str())) command.players = players;
                command.internet = param("internet") == "1";
            } else {
                command.kind = action == "join" ? RemoteCommand::Kind::NetplayJoin : RemoteCommand::Kind::NetplayName;
                command.path = param("value");
            }
            remote_post_command(std::move(command));
        } else if (!gopher64_uwp_netplay_command(action.c_str(), param("id").c_str(), std::atoi(param("value").c_str()))) {
            return fail("no room is open, or the action is unknown");
        }
        host_log("probe", "remote netplay: " + action);
        return handle_netplay(sock);
    } else {
        const std::string text = param("text").substr(0, 200);
        if (text.empty()) return fail("missing text");
        if (remote_in_game()) g64_uwp_probe_message(text.c_str());
        else remote_set_message(text);
    }
    send_json(sock, 200, "OK", remote_state_json());
}

void handle_client(SOCKET sock) {    DWORD timeout_ms = 2000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    char req[2048] = {};
    int n = recv(sock, req, sizeof(req) - 1, 0);
    if (n <= 0) return;

    // Parse first line: METHOD PATH HTTP/1.x
    char method[16] = {}, raw_target[1024] = {};
    if (sscanf_s(req, "%15s %1023s", method, unsigned(sizeof(method)),
                 raw_target, unsigned(sizeof(raw_target))) != 2) {
        send_json(sock, 400, "Bad Request", "{\"error\":\"malformed request\"}");
        return;
    }

    std::string target(raw_target);
    std::string path = target, query;
    const size_t q = target.find('?');
    if (q != std::string::npos) {
        path = target.substr(0, q);
        query = target.substr(q + 1);
    }

    if (path == "/" || path == "/status") {
        send_json(sock, 200, "OK", build_status_json());
    } else if (path == "/state") {
        send_json(sock, 200, "OK", remote_state_json());
    } else if (path == "/games") {
        handle_games(sock);
    } else if (path == "/netplay") {
        handle_netplay(sock);
    } else if (path == "/netplay/do" || path == "/launch" || path == "/resume" || path == "/exit" || path == "/input" || path == "/message") {
        handle_control(sock, path, query, method, req);
    } else if (path == "/config") {
        handle_config(sock);    } else if (path == "/perf") {
        handle_perf(sock, query);
    } else if (path == "/logs") {
        handle_logs(sock, query);
    } else if (path == "/mode") {
        auto parse_int = [&](const std::string& k) -> int {
            const std::string v = query_param(query, k);
            return v.empty() ? -2 : std::atoi(v.c_str());
        };
        const int blit = parse_int("blit");
        const int blend = parse_int("blend");
        const int osd = parse_int("osd");
        const int vi_dis = parse_vi_disable(query_param(query, "vi_disable"));
        const int sf = parse_int("scaling_filter");
        const int dynarec = parse_int("dynarec");
        g64_uwp_probe_set_mode(blit, blend, vi_dis, osd);
        if (sf >= -1) g64_uwp_probe_set_scaling_filter(sf);
        if (dynarec >= 0 && dynarec <= 2) g64_uwp_probe_set_dynarec(dynarec);
        send_json(sock, 200, "OK", build_status_json());
    } else if (path == "/analyze" || path == "/dump" || path == "/mem" || path == "/probe") {
        const char* kind = path.c_str() + 1;
        std::string arg;
        uint32_t offset = 0, len = 0;
        if (path == "/analyze" || path == "/dump") {
            arg = query_param(query, "stage");
            if (arg.empty()) arg = "post_blit";
        } else if (path == "/probe") {
            arg = query_param(query, "test");
            if (arg.empty()) arg = "rtv_to_srv";
        } else if (path == "/mem") {
            const std::string off_s = query_param(query, "offset");
            const std::string len_s = query_param(query, "len");
            if (!off_s.empty()) offset = uint32_t(std::strtoul(off_s.c_str(), nullptr, 0));
            if (!len_s.empty()) len = uint32_t(std::strtoul(len_s.c_str(), nullptr, 0));
        }

        uint8_t* data = nullptr;
        uint32_t size = 0;
        int is_bin = 0;
        const int rc = g64_uwp_probe_exec(kind, arg.c_str(), offset, len, &data, &size, &is_bin);
        if (rc != 0) {
            const char* err = (rc == -2) ? "{\"error\":\"probe busy\"}"
                                         : "{\"error\":\"no active game frame (timeout)\"}";
            send_json(sock, 503, "Service Unavailable", err);
            return;
        }
        if (is_bin) {
            send_response(sock, 200, "OK", "image/bmp", data, size);
        } else {
            send_response(sock, 200, "OK", "application/json", data, size);
        }
        g64_uwp_probe_free(data);
    } else {
        send_json(sock, 404, "Not Found",
                  "{\"error\":\"unknown route\",\"routes\":[\"/status\",\"/config\",\"/perf\","
                   "\"/logs\",\"/mem\",\"/analyze\",\"/dump\",\"/mode\",\"/probe\",\"/state\",\"/games\","
                   "\"/launch\",\"/resume\",\"/exit\",\"/input\",\"/message\",\"/netplay\",\"/netplay/do\"]}");
    }
}

void server_loop() {
    WSADATA wsa = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        host_log("probe", "WSAStartup failed");
        return;
    }
    SOCKET listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_sock == INVALID_SOCKET) {
        host_log("probe", "socket() failed: " + std::to_string(WSAGetLastError()));
        WSACleanup();
        return;
    }
    // Exclusive, so a second copy of the app on one PC gets the next port instead of sharing this one.
    int exclusive = 1;
    setsockopt(listen_sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    int bound = SOCKET_ERROR;
    for (int attempt = 0; attempt < 4 && bound == SOCKET_ERROR; ++attempt) {
        if (attempt) ++host_info.port;
        addr.sin_port = htons(host_info.port);
        bound = bind(listen_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    }
    if (bound == SOCKET_ERROR ||
        listen(listen_sock, 4) == SOCKET_ERROR) {
        host_log("probe", "bind/listen on port " + std::to_string(host_info.port) +
                              " failed: " + std::to_string(WSAGetLastError()));
        closesocket(listen_sock);
        WSACleanup();
        return;
    }
    host_log("probe", "Live HTTP probe listening on port " + std::to_string(host_info.port));

    while (server_running.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(listen_sock, &rfds);
        timeval tv = {0, 200000}; // 200 ms poll for clean shutdown
        int ready = select(0, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;
        SOCKET client = accept(listen_sock, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        handle_client(client);
        closesocket(client);
    }
    closesocket(listen_sock);
    WSACleanup();
    host_log("probe", "Live HTTP probe stopped");
}
} // namespace

void probe_server_start(const ProbeHostInfo& info) {
    if (server_running.exchange(true)) return;
    host_info = info;
    start_tick_ms = GetTickCount64();
    server_thread = std::thread(server_loop);
}

void probe_server_stop() {
    if (!server_running.exchange(false)) return;
    if (server_thread.joinable()) server_thread.join();
}
