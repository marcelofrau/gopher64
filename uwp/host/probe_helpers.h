#pragma once
// UWP-PORT: Pure, WinSock/WinRT-free HTTP & query parsing helpers for probe_server.cpp (D-07).

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>

namespace g64probe {

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(char(c));
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c >= 0x20) {
            out.push_back(char(c));
        }
    }
    return out;
}

inline std::string query_param(const std::string& query, const std::string& key) {
    if (key.empty()) return {};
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

inline int parse_vi_disable(const std::string& val) {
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

inline bool is_control_authorized(const std::string& method, std::string headers) {
    std::transform(headers.begin(), headers.end(), headers.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    return method == "POST" && headers.find("\r\nx-g64-control: 1\r\n") != std::string::npos;
}

inline void split_target(const std::string& target, std::string& path, std::string& query) {
    const size_t q = target.find('?');
    if (q != std::string::npos) {
        path = target.substr(0, q);
        query = target.substr(q + 1);
    } else {
        path = target;
        query.clear();
    }
}

inline std::string tail_lines(const std::string& buf, int max_lines) {
    const int limit = std::clamp(max_lines, 1, 5000);
    int lines = 0;
    size_t pos = buf.size();
    while (pos > 0) {
        --pos;
        if (buf[pos] == '\n' && pos + 1 < buf.size()) {
            if (++lines >= limit) {
                pos++;
                break;
            }
        }
    }
    return buf.substr(pos);
}

} // namespace g64probe
