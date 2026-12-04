// Port-owned (P5 shell). See ra.h.
#include "ra.h"

#include <windows.h>
#include <fileapifromapp.h>

#ifndef G64_SHELL_NO_HTTP
#ifdef GetCurrentTime
#undef GetCurrentTime
#endif
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include <winrt/Windows.Web.Http.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <optional>
#include <sstream>

#include "metadata.h"

#ifndef G64_RA_NO_RUST_ABI
extern "C" bool gopher64_uwp_with_rom_bytes(const char* path,
                                            void (*callback)(const uint8_t* data, size_t len, void* userdata),
                                            void* userdata);
#endif

namespace g64shell {
namespace {

constexpr size_t kMaxRaRomBytes = 64u * 1024u * 1024u;
constexpr size_t kMaxHttpBytes = 16u * 1024u * 1024u;
constexpr DWORD kHttpTimeoutMs = 20000;
constexpr const char* kRaEndpoint = "https://retroachievements.org/dorequest.php";
constexpr const char* kRaMediaHost = "https://media.retroachievements.org";

// ---- RFC 1321 MD5 (matches rcheevos src/rhash/md5.c) -------------------------------------------
struct Md5Ctx {
    uint32_t state[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    uint64_t count = 0;  // bytes processed
    uint8_t buffer[64] = {};

    static uint32_t rotl(uint32_t x, uint32_t n) { return (x << n) | (x >> (32u - n)); }

    void transform(const uint8_t block[64]) {
        static constexpr uint32_t kT[64] = {
            0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
            0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
            0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
            0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
            0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
            0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
            0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
            0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u};
        static constexpr uint32_t kS[64] = {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
            5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21,
            6, 10, 15, 21, 6, 10, 15, 21};

        uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = static_cast<uint32_t>(block[i * 4]) | (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 16) | (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
        }

        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t f = 0, g = 0;
            if (i < 16) {
                f = (b & c) | ((~b) & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | ((~d) & c);
                g = (5u * i + 1u) & 15u;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3u * i + 5u) & 15u;
            } else {
                f = c ^ (b | (~d));
                g = (7u * i) & 15u;
            }
            const uint32_t tmp = d;
            d = c;
            c = b;
            b = b + rotl(a + f + kT[i] + m[g], kS[i]);
            a = tmp;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
    }

    void update(const uint8_t* data, size_t len) {
        size_t idx = static_cast<size_t>(count & 63u);
        count += len;
        size_t i = 0;
        if (idx > 0) {
            const size_t take = std::min<size_t>(64u - idx, len);
            std::memcpy(buffer + idx, data, take);
            idx += take;
            i += take;
            if (idx == 64u) transform(buffer);
        }
        for (; i + 64u <= len; i += 64u) transform(data + i);
        if (i < len) std::memcpy(buffer, data + i, len - i);
    }

    std::string finish_hex() {
        const uint64_t bits = count * 8u;
        uint8_t pad[64] = {0x80};
        const size_t idx = static_cast<size_t>(count & 63u);
        const size_t pad_len = (idx < 56u) ? (56u - idx) : (120u - idx);
        update(pad, pad_len);
        uint8_t len_le[8];
        for (int i = 0; i < 8; ++i) len_le[i] = static_cast<uint8_t>((bits >> (i * 8)) & 0xFFu);
        update(len_le, 8);

        static const char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(32);
        for (int w = 0; w < 4; ++w) {
            for (int b = 0; b < 4; ++b) {
                const uint8_t byte = static_cast<uint8_t>((state[w] >> (b * 8)) & 0xFFu);
                out.push_back(kHex[byte >> 4]);
                out.push_back(kHex[byte & 0x0F]);
            }
        }
        return out;
    }
};

void byteswap16_inplace(uint8_t* buf, size_t len) {
    for (size_t i = 0; i + 1 < len; i += 2) std::swap(buf[i], buf[i + 1]);
}

void byteswap32_inplace(uint8_t* buf, size_t len) {
    for (size_t i = 0; i + 3 < len; i += 4) {
        std::swap(buf[i], buf[i + 3]);
        std::swap(buf[i + 1], buf[i + 2]);
    }
}

bool is_archive_ext_w(const std::wstring& path) {
    const auto dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".zip" || ext == L".7z";
}

// ---- Structured JSON walker (key-order independent, zero external deps) ------------------------
void skip_ws(const std::string& s, size_t& p) {
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p;
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

void append_utf8_cp(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
    else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool parse_json_str(const std::string& s, size_t& p, std::string& out) {
    out.clear();
    skip_ws(s, p);
    if (p >= s.size()) return false;
    if (s.compare(p, 4, "null") == 0) {
        p += 4;
        return true;
    }
    if (s[p] != '"') return false;
    ++p;
    while (p < s.size()) {
        const char c = s[p++];
        if (c == '"') return true;
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (p >= s.size()) return false;
        const char e = s[p++];
        switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            if (p + 4 > s.size()) return false;
            uint32_t cp = 0;
            for (int k = 0; k < 4; ++k) {
                const int v = hex_nibble(s[p + k]);
                if (v < 0) return false;
                cp = (cp << 4) | static_cast<uint32_t>(v);
            }
            p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= s.size() && s[p] == '\\' && s[p + 1] == 'u') {
                uint32_t low = 0;
                bool ok = true;
                for (int k = 0; k < 4; ++k) {
                    const int v = hex_nibble(s[p + 2 + k]);
                    if (v < 0) { ok = false; break; }
                    low = (low << 4) | static_cast<uint32_t>(v);
                }
                if (ok && low >= 0xDC00 && low <= 0xDFFF) {
                    p += 6;
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                }
            }
            append_utf8_cp(out, cp);
            break;
        }
        default: out.push_back(e); break;
        }
    }
    return false;
}

bool parse_json_bool(const std::string& s, size_t& p, bool& out) {
    skip_ws(s, p);
    if (s.compare(p, 4, "true") == 0) { out = true; p += 4; return true; }
    if (s.compare(p, 5, "false") == 0) { out = false; p += 5; return true; }
    if (p < s.size() && (s[p] == '0' || s[p] == '1')) { out = (s[p] == '1'); ++p; return true; }
    return false;
}

bool parse_json_u64(const std::string& s, size_t& p, uint64_t& out) {
    skip_ws(s, p);
    if (p >= s.size()) return false;
    if (s.compare(p, 4, "null") == 0) { out = 0; p += 4; return true; }
    const bool quoted = (s[p] == '"');
    if (quoted) ++p;
    if (p >= s.size() || (!std::isdigit(static_cast<unsigned char>(s[p])) && s[p] != '-')) return false;
    char* end = nullptr;
    if (s[p] == '-') {
        (void)std::strtoll(s.c_str() + p, &end, 10);
        out = 0;
    } else {
        out = std::strtoull(s.c_str() + p, &end, 10);
    }
    if (end == s.c_str() + p) return false;
    p = static_cast<size_t>(end - s.c_str());
    if (quoted && p < s.size() && s[p] == '"') ++p;
    return true;
}

bool parse_json_u32(const std::string& s, size_t& p, uint32_t& out) {
    uint64_t v = 0;
    if (!parse_json_u64(s, p, v)) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool parse_json_float(const std::string& s, size_t& p, float& out) {
    skip_ws(s, p);
    if (p >= s.size()) return false;
    if (s.compare(p, 4, "null") == 0) { out = 0.0f; p += 4; return true; }
    const bool quoted = (s[p] == '"');
    if (quoted) ++p;
    char* end = nullptr;
    out = std::strtof(s.c_str() + p, &end);
    if (end == s.c_str() + p) return false;
    p = static_cast<size_t>(end - s.c_str());
    if (quoted && p < s.size() && s[p] == '"') ++p;
    return true;
}

bool skip_json_value(const std::string& s, size_t& p) {
    skip_ws(s, p);
    if (p >= s.size()) return false;
    const char c = s[p];
    if (c == '"') {
        std::string dummy;
        return parse_json_str(s, p, dummy);
    }
    if (c == '{') {
        ++p;
        while (p < s.size()) {
            skip_ws(s, p);
            if (p < s.size() && s[p] == '}') { ++p; return true; }
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            std::string key;
            if (!parse_json_str(s, p, key)) return false;
            skip_ws(s, p);
            if (p >= s.size() || s[p] != ':') return false;
            ++p;
            if (!skip_json_value(s, p)) return false;
        }
        return false;
    }
    if (c == '[') {
        ++p;
        while (p < s.size()) {
            skip_ws(s, p);
            if (p < s.size() && s[p] == ']') { ++p; return true; }
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            if (!skip_json_value(s, p)) return false;
        }
        return false;
    }
    while (p < s.size() && s[p] != ',' && s[p] != '}' && s[p] != ']' && s[p] != ' ' && s[p] != '\t' &&
           s[p] != '\n' && s[p] != '\r') {
        ++p;
    }
    return true;
}

template <typename Fn>
bool for_each_json_field(const std::string& s, size_t& p, Fn&& on_field) {
    skip_ws(s, p);
    if (p >= s.size() || s[p] != '{') return false;
    ++p;
    while (p < s.size()) {
        skip_ws(s, p);
        if (p < s.size() && s[p] == '}') { ++p; return true; }
        if (p < s.size() && s[p] == ',') { ++p; continue; }
        std::string key;
        if (!parse_json_str(s, p, key)) return false;
        skip_ws(s, p);
        if (p >= s.size() || s[p] != ':') return false;
        ++p;
        skip_ws(s, p);
        if (!on_field(key, p)) return false;
    }
    return false;
}

std::string extract_stem_filename(const std::string& raw) {
    if (raw.empty()) return {};
    const size_t slash = raw.find_last_of("/\\");
    const size_t start = (slash == std::string::npos) ? 0 : slash + 1;
    const size_t dot = raw.find_last_of('.');
    if (dot != std::string::npos && dot > start) return raw.substr(start, dot - start);
    return raw.substr(start);
}

void strip_missable_tag(std::string& title, RAAchievementType& type) {
    if (title.size() >= 3 && title.compare(0, 3, "[m]") == 0) {
        size_t k = 3;
        while (k < title.size() && title[k] == ' ') ++k;
        title.erase(0, k);
        type = RAAchievementType::Missable;
    } else if (title.size() >= 3 && title.compare(title.size() - 3, 3, "[m]") == 0) {
        size_t len = title.size() - 3;
        while (len > 0 && title[len - 1] == ' ') --len;
        title.resize(len);
        type = RAAchievementType::Missable;
    }
}

bool is_png_or_jpg(const std::string& bytes) {
    if (bytes.size() >= 8 && static_cast<uint8_t>(bytes[0]) == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' &&
        bytes[3] == 'G')
        return true;
    if (bytes.size() >= 3 && static_cast<uint8_t>(bytes[0]) == 0xFF && static_cast<uint8_t>(bytes[1]) == 0xD8)
        return true;
    return false;
}

#ifndef G64_SHELL_NO_HTTP
template <typename Async, typename T>
std::optional<T> await_with_timeout(Async operation, std::string& transport_error) {
    HANDLE complete = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!complete) {
        transport_error = "Could not initialize RetroAchievements network wait.";
        return std::nullopt;
    }
    operation.Completed([complete](auto const&, auto) { SetEvent(complete); });
    const DWORD wait = WaitForSingleObject(complete, kHttpTimeoutMs);
    CloseHandle(complete);
    if (wait != WAIT_OBJECT_0) {
        operation.Cancel();
        transport_error = "Network request to RetroAchievements timed out.";
        return std::nullopt;
    }
    return operation.get();
}

std::optional<std::string> http_post_form(winrt::Windows::Web::Http::HttpClient& client, const std::string& url,
                                          const std::string& body, std::string& transport_error) {
    try {
        const winrt::Windows::Foundation::Uri uri{winrt::hstring(widen(url).c_str())};
        const winrt::Windows::Web::Http::HttpStringContent content{
            winrt::hstring(widen(body).c_str()), winrt::Windows::Storage::Streams::UnicodeEncoding::Utf8,
            L"application/x-www-form-urlencoded"};
        auto response_op = client.PostAsync(uri, content);
        auto response_result = await_with_timeout<decltype(response_op), winrt::Windows::Web::Http::HttpResponseMessage>(
            response_op, transport_error);
        if (!response_result) return std::nullopt;
        auto response = std::move(*response_result);
        auto buffer_op = response.Content().ReadAsBufferAsync();
        auto buffer_result = await_with_timeout<decltype(buffer_op), winrt::Windows::Storage::Streams::IBuffer>(
            buffer_op, transport_error);
        if (!buffer_result) return std::nullopt;
        const auto buffer = std::move(*buffer_result);
        const uint32_t len = buffer.Length();
        if (len == 0 || len > kMaxHttpBytes) {
            transport_error = "HTTP " + std::to_string(static_cast<int>(response.StatusCode()));
            return std::nullopt;
        }
        const auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(buffer);
        std::string out(len, '\0');
        reader.ReadBytes(
            winrt::array_view<uint8_t>(reinterpret_cast<uint8_t*>(out.data()), reinterpret_cast<uint8_t*>(out.data() + len)));
        if (out.front() != '{' && !response.IsSuccessStatusCode()) {
            transport_error = "HTTP " + std::to_string(static_cast<int>(response.StatusCode()));
            return std::nullopt;
        }
        return out;
    } catch (...) {
        transport_error = "Network request to RetroAchievements failed.";
        return std::nullopt;
    }
}

std::optional<std::string> http_get_binary(winrt::Windows::Web::Http::HttpClient& client, const std::string& url) {
    try {
        std::string transport_error;
        const winrt::Windows::Foundation::Uri uri{winrt::hstring(widen(url).c_str())};
        auto response_op = client.GetAsync(uri);
        auto response_result = await_with_timeout<decltype(response_op), winrt::Windows::Web::Http::HttpResponseMessage>(
            response_op, transport_error);
        if (!response_result) return std::nullopt;
        auto response = std::move(*response_result);
        if (!response.IsSuccessStatusCode()) return std::nullopt;
        auto buffer_op = response.Content().ReadAsBufferAsync();
        auto buffer_result = await_with_timeout<decltype(buffer_op), winrt::Windows::Storage::Streams::IBuffer>(
            buffer_op, transport_error);
        if (!buffer_result) return std::nullopt;
        const auto buffer = std::move(*buffer_result);
        const uint32_t len = buffer.Length();
        if (len == 0 || len > kMaxHttpBytes) return std::nullopt;
        const auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(buffer);
        std::string out(len, '\0');
        reader.ReadBytes(
            winrt::array_view<uint8_t>(reinterpret_cast<uint8_t*>(out.data()), reinterpret_cast<uint8_t*>(out.data() + len)));
        return out;
    } catch (...) {
        return std::nullopt;
    }
}
#endif

}  // namespace

std::string md5_hex(const uint8_t* data, size_t size) {
    Md5Ctx ctx;
    if (data && size > 0) ctx.update(data, size);
    return ctx.finish_hex();
}

std::string hash_n64_rom_bytes(const uint8_t* data, size_t size) {
    if (!data || size < 4) return {};
    const uint8_t b0 = data[0];
    const bool is_z64 = (b0 == 0x80 || b0 == 0xE8 || b0 == 0x22);
    const bool is_v64 = (b0 == 0x37);
    const bool is_n64 = (b0 == 0x40);
    if (!is_z64 && !is_v64 && !is_n64) return {};

    const size_t total = std::min(size, kMaxRaRomBytes);
    if (is_z64) return md5_hex(data, total);

    Md5Ctx ctx;
    std::array<uint8_t, 65536> chunk{};
    size_t offset = 0;
    while (offset < total) {
        const size_t n = std::min(chunk.size(), total - offset);
        std::memcpy(chunk.data(), data + offset, n);
        if (is_v64) byteswap16_inplace(chunk.data(), n);
        else byteswap32_inplace(chunk.data(), n);
        ctx.update(chunk.data(), n);
        offset += n;
    }
    return ctx.finish_hex();
}

bool load_ra_settings_file(const std::filesystem::path& config_file, RASettings& out) {
    out = RASettings{};
    std::ifstream file(config_file, std::ios::binary);
    if (!file) return false;
    std::ostringstream ss;
    ss << file.rdbuf();
    const std::string json = ss.str();
    size_t p = 0;
    return for_each_json_field(json, p, [&](const std::string& key, size_t& cur) {
        if (key == "username") return parse_json_str(json, cur, out.username);
        if (key == "token") return parse_json_str(json, cur, out.token);
        if (key == "enabled") return parse_json_bool(json, cur, out.enabled);
        if (key == "hardcore") return parse_json_bool(json, cur, out.hardcore);
        if (key == "challenge") return parse_json_bool(json, cur, out.challenge);
        if (key == "leaderboard") return parse_json_bool(json, cur, out.leaderboard);
        if (key == "rich_presence") return parse_json_bool(json, cur, out.rich_presence);
        return skip_json_value(json, cur);
    });
}

bool save_ra_settings_file(const std::filesystem::path& config_file, const RASettings& s) {
    std::error_code ec;
    if (config_file.has_parent_path()) std::filesystem::create_directories(config_file.parent_path(), ec);
    const std::wstring tmp = config_file.wstring() + L".tmp";
    std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file << "{\n"
         << "  \"username\": \"" << json_escape(s.username) << "\",\n"
         << "  \"token\": \"" << json_escape(s.token) << "\",\n"
         << "  \"enabled\": " << (s.enabled ? "true" : "false") << ",\n"
         << "  \"hardcore\": " << (s.hardcore ? "true" : "false") << ",\n"
         << "  \"challenge\": " << (s.challenge ? "true" : "false") << ",\n"
         << "  \"leaderboard\": " << (s.leaderboard ? "true" : "false") << ",\n"
         << "  \"rich_presence\": " << (s.rich_presence ? "true" : "false") << "\n"
         << "}\n";
    file.close();
    return MoveFileExW(tmp.c_str(), config_file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

bool parse_ra_login_response(const std::string& json, std::string& user_out, std::string& token_out,
                             uint32_t& score_out, uint32_t& softcore_out, uint32_t& messages_out,
                             std::string& avatar_url_out, std::string& error_out) {
    bool success = false;
    user_out.clear();
    token_out.clear();
    score_out = 0;
    softcore_out = 0;
    messages_out = 0;
    avatar_url_out.clear();
    error_out.clear();

    size_t p = 0;
    if (!for_each_json_field(json, p, [&](const std::string& key, size_t& cur) {
            if (key == "Success") return parse_json_bool(json, cur, success);
            if (key == "Error") return parse_json_str(json, cur, error_out);
            if (key == "User") return parse_json_str(json, cur, user_out);
            if (key == "Token") return parse_json_str(json, cur, token_out);
            if (key == "Score") return parse_json_u32(json, cur, score_out);
            if (key == "SoftcoreScore") return parse_json_u32(json, cur, softcore_out);
            if (key == "Messages") return parse_json_u32(json, cur, messages_out);
            if (key == "AvatarUrl") return parse_json_str(json, cur, avatar_url_out);
            return skip_json_value(json, cur);
        })) {
        error_out = "Invalid login JSON from RetroAchievements.";
        return false;
    }
    if (!success || user_out.empty() || token_out.empty()) {
        if (error_out.empty()) error_out = "Sign-in rejected by RetroAchievements.";
        return false;
    }
    if (avatar_url_out.empty()) {
        avatar_url_out = std::string(kRaMediaHost) + "/UserPic/" + user_out + ".png";
    }
    return true;
}

bool parse_ra_gameid_response(const std::string& json, uint32_t& game_id_out, std::string& error_out) {
    bool success = false;
    game_id_out = 0;
    error_out.clear();
    size_t p = 0;
    if (!for_each_json_field(json, p, [&](const std::string& key, size_t& cur) {
            if (key == "Success") return parse_json_bool(json, cur, success);
            if (key == "Error") return parse_json_str(json, cur, error_out);
            if (key == "GameID") return parse_json_u32(json, cur, game_id_out);
            return skip_json_value(json, cur);
        })) {
        error_out = "Invalid GameID response from RetroAchievements.";
        return false;
    }
    if (!success) {
        if (error_out.empty()) error_out = "RetroAchievements GameID query failed.";
        return false;
    }
    return true;
}

bool parse_ra_patch_response(const std::string& json, RAGameData& out, std::string& error_out) {
    bool success = false;
    error_out.clear();
    out.achievements.clear();
    out.title.clear();
    out.badge_name.clear();
    out.badge_url.clear();

    auto parse_achievement = [&](size_t& cur) -> bool {
        RAAchievement ach;
        uint32_t flags = 0;
        std::string type_str;
        if (!for_each_json_field(json, cur, [&](const std::string& key, size_t& pos) {
                if (key == "ID") return parse_json_u32(json, pos, ach.id);
                if (key == "Title") return parse_json_str(json, pos, ach.title);
                if (key == "Description") return parse_json_str(json, pos, ach.description);
                if (key == "Flags") return parse_json_u32(json, pos, flags);
                if (key == "Points") return parse_json_u32(json, pos, ach.points);
                if (key == "Author") return parse_json_str(json, pos, ach.author);
                if (key == "BadgeName") return parse_json_str(json, pos, ach.badge_name);
                if (key == "BadgeURL") return parse_json_str(json, pos, ach.badge_url);
                if (key == "BadgeLockedURL") return parse_json_str(json, pos, ach.badge_locked_url);
                if (key == "Type") return parse_json_str(json, pos, type_str);
                if (key == "Rarity") return parse_json_float(json, pos, ach.rarity);
                if (key == "RarityHardcore") return parse_json_float(json, pos, ach.rarity_hardcore);
                return skip_json_value(json, pos);
            })) {
            return false;
        }
        // Flags == 3 is RC_ACHIEVEMENT_CATEGORY_CORE (official set).
        if (flags != 3 || ach.id == 0 || ach.title.empty()) return true;
        if (type_str == "progression") ach.type = RAAchievementType::Progression;
        else if (type_str == "missable") ach.type = RAAchievementType::Missable;
        else if (type_str == "win_condition") ach.type = RAAchievementType::Win;
        strip_missable_tag(ach.title, ach.type);
        if (ach.badge_url.empty() && !ach.badge_name.empty()) {
            ach.badge_url = std::string(kRaMediaHost) + "/Badge/" + ach.badge_name + ".png";
        }
        if (ach.badge_locked_url.empty() && !ach.badge_name.empty()) {
            ach.badge_locked_url = std::string(kRaMediaHost) + "/Badge/" + ach.badge_name + "_lock.png";
        }
        out.achievements.push_back(std::move(ach));
        return true;
    };

    bool has_patch = false;
    size_t p = 0;
    if (!for_each_json_field(json, p, [&](const std::string& key, size_t& cur) {
            if (key == "Success") return parse_json_bool(json, cur, success);
            if (key == "Error") return parse_json_str(json, cur, error_out);
            if (key == "PatchData") {
                has_patch = true;
                std::string raw_icon;
                return for_each_json_field(json, cur, [&](const std::string& pkey, size_t& ppos) {
                    if (pkey == "ID") return parse_json_u32(json, ppos, out.game_id);
                    if (pkey == "Title") return parse_json_str(json, ppos, out.title);
                    if (pkey == "ImageIcon") {
                        if (!parse_json_str(json, ppos, raw_icon)) return false;
                        out.badge_name = extract_stem_filename(raw_icon);
                        return true;
                    }
                    if (pkey == "ImageIconURL") return parse_json_str(json, ppos, out.badge_url);
                    if (pkey == "Achievements") {
                        skip_ws(json, ppos);
                        if (ppos >= json.size() || json[ppos] != '[') return skip_json_value(json, ppos);
                        ++ppos;
                        while (ppos < json.size()) {
                            skip_ws(json, ppos);
                            if (ppos < json.size() && json[ppos] == ']') { ++ppos; return true; }
                            if (ppos < json.size() && json[ppos] == ',') { ++ppos; continue; }
                            if (!parse_achievement(ppos)) return false;
                        }
                        return false;
                    }
                    return skip_json_value(json, ppos);
                });
            }
            return skip_json_value(json, cur);
        })) {
        error_out = "Invalid PatchData JSON from RetroAchievements.";
        return false;
    }
    if (!success || !has_patch) {
        if (error_out.empty()) error_out = "RetroAchievements game data request failed.";
        return false;
    }
    if (out.badge_url.empty() && !out.badge_name.empty()) {
        out.badge_url = std::string(kRaMediaHost) + "/Images/" + out.badge_name + ".png";
    }
    return true;
}

bool parse_ra_unlocks_response(const std::string& json, std::set<uint32_t>& ids_out, std::string& error_out) {
    bool success = false;
    ids_out.clear();
    error_out.clear();
    size_t p = 0;
    if (!for_each_json_field(json, p, [&](const std::string& key, size_t& cur) {
            if (key == "Success") return parse_json_bool(json, cur, success);
            if (key == "Error") return parse_json_str(json, cur, error_out);
            if (key == "UserUnlocks") {
                skip_ws(json, cur);
                if (cur >= json.size() || json[cur] != '[') return skip_json_value(json, cur);
                ++cur;
                while (cur < json.size()) {
                    skip_ws(json, cur);
                    if (cur < json.size() && json[cur] == ']') { ++cur; return true; }
                    if (cur < json.size() && json[cur] == ',') { ++cur; continue; }
                    uint32_t id = 0;
                    if (!parse_json_u32(json, cur, id)) return false;
                    if (id != 0) ids_out.insert(id);
                }
                return false;
            }
            return skip_json_value(json, cur);
        })) {
        error_out = "Invalid UserUnlocks JSON from RetroAchievements.";
        return false;
    }
    if (!success) {
        if (error_out.empty()) error_out = "RetroAchievements unlocks query failed.";
        return false;
    }
    return true;
}

// ---- RetroAchievementsStore --------------------------------------------------------------------

RetroAchievementsStore::RetroAchievementsStore(std::filesystem::path local_root, std::string user_agent,
                                               bool enable_network)
    : local_root_(std::move(local_root)),
      config_file_(local_root_ / L"config" / L"retroachievements.json"),
      cache_dir_(local_root_ / L"ra-cache"),
      badges_dir_(cache_dir_ / L"badges"),
      cache_file_(cache_dir_ / L"ra-cache.json"),
      user_agent_(std::move(user_agent)),
      enable_network_(enable_network) {
    std::error_code ec;
    std::filesystem::create_directories(badges_dir_, ec);
    load_ra_settings_file(config_file_, settings_);
    load_cache_from_disk();

    if (!settings_.username.empty() && !settings_.token.empty()) {
        profile_.username = settings_.username;
        if (profile_.display_name.empty()) profile_.display_name = settings_.username;
        if (profile_.avatar_url.empty()) {
            profile_.avatar_url = std::string(kRaMediaHost) + "/UserPic/" + settings_.username + ".png";
        }
        profile_.logged_in = true;
        profile_.status_message = settings_.enabled ? ("Signed in as " + profile_.display_name)
                                                    : ("Signed in as " + profile_.display_name + " (paused)");
        if (enable_network_ && settings_.enabled) {
            profile_.logging_in = true;
            pending_auth_ = AuthJob{settings_.username, {}, settings_.token};
        }
    } else {
        profile_.logged_in = false;
        profile_.status_message = "Not signed in";
    }

    if (enable_network_) {
        api_workers_.emplace_back([this] { api_worker_loop(); });
        for (int i = 0; i < 2; ++i) {
            badge_workers_.emplace_back([this, i] { badge_worker_loop(i); });
        }
    }
}

RetroAchievementsStore::~RetroAchievementsStore() {
    stop_ = true;
    api_cv_.notify_all();
    badge_cv_.notify_all();
    for (auto& w : api_workers_) {
        if (w.joinable()) w.join();
    }
    for (auto& w : badge_workers_) {
        if (w.joinable()) w.join();
    }
}

RASettings RetroAchievementsStore::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

RAUserProfile RetroAchievementsStore::profile() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return profile_;
}

void RetroAchievementsStore::set_toggles(bool enabled, bool hardcore, bool challenge, bool leaderboard) {
    bool trigger_token_verify = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool was_enabled = settings_.enabled;
        settings_.enabled = enabled;
        settings_.hardcore = hardcore;
        settings_.challenge = challenge;
        settings_.leaderboard = leaderboard;
        save_ra_settings_file(config_file_, settings_);
        if (!settings_.token.empty()) {
            profile_.logged_in = true;
            profile_.status_message = enabled ? ("Signed in as " + profile_.display_name)
                                              : ("Signed in as " + profile_.display_name + " (paused)");
            if (!was_enabled && enabled && enable_network_) {
                pending_auth_ = AuthJob{settings_.username, {}, settings_.token};
                trigger_token_verify = true;
            }
        }
    }
    if (trigger_token_verify) api_cv_.notify_one();
    ++generation_;
}

void RetroAchievementsStore::login_with_password(const std::string& username, const std::string& password) {
    if (username.empty() || password.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        profile_.status_message = "Enter both username and password.";
        ++generation_;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        settings_.username = username;
        settings_.enabled = true;
        save_ra_settings_file(config_file_, settings_);
        profile_.username = username;
        profile_.logging_in = true;
        profile_.status_message = "Signing in to RetroAchievements...";
        pending_auth_ = AuthJob{username, password, {}};
    }
    api_cv_.notify_one();
    ++generation_;
}

void RetroAchievementsStore::clear_unlock_cache_locked() {
    refreshed_paths_this_session_.clear();
    for (auto& [path, g] : games_by_path_) {
        for (auto& a : g.achievements) {
            a.unlocked_casual = false;
            a.unlocked_hardcore = false;
        }
    }
}

void RetroAchievementsStore::logout() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        settings_.token.clear();
        settings_.enabled = false;
        save_ra_settings_file(config_file_, settings_);
        pending_auth_.reset();
        profile_ = RAUserProfile{};
        profile_.status_message = "Signed out.";
        clear_unlock_cache_locked();
        save_cache_to_disk_locked();
    }
    ++generation_;
}

RAGameData RetroAchievementsStore::get_game(const Game& game) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = games_by_path_.find(game.path);
    if (it != games_by_path_.end()) return it->second;
    return RAGameData{};
}

bool RetroAchievementsStore::is_busy_for(const Game& game) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_paths_.count(game.path) != 0 || queued_paths_.count(game.path) != 0;
}

size_t RetroAchievementsStore::pending_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return (auth_active_ || pending_auth_.has_value() ? 1u : 0u) + active_paths_.size() + game_queue_.size();
}

void RetroAchievementsStore::request_game(const Game& game, bool force) {
    if (!enable_network_ || game.path.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool signed_in = settings_.enabled && !settings_.username.empty() && !settings_.token.empty();
        if (!force) {
            auto it = games_by_path_.find(game.path);
            if (it != games_by_path_.end()) {
                if (it->second.status == RAGameData::Status::NoSet) return;
                if (it->second.status == RAGameData::Status::Ready) {
                    if (!signed_in || refreshed_paths_this_session_.count(game.path) != 0) return;
                }
                if (it->second.status == RAGameData::Status::Error &&
                    refreshed_paths_this_session_.count(game.path) != 0) {
                    return;
                }
            } else if (!signed_in) {
                // Avoid hashing ROMs automatically until the user enables & signs into RetroAchievements.
                return;
            }
        }
        if (active_paths_.count(game.path)) return;
        if (queued_paths_.count(game.path)) {
            auto qit = std::find_if(game_queue_.begin(), game_queue_.end(),
                                    [&](const GameJob& j) { return j.game.path == game.path; });
            if (qit != game_queue_.end()) {
                GameJob bumped = std::move(*qit);
                bumped.force = bumped.force || force;
                game_queue_.erase(qit);
                game_queue_.push_back(std::move(bumped));
            }
            return;
        }
        auto& st = games_by_path_[game.path];
        if (st.status == RAGameData::Status::Unknown) st.status = RAGameData::Status::Checking;
        queued_paths_.insert(game.path);
        game_queue_.push_back({game, force});
    }
    api_cv_.notify_one();
}

std::filesystem::path RetroAchievementsStore::resolve_or_queue_badge(const std::string& badge_key,
                                                                     const std::string& url) {
    if (badge_key.empty()) return {};
    const std::filesystem::path file = badges_dir_ / (widen(sanitize_filename(badge_key)) + L".png");
    std::error_code ec;
    if (std::filesystem::is_regular_file(file, ec)) return file;
    if (!enable_network_ || url.empty()) return {};

    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (failed_badges_.count(badge_key) || active_badges_.count(badge_key)) return {};
        if (queued_badges_.count(badge_key)) {
            auto it = std::find_if(badge_queue_.begin(), badge_queue_.end(),
                                   [&](const BadgeJob& j) { return j.key == badge_key; });
            if (it != badge_queue_.end()) {
                BadgeJob bumped = std::move(*it);
                badge_queue_.erase(it);
                badge_queue_.push_back(std::move(bumped));
            }
            return {};
        }
        queued_badges_.insert(badge_key);
        badge_queue_.push_back({badge_key, url});
        notify = true;
    }
    if (notify) badge_cv_.notify_one();
    return {};
}

void RetroAchievementsStore::seed_preview_data(const RAUserProfile& user, const Game& game, const RAGameData& data) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        profile_ = user;
        settings_.username = user.username;
        settings_.token = user.logged_in ? "preview-token" : "";
        settings_.enabled = user.logged_in;
        games_by_path_[game.path] = data;
        refreshed_paths_this_session_.insert(game.path);
    }
    ++generation_;
}

std::vector<std::string> RetroAchievementsStore::take_updated_badge_keys() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    out.swap(updated_badge_keys_);
    return out;
}

void RetroAchievementsStore::load_cache_from_disk() {
    std::ifstream file(cache_file_, std::ios::binary);
    if (!file) return;
    std::ostringstream ss;
    ss << file.rdbuf();
    const std::string json = ss.str();

    size_t p = 0;
    for_each_json_field(json, p, [&](const std::string& key, size_t& cur) {
        if (key == "display_name") return parse_json_str(json, cur, profile_.display_name);
        if (key == "avatar_url") return parse_json_str(json, cur, profile_.avatar_url);
        if (key == "score") return parse_json_u32(json, cur, profile_.score);
        if (key == "score_softcore") return parse_json_u32(json, cur, profile_.score_softcore);
        if (key == "hashes") {
            skip_ws(json, cur);
            if (cur >= json.size() || json[cur] != '[') return skip_json_value(json, cur);
            ++cur;
            while (cur < json.size()) {
                skip_ws(json, cur);
                if (cur < json.size() && json[cur] == ']') { ++cur; return true; }
                if (cur < json.size() && json[cur] == ',') { ++cur; continue; }
                std::string rpath, md5;
                uint64_t fsize = 0;
                if (!for_each_json_field(json, cur, [&](const std::string& hkey, size_t& hpos) {
                        if (hkey == "path") return parse_json_str(json, hpos, rpath);
                        if (hkey == "size") return parse_json_u64(json, hpos, fsize);
                        if (hkey == "md5") return parse_json_str(json, hpos, md5);
                        return skip_json_value(json, hpos);
                    }))
                    return false;
                if (!rpath.empty() && md5.size() == 32) rom_hashes_[rpath] = {fsize, md5};
            }
            return false;
        }
        if (key == "games") {
            skip_ws(json, cur);
            if (cur >= json.size() || json[cur] != '[') return skip_json_value(json, cur);
            ++cur;
            while (cur < json.size()) {
                skip_ws(json, cur);
                if (cur < json.size() && json[cur] == ']') { ++cur; return true; }
                if (cur < json.size() && json[cur] == ',') { ++cur; continue; }
                std::string gpath;
                RAGameData gdata;
                uint32_t st = 0;
                if (!for_each_json_field(json, cur, [&](const std::string& gkey, size_t& gpos) {
                        if (gkey == "path") return parse_json_str(json, gpos, gpath);
                        if (gkey == "status") return parse_json_u32(json, gpos, st);
                        if (gkey == "md5") return parse_json_str(json, gpos, gdata.rom_md5);
                        if (gkey == "game_id") return parse_json_u32(json, gpos, gdata.game_id);
                        if (gkey == "title") return parse_json_str(json, gpos, gdata.title);
                        if (gkey == "badge_name") return parse_json_str(json, gpos, gdata.badge_name);
                        if (gkey == "badge_url") return parse_json_str(json, gpos, gdata.badge_url);
                        if (gkey == "achievements") {
                            skip_ws(json, gpos);
                            if (gpos >= json.size() || json[gpos] != '[') return skip_json_value(json, gpos);
                            ++gpos;
                            while (gpos < json.size()) {
                                skip_ws(json, gpos);
                                if (gpos < json.size() && json[gpos] == ']') { ++gpos; return true; }
                                if (gpos < json.size() && json[gpos] == ',') { ++gpos; continue; }
                                RAAchievement a;
                                uint32_t tp = 0;
                                if (!for_each_json_field(json, gpos, [&](const std::string& akey, size_t& apos) {
                                        if (akey == "id") return parse_json_u32(json, apos, a.id);
                                        if (akey == "pts") return parse_json_u32(json, apos, a.points);
                                        if (akey == "title") return parse_json_str(json, apos, a.title);
                                        if (akey == "desc") return parse_json_str(json, apos, a.description);
                                        if (akey == "author") return parse_json_str(json, apos, a.author);
                                        if (akey == "badge") return parse_json_str(json, apos, a.badge_name);
                                        if (akey == "url") return parse_json_str(json, apos, a.badge_url);
                                        if (akey == "lurl") return parse_json_str(json, apos, a.badge_locked_url);
                                        if (akey == "type") return parse_json_u32(json, apos, tp);
                                        if (akey == "rarity") return parse_json_float(json, apos, a.rarity);
                                        if (akey == "rarity_hc") return parse_json_float(json, apos, a.rarity_hardcore);
                                        if (akey == "uc") return parse_json_bool(json, apos, a.unlocked_casual);
                                        if (akey == "uh") return parse_json_bool(json, apos, a.unlocked_hardcore);
                                        return skip_json_value(json, apos);
                                    }))
                                    return false;
                                a.type = static_cast<RAAchievementType>(std::min<uint32_t>(tp, 3));
                                if (a.id != 0) gdata.achievements.push_back(std::move(a));
                            }
                            return false;
                        }
                        return skip_json_value(json, gpos);
                    }))
                    return false;
                if (st == static_cast<uint32_t>(RAGameData::Status::NoSet) ||
                    st == static_cast<uint32_t>(RAGameData::Status::Ready)) {
                    gdata.status = static_cast<RAGameData::Status>(st);
                    if (!gpath.empty()) games_by_path_[gpath] = std::move(gdata);
                }
            }
            return false;
        }
        return skip_json_value(json, cur);
    });
}

void RetroAchievementsStore::save_cache_to_disk_locked() const {
    std::error_code ec;
    std::filesystem::create_directories(cache_dir_, ec);
    const std::wstring tmp = cache_file_.wstring() + L".tmp";
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return;

    f << "{\n"
      << "  \"display_name\": \"" << json_escape(profile_.display_name) << "\",\n"
      << "  \"avatar_url\": \"" << json_escape(profile_.avatar_url) << "\",\n"
      << "  \"score\": " << profile_.score << ",\n"
      << "  \"score_softcore\": " << profile_.score_softcore << ",\n"
      << "  \"hashes\": [\n";
    bool first = true;
    for (const auto& [path, h] : rom_hashes_) {
        if (!first) f << ",\n";
        first = false;
        f << "    {\"path\":\"" << json_escape(path) << "\",\"size\":" << h.file_size << ",\"md5\":\""
          << json_escape(h.md5) << "\"}";
    }
    f << "\n  ],\n  \"games\": [\n";
    first = true;
    for (const auto& [path, g] : games_by_path_) {
        if (g.status != RAGameData::Status::Ready && g.status != RAGameData::Status::NoSet) continue;
        if (!first) f << ",\n";
        first = false;
        f << "    {\"path\":\"" << json_escape(path) << "\",\"status\":" << static_cast<int>(g.status)
          << ",\"md5\":\"" << json_escape(g.rom_md5) << "\",\"game_id\":" << g.game_id << ",\"title\":\""
          << json_escape(g.title) << "\",\"badge_name\":\"" << json_escape(g.badge_name) << "\",\"badge_url\":\""
          << json_escape(g.badge_url) << "\",\"achievements\":[";
        for (size_t i = 0; i < g.achievements.size(); ++i) {
            const auto& a = g.achievements[i];
            if (i > 0) f << ",";
            f << "{\"id\":" << a.id << ",\"pts\":" << a.points << ",\"title\":\"" << json_escape(a.title)
              << "\",\"desc\":\"" << json_escape(a.description) << "\",\"author\":\"" << json_escape(a.author)
              << "\",\"badge\":\"" << json_escape(a.badge_name) << "\",\"url\":\"" << json_escape(a.badge_url)
              << "\",\"lurl\":\"" << json_escape(a.badge_locked_url) << "\",\"type\":" << static_cast<int>(a.type)
              << ",\"rarity\":" << a.rarity << ",\"rarity_hc\":" << a.rarity_hardcore
              << ",\"uc\":" << (a.unlocked_casual ? "true" : "false")
              << ",\"uh\":" << (a.unlocked_hardcore ? "true" : "false") << "}";
        }
        f << "]}";
    }
    f << "\n  ]\n}\n";
    f.close();
    MoveFileExW(tmp.c_str(), cache_file_.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string RetroAchievementsStore::compute_or_get_rom_md5(const Game& game, void* temp_slot) {
    const std::wstring wpath = widen(game.path);
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    uint64_t fsize = 0;
    if (GetFileAttributesExFromAppW(wpath.c_str(), GetFileExInfoStandard, &attr)) {
        fsize = (static_cast<uint64_t>(attr.nFileSizeHigh) << 32) | attr.nFileSizeLow;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = rom_hashes_.find(game.path);
        if (it != rom_hashes_.end() && (fsize == 0 || it->second.file_size == fsize) && it->second.md5.size() == 32) {
            return it->second.md5;
        }
    }

    std::string computed;
    if (is_archive_ext_w(wpath)) {
#ifndef G64_RA_NO_RUST_ABI
        const int slot = temp_slot ? *static_cast<int*>(temp_slot) : 0;
        const auto dot = wpath.find_last_of(L'.');
        const std::wstring ext = (dot == std::wstring::npos) ? L".zip" : wpath.substr(dot);
        const std::filesystem::path tmp = cache_dir_ / (L"tmp-ra-" + std::to_wstring(slot) + ext);
        SetFileAttributesW(tmp.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (CopyFileFromAppW(wpath.c_str(), tmp.c_str(), FALSE)) {
            SetFileAttributesW(tmp.c_str(), FILE_ATTRIBUTE_NORMAL);
            const std::string tmp_utf8 = narrow(tmp.wstring());
            auto cb = [](const uint8_t* data, size_t len, void* ud) {
                *static_cast<std::string*>(ud) = hash_n64_rom_bytes(data, len);
            };
            gopher64_uwp_with_rom_bytes(tmp_utf8.c_str(), cb, &computed);
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
        }
#else
        (void)temp_slot;
#endif
    } else {
        HANDLE h = CreateFile2FromAppW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz{};
            if (GetFileSizeEx(h, &sz) && sz.QuadPart >= 4) {
                fsize = static_cast<uint64_t>(sz.QuadPart);
                const size_t total = static_cast<size_t>(std::min<uint64_t>(fsize, kMaxRaRomBytes));
                std::vector<uint8_t> chunk(65536);
                DWORD got = 0;
                if (ReadFile(h, chunk.data(), static_cast<DWORD>(std::min<size_t>(chunk.size(), total)), &got, nullptr) &&
                    got >= 4) {
                    const uint8_t b0 = chunk[0];
                    const bool is_z64 = (b0 == 0x80 || b0 == 0xE8 || b0 == 0x22);
                    const bool is_v64 = (b0 == 0x37);
                    const bool is_n64 = (b0 == 0x40);
                    if (is_z64 || is_v64 || is_n64) {
                        Md5Ctx ctx;
                        size_t processed = 0;
                        while (got > 0 && processed < total) {
                            const size_t use = std::min<size_t>(got, total - processed);
                            if (is_v64) byteswap16_inplace(chunk.data(), use);
                            else if (is_n64) byteswap32_inplace(chunk.data(), use);
                            ctx.update(chunk.data(), use);
                            processed += use;
                            if (processed >= total) break;
                            const DWORD want = static_cast<DWORD>(std::min<size_t>(chunk.size(), total - processed));
                            got = 0;
                            if (!ReadFile(h, chunk.data(), want, &got, nullptr)) break;
                        }
                        if (processed == total) computed = ctx.finish_hex();
                    }
                }
            }
            CloseHandle(h);
        }
    }

    if (computed.size() == 32) {
        std::lock_guard<std::mutex> lock(mutex_);
        rom_hashes_[game.path] = {fsize, computed};
        save_cache_to_disk_locked();
    }
    return computed;
}

void RetroAchievementsStore::api_worker_loop() {
#ifndef G64_SHELL_NO_HTTP
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }
    winrt::Windows::Web::Http::HttpClient client;
    client.DefaultRequestHeaders().UserAgent().TryParseAdd(winrt::hstring(widen(user_agent_).c_str()));
    void* client_ptr = &client;
#else
    void* client_ptr = nullptr;
#endif
    while (!stop_.load()) {
        std::optional<AuthJob> auth;
        std::optional<GameJob> game_job;
        std::string gpath;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            api_cv_.wait(lock, [this] { return stop_.load() || pending_auth_.has_value() || !game_queue_.empty(); });
            if (stop_.load()) break;
            if (pending_auth_.has_value()) {
                auth = std::move(pending_auth_);
                pending_auth_.reset();
                auth_active_ = true;
            } else if (!game_queue_.empty()) {
                game_job = std::move(game_queue_.back());
                game_queue_.pop_back();
                gpath = game_job->game.path;
                queued_paths_.erase(gpath);
                active_paths_.insert(gpath);
            }
        }
        if (auth.has_value()) {
            run_auth_job(*auth, client_ptr);
            std::lock_guard<std::mutex> lock(mutex_);
            auth_active_ = false;
        } else if (game_job.has_value()) {
            run_game_job(*game_job, client_ptr, 0);
            std::lock_guard<std::mutex> lock(mutex_);
            active_paths_.erase(gpath);
        }
    }
}

void RetroAchievementsStore::badge_worker_loop(int) {
#ifndef G64_SHELL_NO_HTTP
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }
    winrt::Windows::Web::Http::HttpClient client;
    client.DefaultRequestHeaders().UserAgent().TryParseAdd(winrt::hstring(widen(user_agent_).c_str()));
    void* client_ptr = &client;
#else
    void* client_ptr = nullptr;
#endif
    while (!stop_.load()) {
        BadgeJob job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            badge_cv_.wait(lock, [this] { return stop_.load() || !badge_queue_.empty(); });
            if (stop_.load()) break;
            job = std::move(badge_queue_.back());
            badge_queue_.pop_back();
            queued_badges_.erase(job.key);
            active_badges_.insert(job.key);
        }
        run_badge_job(job, client_ptr);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_badges_.erase(job.key);
        }
    }
}

void RetroAchievementsStore::run_auth_job(const AuthJob& job, void* http_client) {
#ifdef G64_SHELL_NO_HTTP
    (void)job;
    (void)http_client;
#else
    auto& client = *static_cast<winrt::Windows::Web::Http::HttpClient*>(http_client);
    std::string body = "r=login2&u=" + url_encode(job.username);
    if (!job.password.empty()) body += "&p=" + url_encode(job.password);
    else body += "&t=" + url_encode(job.token);

    std::string net_err;
    const auto resp = http_post_form(client, kRaEndpoint, body, net_err);
    if (!resp.has_value()) {
        std::lock_guard<std::mutex> lock(mutex_);
        profile_.logging_in = false;
        if (!job.password.empty()) profile_.logged_in = false;
        profile_.status_message = net_err;
        ++generation_;
        return;
    }

    std::string user, token, avatar_url, api_err;
    uint32_t score = 0, softcore = 0, msgs = 0;
    if (!parse_ra_login_response(*resp, user, token, score, softcore, msgs, avatar_url, api_err)) {
        std::lock_guard<std::mutex> lock(mutex_);
        profile_.logging_in = false;
        profile_.logged_in = false;
        settings_.token.clear();
        settings_.enabled = false;
        clear_unlock_cache_locked();
        save_ra_settings_file(config_file_, settings_);
        save_cache_to_disk_locked();
        profile_.status_message = api_err;
        ++generation_;
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        settings_.username = user;
        settings_.token = token;
        save_ra_settings_file(config_file_, settings_);

        profile_.logging_in = false;
        profile_.logged_in = true;
        profile_.username = user;
        profile_.display_name = user;
        profile_.score = score;
        profile_.score_softcore = softcore;
        profile_.unread_messages = msgs;
        profile_.avatar_url = avatar_url;
        profile_.status_message = settings_.enabled ? ("Signed in as " + user) : ("Signed in as " + user + " (paused)");
        refreshed_paths_this_session_.clear();
        save_cache_to_disk_locked();
    }
    resolve_or_queue_badge("user_" + user, avatar_url);
    ++generation_;
#endif
}

void RetroAchievementsStore::run_game_job(const GameJob& job, void* http_client, int worker_slot) {
#ifdef G64_SHELL_NO_HTTP
    (void)job;
    (void)http_client;
    (void)worker_slot;
#else
    auto& client = *static_cast<winrt::Windows::Web::Http::HttpClient*>(http_client);
    const std::string md5 = compute_or_get_rom_md5(job.game, &worker_slot);
    if (md5.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& g = games_by_path_[job.game.path];
        g.status = RAGameData::Status::Error;
        g.error = "Could not compute N64 MD5 hash for this ROM.";
        refreshed_paths_this_session_.insert(job.game.path);
        ++generation_;
        return;
    }

    RAGameData existing;
    RASettings creds;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        creds = settings_;
        auto it = games_by_path_.find(job.game.path);
        if (it != games_by_path_.end()) existing = it->second;
    }

    uint32_t game_id = (!job.force && existing.rom_md5 == md5) ? existing.game_id : 0;
    if (game_id == 0 && (job.force || existing.status != RAGameData::Status::NoSet || existing.rom_md5 != md5)) {
        std::string net_err, api_err;
        const std::string body = "r=gameid&m=" + url_encode(md5);
        const auto resp = http_post_form(client, kRaEndpoint, body, net_err);
        if (!resp.has_value() || !parse_ra_gameid_response(*resp, game_id, api_err)) {
            std::lock_guard<std::mutex> lock(mutex_);
            auto& g = games_by_path_[job.game.path];
            g.rom_md5 = md5;
            g.status = RAGameData::Status::Error;
            g.error = !api_err.empty() ? api_err : net_err;
            refreshed_paths_this_session_.insert(job.game.path);
            ++generation_;
            return;
        }
    }

    if (game_id == 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        RAGameData& g = games_by_path_[job.game.path];
        g = RAGameData{};
        g.status = RAGameData::Status::NoSet;
        g.rom_md5 = md5;
        refreshed_paths_this_session_.insert(job.game.path);
        save_cache_to_disk_locked();
        ++generation_;
        return;
    }

    if (creds.username.empty() || creds.token.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& g = games_by_path_[job.game.path];
        g.rom_md5 = md5;
        g.game_id = game_id;
        if (g.status == RAGameData::Status::Checking) g.status = RAGameData::Status::Unknown;
        ++generation_;
        return;
    }

    RAGameData updated = existing;
    updated.rom_md5 = md5;
    updated.game_id = game_id;

    // Fetch full achievement definitions if missing or forced; otherwise reuse cached definitions and only refresh unlocks.
    if (job.force || updated.achievements.empty() || updated.status != RAGameData::Status::Ready) {
        std::string net_err, api_err;
        const std::string body = "r=patch&u=" + url_encode(creds.username) + "&t=" + url_encode(creds.token) +
                                 "&g=" + std::to_string(game_id);
        const auto resp = http_post_form(client, kRaEndpoint, body, net_err);
        if (!resp.has_value() || !parse_ra_patch_response(*resp, updated, api_err)) {
            std::lock_guard<std::mutex> lock(mutex_);
            auto& g = games_by_path_[job.game.path];
            g.rom_md5 = md5;
            g.game_id = game_id;
            g.status = RAGameData::Status::Error;
            g.error = !api_err.empty() ? api_err : net_err;
            refreshed_paths_this_session_.insert(job.game.path);
            ++generation_;
            return;
        }
        updated.rom_md5 = md5;
    }

    // Query both casual/softcore (h=0) and hardcore (h=1) unlocks for this user & game.
    std::set<uint32_t> casual_ids, hardcore_ids;
    for (int h = 0; h <= 1; ++h) {
        std::string net_err, api_err;
        const std::string body = "r=unlocks&u=" + url_encode(creds.username) + "&t=" + url_encode(creds.token) +
                                 "&g=" + std::to_string(game_id) + "&h=" + std::to_string(h);
        const auto resp = http_post_form(client, kRaEndpoint, body, net_err);
        if (!resp || !parse_ra_unlocks_response(*resp, h == 0 ? casual_ids : hardcore_ids, api_err)) {
            std::lock_guard<std::mutex> lock(mutex_);
            auto& g = games_by_path_[job.game.path];
            g.status = RAGameData::Status::Error;
            g.error = !api_err.empty() ? api_err : net_err;
            refreshed_paths_this_session_.insert(job.game.path);
            ++generation_;
            return;
        }
    }
    for (auto& ach : updated.achievements) {
        ach.unlocked_hardcore = hardcore_ids.count(ach.id) != 0;
        ach.unlocked_casual = ach.unlocked_hardcore || (casual_ids.count(ach.id) != 0);
    }
    updated.status = RAGameData::Status::Ready;
    updated.error.clear();

    const std::string game_badge_url = updated.badge_url;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        games_by_path_[job.game.path] = std::move(updated);
        refreshed_paths_this_session_.insert(job.game.path);
        save_cache_to_disk_locked();
    }
    if (!game_badge_url.empty()) {
        resolve_or_queue_badge("game_" + std::to_string(game_id), game_badge_url);
    }
    ++generation_;
#endif
}

void RetroAchievementsStore::run_badge_job(const BadgeJob& job, void* http_client) {
#ifdef G64_SHELL_NO_HTTP
    (void)job;
    (void)http_client;
#else
    auto& client = *static_cast<winrt::Windows::Web::Http::HttpClient*>(http_client);
    const auto bytes = http_get_binary(client, job.url);
    if (!bytes.has_value() || !is_png_or_jpg(*bytes)) {
        std::lock_guard<std::mutex> lock(mutex_);
        failed_badges_.insert(job.key);
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(badges_dir_, ec);
    const std::filesystem::path dest = badges_dir_ / (widen(sanitize_filename(job.key)) + L".png");
    const std::wstring tmp = dest.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
    }
    if (MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            updated_badge_keys_.push_back(job.key);
        }
        ++generation_;
    } else {
        std::filesystem::remove(tmp, ec);
    }
#endif
}

}  // namespace g64shell
