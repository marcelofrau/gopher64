// Port-owned (P5 shell). See metadata.h.
#include "metadata.h"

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
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <optional>
#include <sstream>

namespace g64shell {
namespace {

constexpr size_t kMaxDownloadBytes = 16u * 1024u * 1024u;

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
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

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

// Reads a JSON string starting at `pos` (pointing at the opening '"'), advancing `pos` past '"'.
bool read_json_string(const std::string& src, size_t& pos, std::string& out) {
    out.clear();
    if (pos >= src.size() || src[pos] != '"') return false;
    ++pos;
    while (pos < src.size()) {
        const char c = src[pos++];
        if (c == '"') return true;
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (pos >= src.size()) return false;
        const char esc = src[pos++];
        switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            if (pos + 4 > src.size()) return false;
            uint32_t cp = 0;
            for (int i = 0; i < 4; ++i) {
                const int v = hex_val(src[pos + i]);
                if (v < 0) return false;
                cp = (cp << 4) | static_cast<uint32_t>(v);
            }
            pos += 4;
            // Handle UTF-16 surrogate pair if present.
            if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= src.size() && src[pos] == '\\' && src[pos + 1] == 'u') {
                uint32_t low = 0;
                bool ok = true;
                for (int i = 0; i < 4; ++i) {
                    const int v = hex_val(src[pos + 2 + i]);
                    if (v < 0) { ok = false; break; }
                    low = (low << 4) | static_cast<uint32_t>(v);
                }
                if (ok && low >= 0xDC00 && low <= 0xDFFF) {
                    pos += 6;
                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                }
            }
            append_utf8(out, cp);
            break;
        }
        default: out.push_back(esc); break;
        }
    }
    return false;
}

void skip_ws(const std::string& src, size_t& pos) {
    while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\n' || src[pos] == '\r')) ++pos;
}

// Finds `"field": "value"` starting from `start` inside `src`.
bool find_json_string_field(const std::string& src, const std::string& field, size_t start, std::string& out,
                            size_t* end_pos = nullptr) {
    const std::string needle = "\"" + field + "\"";
    size_t pos = start;
    while ((pos = src.find(needle, pos)) != std::string::npos) {
        size_t cur = pos + needle.size();
        skip_ws(src, cur);
        if (cur < src.size() && src[cur] == ':') {
            ++cur;
            skip_ws(src, cur);
            if (cur < src.size() && src[cur] == '"' && read_json_string(src, cur, out)) {
                if (end_pos) *end_pos = cur;
                return true;
            }
        }
        pos += needle.size();
    }
    return false;
}

bool find_json_int_field(const std::string& src, const std::string& field, size_t start, int& out) {
    const std::string needle = "\"" + field + "\"";
    size_t pos = start;
    while ((pos = src.find(needle, pos)) != std::string::npos) {
        size_t cur = pos + needle.size();
        skip_ws(src, cur);
        if (cur < src.size() && src[cur] == ':') {
            ++cur;
            skip_ws(src, cur);
            if (cur < src.size() && (std::isdigit(static_cast<unsigned char>(src[cur])) || src[cur] == '-')) {
                char* end = nullptr;
                const long v = std::strtol(src.c_str() + cur, &end, 10);
                if (end != src.c_str() + cur) {
                    out = static_cast<int>(v);
                    return true;
                }
            }
        }
        pos += needle.size();
    }
    return false;
}

bool find_json_bool_field(const std::string& src, const std::string& field, size_t start, bool& out) {
    const std::string needle = "\"" + field + "\"";
    size_t pos = start;
    while ((pos = src.find(needle, pos)) != std::string::npos) {
        size_t cur = pos + needle.size();
        skip_ws(src, cur);
        if (cur < src.size() && src[cur] == ':') {
            ++cur;
            skip_ws(src, cur);
            if (src.compare(cur, 4, "true") == 0) { out = true; return true; }
            if (src.compare(cur, 5, "false") == 0) { out = false; return true; }
        }
        pos += needle.size();
    }
    return false;
}

const char* sniff_image_ext(const std::string& bytes) {
    if (bytes.size() >= 8 && static_cast<uint8_t>(bytes[0]) == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' &&
        bytes[3] == 'G') {
        return ".png";
    }
    if (bytes.size() >= 3 && static_cast<uint8_t>(bytes[0]) == 0xFF && static_cast<uint8_t>(bytes[1]) == 0xD8 &&
        static_cast<uint8_t>(bytes[2]) == 0xFF) {
        return ".jpg";
    }
    if (bytes.size() >= 2 && bytes[0] == 'B' && bytes[1] == 'M') {
        return ".bmp";
    }
    return nullptr;
}

std::string to_lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

#ifndef G64_SHELL_NO_HTTP
struct HttpResult {
    std::optional<std::string> body;
    int status_code = 0;
    bool transient_error = false;
};

HttpResult http_get_result(winrt::Windows::Web::Http::HttpClient& client, const std::string& url) {
    HttpResult res;
    try {
        const std::wstring wide_url = widen(url);
        const winrt::Windows::Foundation::Uri uri{winrt::hstring(wide_url.c_str())};
        auto response = client.GetAsync(uri).get();
        res.status_code = static_cast<int>(response.StatusCode());
        if (res.status_code == 429 || res.status_code == 503 || res.status_code == 502 || res.status_code == 504) {
            res.transient_error = true;
            return res;
        }
        if (!response.IsSuccessStatusCode()) return res;
        auto buffer = response.Content().ReadAsBufferAsync().get();
        const uint32_t len = buffer.Length();
        if (len == 0 || len > kMaxDownloadBytes) return res;
        const auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(buffer);
        std::string bytes(len, '\0');
        reader.ReadBytes(winrt::array_view<uint8_t>(reinterpret_cast<uint8_t*>(bytes.data()),
                                                    reinterpret_cast<uint8_t*>(bytes.data() + len)));
        res.body = std::move(bytes);
        return res;
    } catch (...) {
        res.transient_error = true;
        return res;
    }
}

std::optional<std::string> http_get_bytes(winrt::Windows::Web::Http::HttpClient& client, const std::string& url) {
    return http_get_result(client, url).body;
}
#endif

// Strips HTML comments (`<!-- ... -->`) and `<ref ...>...</ref>` / `<ref .../>` tags so score & infobox
// parsers never read commented-out numbers, dates, or citation URLs.
std::string strip_wiki_noise(const std::string& src) {
    std::string out;
    out.reserve(src.size());
    size_t i = 0;
    while (i < src.size()) {
        if (i + 4 <= src.size() && src.compare(i, 4, "<!--") == 0) {
            const size_t end = src.find("-->", i + 4);
            i = (end == std::string::npos) ? src.size() : end + 3;
            continue;
        }
        if (src[i] == '<' && i + 4 <= src.size() &&
            std::tolower(static_cast<unsigned char>(src[i + 1])) == 'r' &&
            std::tolower(static_cast<unsigned char>(src[i + 2])) == 'e' &&
            std::tolower(static_cast<unsigned char>(src[i + 3])) == 'f' &&
            (i + 4 == src.size() || src[i + 4] == '>' || src[i + 4] == ' ' || src[i + 4] == '/' ||
             src[i + 4] == '\t')) {
            const size_t gt = src.find('>', i + 4);
            if (gt == std::string::npos) break;
            if (gt > i + 4 && src[gt - 1] == '/') {
                i = gt + 1;
                continue;
            }
            // Find matching </ref> (case-insensitive).
            size_t j = gt + 1;
            bool closed = false;
            while (j + 6 <= src.size()) {
                if (src[j] == '<' && src[j + 1] == '/' &&
                    std::tolower(static_cast<unsigned char>(src[j + 2])) == 'r' &&
                    std::tolower(static_cast<unsigned char>(src[j + 3])) == 'e' &&
                    std::tolower(static_cast<unsigned char>(src[j + 4])) == 'f' && src[j + 5] == '>') {
                    i = j + 6;
                    closed = true;
                    break;
                }
                ++j;
            }
            if (!closed) i = gt + 1;
            continue;
        }
        out.push_back(src[i++]);
    }
    return out;
}

std::string trim_ascii(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

// Extracts the first clean human-readable item from a Wikipedia Infobox value (handling [[Link|Label]],
// {{ubl|A|B}}, {{plainlist|\n* A\n* B}}, <br/>, footnotes, and parentheses).
std::string clean_infobox_first_value(const std::string& raw) {
    std::string s = strip_wiki_noise(raw);
    // Replace {{ubl|...}} / {{unbulleted list|...}} / {{plainlist|...}} / {{hlist|...}} / {{vgrelease|...}}
    // by unwrapping the first meaningful element, and stripping other templates like {{efn|...}} or {{small|...}}.
    std::string unwrapped;
    unwrapped.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (i + 1 < s.size() && s[i] == '{' && s[i + 1] == '{') {
            int depth = 1;
            size_t j = i + 2;
            while (j + 1 < s.size() && depth > 0) {
                if (s[j] == '{' && s[j + 1] == '{') { ++depth; j += 2; }
                else if (s[j] == '}' && s[j + 1] == '}') { --depth; j += 2; }
                else ++j;
            }
            const std::string inner = s.substr(i + 2, (j >= i + 4 ? j - i - 4 : 0));
            const size_t bar = inner.find('|');
            const std::string tpl = to_lower_ascii(trim_ascii(bar == std::string::npos ? inner : inner.substr(0, bar)));
            if (bar != std::string::npos &&
                (tpl == "ubl" || tpl == "unbulleted list" || tpl == "plainlist" || tpl == "flatlist" ||
                 tpl == "hlist" || tpl == "collapsible list")) {
                // Keep inner list items separated by newlines.
                std::string body = inner.substr(bar + 1);
                for (char& c : body) {
                    if (c == '|') c = '\n';
                }
                unwrapped += body;
            }
            i = j;
            continue;
        }
        unwrapped.push_back(s[i++]);
    }

    // Resolve [[Target|Label]] -> Label and [[Target]] -> Target.
    std::string linked;
    linked.reserve(unwrapped.size());
    i = 0;
    while (i < unwrapped.size()) {
        if (i + 1 < unwrapped.size() && unwrapped[i] == '[' && unwrapped[i + 1] == '[') {
            const size_t close = unwrapped.find("]]", i + 2);
            if (close == std::string::npos) {
                i += 2;
                continue;
            }
            const std::string body = unwrapped.substr(i + 2, close - (i + 2));
            const size_t pipe = body.find('|');
            linked += (pipe == std::string::npos) ? body : body.substr(pipe + 1);
            i = close + 2;
            continue;
        }
        linked.push_back(unwrapped[i++]);
    }

    // Replace <br>, <br/>, <br />, and bullets with newlines so we can take the first clean item.
    std::string flat;
    flat.reserve(linked.size());
    i = 0;
    while (i < linked.size()) {
        if (linked[i] == '<') {
            const size_t gt = linked.find('>', i + 1);
            if (gt != std::string::npos) {
                flat.push_back('\n');
                i = gt + 1;
                continue;
            }
        }
        if (linked[i] == '\'') {
            ++i;
            continue;
        }
        flat.push_back(linked[i++]);
    }

    // Take the first non-empty line/segment (splitting on newline, comma, or semicolon).
    size_t pos = 0;
    while (pos < flat.size()) {
        size_t end = flat.find_first_of("\n\r,;", pos);
        if (end == std::string::npos) end = flat.size();
        std::string item = flat.substr(pos, end - pos);
        pos = (end < flat.size()) ? end + 1 : flat.size();
        // Trim leading bullets, whitespace, and parameter prefixes like "title=".
        size_t start = 0;
        while (start < item.size() &&
               (item[start] == '*' || item[start] == '-' || std::isspace(static_cast<unsigned char>(item[start])))) {
            ++start;
        }
        item = trim_ascii(item.substr(start));
        if (item.empty()) continue;
        // Skip template key=val fragments (e.g. "class=nowrap", "title=...").
        if (item.find('=') != std::string::npos) continue;
        // Strip trailing parenthetical disambiguation like "(N64)" or "(arcade)" if it leaves a name.
        if (const size_t par = item.find(" ("); par > 1) {
            item = trim_ascii(item.substr(0, par));
        }
        if (item.size() < 2) continue;
        // Collapse internal whitespace.
        std::string clean;
        bool prev_sp = false;
        for (char c : item) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                if (!prev_sp) clean.push_back(' ');
                prev_sp = true;
            } else {
                clean.push_back(c);
                prev_sp = false;
            }
        }
        clean = trim_ascii(clean);
        if (clean.empty()) continue;
        // Capitalize first letter if lowercase.
        if (std::islower(static_cast<unsigned char>(clean[0]))) {
            clean[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(clean[0])));
        }
        if (clean.size() > 30) clean = clean.substr(0, 27) + "...";
        return clean;
    }
    return {};
}

bool is_metadata_complete(const GameMetadata& m) {
    return !m.description.empty() && m.players > 0 && m.rating > 0 && !m.release_year.empty();
}

}  // namespace

std::string metadata_key(const Game& game) {
    if (!game.cart_id.empty()) return game.cart_id;
    return game.title;
}

std::string sanitize_filename(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (const char ch : name) {
        if (ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '/' || ch == '\\' || ch == '|' || ch == '?' ||
            ch == '*') {
            out.push_back('_');
        } else {
            out.push_back(ch);
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out.empty() ? std::string("cover") : out;
}

std::string clean_game_title(const std::string& raw) {
    std::string stripped;
    stripped.reserve(raw.size());
    int paren = 0;
    int bracket = 0;
    for (const char ch : raw) {
        if (ch == '(') ++paren;
        else if (ch == ')' && paren > 0) --paren;
        else if (ch == '[') ++bracket;
        else if (ch == ']' && bracket > 0) --bracket;
        else if (paren == 0 && bracket == 0) stripped.push_back(ch == '_' ? ' ' : ch);
    }

    // Collapse whitespace and trim.
    std::string out;
    bool prev_space = true;
    for (const char ch : stripped) {
        const bool is_space = std::isspace(static_cast<unsigned char>(ch)) != 0;
        if (is_space) {
            if (!prev_space) out.push_back(' ');
            prev_space = true;
        } else {
            out.push_back(ch);
            prev_space = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();

    // If all letters are uppercase (e.g. N64 internal header "SUPER MARIO 64"), convert to Title Case.
    bool has_alpha = false;
    bool has_lower = false;
    for (const char ch : out) {
        if (std::isalpha(static_cast<unsigned char>(ch))) {
            has_alpha = true;
            if (std::islower(static_cast<unsigned char>(ch))) has_lower = true;
        }
    }
    if (has_alpha && !has_lower) {
        bool word_start = true;
        for (char& ch : out) {
            if (std::isalpha(static_cast<unsigned char>(ch))) {
                ch = static_cast<char>(word_start ? std::toupper(static_cast<unsigned char>(ch))
                                                  : std::tolower(static_cast<unsigned char>(ch)));
                word_start = false;
            } else {
                word_start = (ch == ' ' || ch == '-' || ch == ':' || ch == '/');
            }
        }
    }
    return out;
}

std::string libretro_sanitize(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (const char ch : name) {
        if (ch == '&' || ch == '*' || ch == '/' || ch == ':' || ch == '`' || ch == '<' || ch == '>' || ch == '?' ||
            ch == '\\' || ch == '|' || ch == '"') {
            out.push_back('_');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string url_encode(const std::string& text) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 3 / 2);
    for (const unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::vector<std::string> build_libretro_candidates(const Game& game) {
    std::vector<std::string> result;
    auto push_unique = [&](const std::string& candidate) {
        if (candidate.empty()) return;
        const std::string s = libretro_sanitize(candidate);
        if (std::find(result.begin(), result.end(), s) == result.end()) result.push_back(s);
    };

    // 1. Exact ROM stem if it already looks like a No-Intro name (e.g. "Super Mario 64 (USA)").
    if (game.title.find('(') != std::string::npos) {
        // Strip GoodTools "[!]" tags if present, keeping "(USA)" etc.
        std::string no_brackets;
        int br = 0;
        for (char c : game.title) {
            if (c == '[') ++br;
            else if (c == ']' && br > 0) --br;
            else if (br == 0) no_brackets.push_back(c);
        }
        while (!no_brackets.empty() && no_brackets.back() == ' ') no_brackets.pop_back();
        push_unique(no_brackets);
    }

    auto add_title_variants = [&](const std::string& base, bool include_japan_last) {
        if (base.empty()) return;
        std::vector<std::string> names = {base};
        // No-Intro / Libretro replaces ":" subtitles with " - " (e.g. "Mission: Impossible" -> "Mission - Impossible").
        if (const size_t colon = base.find(": "); colon != std::string::npos) {
            std::string dashed = base;
            dashed.replace(colon, 2, " - ");
            names.push_back(dashed);
        } else if (const size_t colon2 = base.find(':'); colon2 != std::string::npos) {
            std::string dashed = base;
            dashed.replace(colon2, 1, " - ");
            names.push_back(dashed);
        }
        // Also handle "Mission Impossible" (missing dash) -> "Mission - Impossible" for common two-word subtitle patterns.
        if (base.find(" - ") == std::string::npos && base.find(':') == std::string::npos) {
            const size_t sp = base.find(' ');
            if (sp != std::string::npos && base.find(' ', sp + 1) == std::string::npos) {
                names.push_back(base.substr(0, sp) + " - " + base.substr(sp + 1));
            }
        }
        // Split CamelCase words (e.g. "StarFox 64" -> "Star Fox 64", "WaveRace" -> "Wave Race").
        {
            std::string split;
            split.reserve(base.size() + 4);
            for (size_t i = 0; i < base.size(); ++i) {
                if (i > 0 && std::islower(static_cast<unsigned char>(base[i - 1])) &&
                    std::isupper(static_cast<unsigned char>(base[i]))) {
                    split.push_back(' ');
                }
                split.push_back(base[i]);
            }
            if (split != base) names.push_back(split);
        }
        // Hyphenate "Multi " -> "Multi-" (e.g. "MRC - Multi Racing Championship" -> "MRC - Multi-Racing Championship").
        if (const size_t mp = base.find("Multi "); mp != std::string::npos) {
            std::string hyph = base;
            hyph.replace(mp, 6, "Multi-");
            names.push_back(hyph);
        }
        // Known GoodN64 / internal-header aliases whose No-Intro boxart uses a different canonical title.
        {
            const std::string low = to_lower_ascii(base);
            if (low == "mrc" || low == "multi racing championship" || low == "multi-racing championship" ||
                low == "mrc - multi racing championship") {
                names.push_back("MRC - Multi-Racing Championship");
            } else if (low == "starfox64" || low == "starfox 64") {
                names.push_back("Star Fox 64");
            }
        }

        // Preferred region suffixes: USA & multi-language USA/Europe BEFORE Japan so US/EU ROMs never fall back to Japan boxart.
        static const char* const kUsaTags[] = {"(USA)", "(USA) (En,Fr)", "(USA) (En,Es)", "(USA) (En,Fr,Es)",
                                               "(USA) (En,Ja)", "(USA, Europe)"};
        static const char* const kEuTags[] = {"(Europe)", "(Europe) (En,Fr,De)", "(Europe) (En,Fr,De,Es)",
                                              "(Europe) (En,Fr,De,Es,It)", "(Europe) (En,De)", "(Europe) (En,Fr,Es)"};
        const bool is_jp = (_stricmp(game.region.c_str(), "Japan") == 0);
        const bool is_eu = (_stricmp(game.region.c_str(), "Europe") == 0);

        for (const std::string& n : names) {
            if (is_jp) {
                push_unique(n + " (Japan)");
                for (const char* tag : kUsaTags) push_unique(n + " " + tag);
                for (const char* tag : kEuTags) push_unique(n + " " + tag);
            } else if (is_eu) {
                for (const char* tag : kEuTags) push_unique(n + " " + tag);
                for (const char* tag : kUsaTags) push_unique(n + " " + tag);
                if (include_japan_last) push_unique(n + " (Japan)");
            } else {
                for (const char* tag : kUsaTags) push_unique(n + " " + tag);
                for (const char* tag : kEuTags) push_unique(n + " " + tag);
                if (include_japan_last) push_unique(n + " (Japan)");
            }
        }
    };

    const std::string clean = clean_game_title(game.title);
    add_title_variants(clean, /*include_japan_last=*/true);

    const std::string internal = clean_game_title(game.internal_name);
    if (!internal.empty() && _stricmp(internal.c_str(), clean.c_str()) != 0) {
        add_title_variants(internal, /*include_japan_last=*/false);
    }

    return result;
}

int guess_players_from_text(const std::string& text) {
    if (text.empty()) return 0;
    const std::string low = to_lower_ascii(text);
    if (low.find("four players") != std::string::npos || low.find("four-player") != std::string::npos ||
        low.find("4 players") != std::string::npos || low.find("4-player") != std::string::npos ||
        low.find("up to four") != std::string::npos || low.find("up to 4") != std::string::npos ||
        low.find("four-way") != std::string::npos || low.find("4-way") != std::string::npos ||
        low.find("four human") != std::string::npos || low.find("four controllers") != std::string::npos ||
        low.find("1-4 players") != std::string::npos || low.find("1–4 players") != std::string::npos) {
        return 4;
    }
    if (low.find("three players") != std::string::npos || low.find("three-player") != std::string::npos ||
        low.find("3 players") != std::string::npos || low.find("3-player") != std::string::npos ||
        low.find("up to three") != std::string::npos || low.find("up to 3") != std::string::npos) {
        return 3;
    }
    if (low.find("two players") != std::string::npos || low.find("two-player") != std::string::npos ||
        low.find("2 players") != std::string::npos || low.find("2-player") != std::string::npos ||
        low.find("up to two") != std::string::npos || low.find("up to 2") != std::string::npos ||
        low.find("multiplayer") != std::string::npos || low.find("multi-player") != std::string::npos) {
        return 2;
    }
    if (low.find("single-player") != std::string::npos || low.find("single player") != std::string::npos) {
        return 1;
    }
    return 0;
}

bool is_n64_game_article(const std::string& extract, const std::string& wikitext) {
    if (extract.empty() && wikitext.empty()) return false;
    const std::string low_e = to_lower_ascii(extract);
    const std::string low_w = to_lower_ascii(wikitext);

    // Reject disambiguation pages and franchise/series overviews.
    if (low_e.find("may refer to:") != std::string::npos || low_e.find("can refer to:") != std::string::npos ||
        low_e.find("refers to:") != std::string::npos) {
        return false;
    }
    if (!low_w.empty()) {
        if (low_w.find("{{disambiguation") != std::string::npos || low_w.find("{{disambig") != std::string::npos ||
            low_w.find("{{dmbox") != std::string::npos || low_w.find("{{hndis") != std::string::npos ||
            low_w.find("{{infobox video game series") != std::string::npos ||
            low_w.find("{{infobox media franchise") != std::string::npos) {
            return false;
        }
    }

    const bool mentions_n64 = (low_e.find("nintendo 64") != std::string::npos || low_e.find("n64") != std::string::npos ||
                               low_w.find("nintendo 64") != std::string::npos || low_w.find("[[n64]]") != std::string::npos);
    if (!mentions_n64) return false;

    if (!low_w.empty()) {
        // Require a real single-game infobox (not a series infobox or list article).
        const size_t ib = low_w.find("{{infobox video game");
        if (ib == std::string::npos) return false;
        const size_t after = ib + 20;
        if (after < low_w.size() && std::isalpha(static_cast<unsigned char>(low_w[after]))) return false;
    }
    return true;
}

std::string extract_infobox_field(const std::string& wikitext, const std::string& field_name) {
    if (wikitext.empty() || field_name.empty()) return {};
    const std::string low_w = to_lower_ascii(wikitext);
    const std::string target = to_lower_ascii(field_name);

    // Find {{Infobox video game ...}} (excluding series).
    size_t ib = std::string::npos;
    size_t search = 0;
    while ((search = low_w.find("{{infobox video game", search)) != std::string::npos) {
        const size_t after = search + 20;
        if (after >= low_w.size() || !std::isalpha(static_cast<unsigned char>(low_w[after]))) {
            // Confirm it's not "infobox video game series"
            size_t ws = after;
            while (ws < low_w.size() && (low_w[ws] == ' ' || low_w[ws] == '\t')) ++ws;
            if (low_w.compare(ws, 6, "series") != 0) {
                ib = search;
                break;
            }
        }
        search = after;
    }

    const size_t scan_start = (ib != std::string::npos) ? (ib + 2) : 0;
    const size_t scan_end = wikitext.size();

    int brace_depth = (ib != std::string::npos) ? 1 : 0;
    int bracket_depth = 0;
    size_t i = scan_start;
    while (i < scan_end) {
        if (i + 1 < scan_end && wikitext[i] == '{' && wikitext[i + 1] == '{') {
            ++brace_depth;
            i += 2;
            continue;
        }
        if (i + 1 < scan_end && wikitext[i] == '}' && wikitext[i + 1] == '}') {
            --brace_depth;
            i += 2;
            if (ib != std::string::npos && brace_depth <= 0) break;
            continue;
        }
        if (i + 1 < scan_end && wikitext[i] == '[' && wikitext[i + 1] == '[') {
            ++bracket_depth;
            i += 2;
            continue;
        }
        if (i + 1 < scan_end && wikitext[i] == ']' && wikitext[i + 1] == ']') {
            if (bracket_depth > 0) --bracket_depth;
            i += 2;
            continue;
        }
        const bool at_field_level = (ib != std::string::npos) ? (brace_depth == 1 && bracket_depth == 0)
                                                              : (brace_depth == 0 && bracket_depth == 0);
        if (at_field_level && wikitext[i] == '|') {
            size_t j = i + 1;
            while (j < scan_end && (wikitext[j] == ' ' || wikitext[j] == '\t')) ++j;
            const size_t key_start = j;
            while (j < scan_end && wikitext[j] != '=' && wikitext[j] != '|' && wikitext[j] != '\n' &&
                   wikitext[j] != '{' && wikitext[j] != '}') {
                ++j;
            }
            if (j < scan_end && wikitext[j] == '=') {
                const std::string key = to_lower_ascii(trim_ascii(wikitext.substr(key_start, j - key_start)));
                if (key == target) {
                    const size_t val_start = j + 1;
                    size_t k = val_start;
                    int v_brace = 0;
                    int v_bracket = 0;
                    while (k < scan_end) {
                        if (k + 1 < scan_end && wikitext[k] == '{' && wikitext[k + 1] == '{') {
                            ++v_brace;
                            k += 2;
                            continue;
                        }
                        if (k + 1 < scan_end && wikitext[k] == '}' && wikitext[k + 1] == '}') {
                            if (v_brace == 0) break;
                            --v_brace;
                            k += 2;
                            continue;
                        }
                        if (k + 1 < scan_end && wikitext[k] == '[' && wikitext[k + 1] == '[') {
                            ++v_bracket;
                            k += 2;
                            continue;
                        }
                        if (k + 1 < scan_end && wikitext[k] == ']' && wikitext[k + 1] == ']') {
                            if (v_bracket > 0) --v_bracket;
                            k += 2;
                            continue;
                        }
                        if (v_brace == 0 && v_bracket == 0 && wikitext[k] == '|') break;
                        // When scanning snippet without {{Infobox}}, stop at newline unless continuing a template.
                        if (ib == std::string::npos && v_brace == 0 && v_bracket == 0 && wikitext[k] == '\n') break;
                        ++k;
                    }
                    return trim_ascii(wikitext.substr(val_start, k - val_start));
                }
            }
        }
        ++i;
    }
    return {};
}

std::string wikipedia_article_title(const std::string& raw_title) {
    std::string t = clean_game_title(raw_title);
    // Common N64 ROM naming aliases -> canonical Wikipedia titles (checked before CamelCase splitting
    // so intentional CamelCase names like "GoldenEye 007" are preserved verbatim).
    const std::string low_orig = to_lower_ascii(t);
    if (low_orig == "007 - goldeneye" || low_orig == "007 goldeneye" || low_orig == "goldeneye 007" ||
        low_orig == "goldeneye") {
        return "GoldenEye 007";
    }
    if (low_orig == "starfox 64" || low_orig == "starfox64") return "Star Fox 64";
    if (low_orig == "waverace 64" || low_orig == "waverace64") return "Wave Race 64";
    if (low_orig == "mariokart64" || low_orig == "mariokart 64") return "Mario Kart 64";
    if (low_orig == "1080 snowboarding" || low_orig == "1080 teneighty snowboarding" ||
        low_orig == "1080 ten eighty snowboarding") {
        return "1080° Snowboarding";
    }
    if (low_orig == "mrc" || low_orig == "mrc - multi racing championship" ||
        low_orig == "mrc - multi-racing championship") {
        return "Multi-Racing Championship";
    }
    if (low_orig == "super mario 64 - shindou edition") return "Super Mario 64";

    // Split CamelCase words (e.g., "StarFox" -> "Star Fox", "WaveRace" -> "Wave Race").
    {
        std::string split;
        split.reserve(t.size() + 4);
        for (size_t i = 0; i < t.size(); ++i) {
            if (i > 0 && std::islower(static_cast<unsigned char>(t[i - 1])) &&
                std::isupper(static_cast<unsigned char>(t[i]))) {
                split.push_back(' ');
            }
            split.push_back(t[i]);
        }
        t = std::move(split);
    }

    // Normalize No-Intro trailing articles: "Legend of Zelda, The - Ocarina of Time" -> "The Legend of Zelda: Ocarina of Time"
    const size_t dash = t.find(" - ");
    std::string head = dash == std::string::npos ? t : t.substr(0, dash);
    const std::string tail = dash == std::string::npos ? std::string() : t.substr(dash + 3);
    if (head.size() > 5 && head.compare(head.size() - 5, 5, ", The") == 0) {
        head = "The " + head.substr(0, head.size() - 5);
    } else if (head.size() > 3 && head.compare(head.size() - 3, 3, ", A") == 0) {
        head = "A " + head.substr(0, head.size() - 3);
    }
    if (!tail.empty()) return head + ": " + tail;
    return head;
}

int guess_players_from_wikitext(const std::string& wikitext, const std::string& extract) {
    if (!wikitext.empty()) {
        std::string modes = extract_infobox_field(wikitext, "modes");
        if (modes.empty()) modes = extract_infobox_field(wikitext, "mode");
        if (modes.empty()) modes = extract_infobox_field(wikitext, "players");
        if (!modes.empty()) {
            const std::string low_val = to_lower_ascii(strip_wiki_noise(modes));
            const bool has_multi = low_val.find("multiplayer") != std::string::npos ||
                                   low_val.find("multi-player") != std::string::npos ||
                                   low_val.find("co-op") != std::string::npos ||
                                   low_val.find("cooperative") != std::string::npos ||
                                   low_val.find("two-player") != std::string::npos ||
                                   low_val.find("four-player") != std::string::npos ||
                                   low_val.find("2 players") != std::string::npos ||
                                   low_val.find("4 players") != std::string::npos;
            const bool has_single = low_val.find("single-player") != std::string::npos ||
                                    low_val.find("single player") != std::string::npos;
            if (has_multi) {
                // Check explicit count in modes field, then extract, then Gameplay/Multiplayer section, then full wikitext.
                auto detect_multi_count = [](const std::string& s) -> int {
                    const std::string low = to_lower_ascii(s);
                    if (low.find("four players") != std::string::npos || low.find("four-player") != std::string::npos ||
                        low.find("4 players") != std::string::npos || low.find("4-player") != std::string::npos ||
                        low.find("up to four") != std::string::npos || low.find("up to 4") != std::string::npos ||
                        low.find("four-way") != std::string::npos || low.find("4-way") != std::string::npos ||
                        low.find("four human") != std::string::npos || low.find("four controllers") != std::string::npos ||
                        low.find("1-4 players") != std::string::npos || low.find("1–4 players") != std::string::npos) {
                        return 4;
                    }
                    if (low.find("three players") != std::string::npos || low.find("three-player") != std::string::npos ||
                        low.find("3 players") != std::string::npos || low.find("3-player") != std::string::npos ||
                        low.find("up to three") != std::string::npos || low.find("up to 3") != std::string::npos) {
                        return 3;
                    }
                    if (low.find("two players") != std::string::npos || low.find("two-player") != std::string::npos ||
                        low.find("2 players") != std::string::npos || low.find("2-player") != std::string::npos ||
                        low.find("up to two") != std::string::npos || low.find("up to 2") != std::string::npos) {
                        return 2;
                    }
                    return 0;
                };
                if (const int c = detect_multi_count(low_val); c >= 2) return c;
                if (const int c = detect_multi_count(extract); c >= 2) return c;
                const std::string clean_wt = strip_wiki_noise(wikitext);
                const std::string low_wt = to_lower_ascii(clean_wt);
                const size_t gp = low_wt.find("== gameplay");
                if (gp != std::string::npos) {
                    const size_t next_sec = low_wt.find("\n== ", gp + 12);
                    const std::string gp_slice =
                        clean_wt.substr(gp, next_sec == std::string::npos ? 8000 : std::min<size_t>(next_sec - gp, 8000));
                    if (const int c = detect_multi_count(gp_slice); c >= 2) return c;
                }
                if (const int c = detect_multi_count(clean_wt); c >= 2) return c;
                return 2;
            }
            if (has_single) return 1;
        }
    }
    return guess_players_from_text(extract);
}

int guess_rating_from_wikitext(const std::string& wikitext) {
    if (wikitext.empty()) return 0;
    // Priority order from {{Video game reviews}} template: prefer N64-specific keys for multi-platform articles,
    // then Metacritic, GameRankings, IGN, GameSpot (GSpot), EGM, Edge, Nintendo Power, Eurogamer, Famitsu.
    static const char* const kKeys[] = {
        "mc_n64",   "mc",    "gr_n64",    "gr",     "ign_n64", "ign",  "gspot_n64", "gspot", "gs_n64", "gs",
        "egm_n64",  "egm",   "edge_n64",  "edge",   "np_n64",  "np",   "npower_n64", "npower",
        "eurog_n64", "eurog", "fami_n64", "fami",
    };

    auto parse_score_out_of_10 = [](const std::string& raw_val) -> int {
        const std::string val = strip_wiki_noise(raw_val);
        for (size_t i = 0; i < val.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(val[i]))) continue;
            size_t j = i;
            bool dot = false;
            while (j < val.size() &&
                   (std::isdigit(static_cast<unsigned char>(val[j])) || (!dot && val[j] == '.'))) {
                if (val[j] == '.') dot = true;
                ++j;
            }
            const double num = std::strtod(val.substr(i, j - i).c_str(), nullptr);
            if (j < val.size() && val[j] == '%') {
                if (num >= 1.0 && num <= 100.0) return std::clamp(static_cast<int>(std::lround(num / 10.0)), 1, 10);
            } else if (j + 4 <= val.size() && val.compare(j, 4, "/100") == 0) {
                if (num >= 1.0 && num <= 100.0) return std::clamp(static_cast<int>(std::lround(num / 10.0)), 1, 10);
            } else if (j + 3 <= val.size() && val.compare(j, 3, "/40") == 0) {
                if (num >= 4.0 && num <= 40.0) return std::clamp(static_cast<int>(std::lround(num / 4.0)), 1, 10);
            } else if (j + 3 <= val.size() && val.compare(j, 3, "/30") == 0) {
                if (num >= 3.0 && num <= 30.0) return std::clamp(static_cast<int>(std::lround(num / 3.0)), 1, 10);
            } else if (j + 3 <= val.size() && val.compare(j, 3, "/10") == 0) {
                if (num >= 0.5 && num <= 10.0) return std::clamp(static_cast<int>(std::lround(num)), 1, 10);
            } else if (j + 2 <= val.size() && val.compare(j, 2, "/5") == 0 &&
                       (j + 2 == val.size() || !std::isdigit(static_cast<unsigned char>(val[j + 2])))) {
                if (num >= 0.5 && num <= 5.0) return std::clamp(static_cast<int>(std::lround(num * 2.0)), 1, 10);
            }
            i = j;
        }
        return 0;
    };

    for (const char* key : kKeys) {
        size_t pos = 0;
        while (pos < wikitext.size()) {
            const size_t nl = wikitext.find('\n', pos);
            const std::string line =
                wikitext.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = nl == std::string::npos ? wikitext.size() : nl + 1;
            const size_t pipe = line.find('|');
            if (pipe == std::string::npos) continue;
            const size_t eq = line.find('=', pipe);
            if (eq == std::string::npos) continue;
            const std::string k = to_lower_ascii(trim_ascii(line.substr(pipe + 1, eq - pipe - 1)));
            if (k != key) continue;
            const int rating = parse_score_out_of_10(line.substr(eq + 1));
            if (rating > 0) return rating;
        }
    }
    return 0;
}

std::string guess_year_from_wikitext(const std::string& wikitext, const std::string& extract) {
    auto find_n64_year = [](const std::string& s) -> std::string {
        int best = 9999;
        for (size_t i = 0; i + 4 <= s.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(s[i])) ||
                !std::isdigit(static_cast<unsigned char>(s[i + 1])) ||
                !std::isdigit(static_cast<unsigned char>(s[i + 2])) ||
                !std::isdigit(static_cast<unsigned char>(s[i + 3]))) {
                continue;
            }
            if (i > 0 && std::isdigit(static_cast<unsigned char>(s[i - 1]))) continue;
            if (i + 4 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 4]))) continue;
            const int y = (s[i] - '0') * 1000 + (s[i + 1] - '0') * 100 + (s[i + 2] - '0') * 10 + (s[i + 3] - '0');
            if (y >= 1995 && y <= 2003 && y < best) best = y;
        }
        return best <= 2003 ? std::to_string(best) : std::string();
    };
    if (!wikitext.empty()) {
        const std::string rel = strip_wiki_noise(extract_infobox_field(wikitext, "released"));
        if (const std::string y = find_n64_year(rel); !y.empty()) return y;
    }
    return find_n64_year(extract);
}

std::string guess_genre_from_wikitext(const std::string& wikitext) {
    if (wikitext.empty()) return {};
    return clean_infobox_first_value(extract_infobox_field(wikitext, "genre"));
}

std::string guess_developer_from_wikitext(const std::string& wikitext) {
    if (wikitext.empty()) return {};
    return clean_infobox_first_value(extract_infobox_field(wikitext, "developer"));
}

std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

bool parse_wikipedia_response(const std::string& json, std::string& article_title, std::string& extract,
                              std::string& thumbnail_url, std::string* wikitext) {
    article_title.clear();
    extract.clear();
    thumbnail_url.clear();
    if (wikitext) wikitext->clear();
    const size_t pages = json.find("\"pages\"");
    if (pages == std::string::npos) return false;
    if (json.find("\"missing\"", pages) != std::string::npos &&
        json.find("\"extract\"", pages) == std::string::npos) {
        return false;
    }

    find_json_string_field(json, "title", pages, article_title);
    if (const size_t paren = article_title.find(" ("); paren != std::string::npos) {
        article_title.erase(paren);
    }
    find_json_string_field(json, "extract", pages, extract);
    for (char& ch : extract) {
        if (ch == '\n' || ch == '\r') ch = ' ';
    }
    const size_t thumb = json.find("\"thumbnail\"", pages);
    if (thumb != std::string::npos) {
        find_json_string_field(json, "source", thumb, thumbnail_url);
    }
    if (wikitext) {
        const size_t revs = json.find("\"revisions\"", pages);
        if (revs != std::string::npos) {
            find_json_string_field(json, "*", revs, *wikitext);
        }
    }
    return !article_title.empty() || !extract.empty() || !thumbnail_url.empty();
}

bool parse_wikipedia_best_n64_page(const std::string& json, std::string& article_title, std::string& extract,
                                   std::string& thumbnail_url, std::string* wikitext) {
    article_title.clear();
    extract.clear();
    thumbnail_url.clear();
    if (wikitext) wikitext->clear();

    const size_t pages_key = json.find("\"pages\"");
    if (pages_key == std::string::npos) return false;
    const size_t pages_brace = json.find('{', pages_key + 7);
    if (pages_brace == std::string::npos) return false;

    // Iterate top-level key: { ... } page objects inside "pages": { "123": { ... }, "456": { ... } }.
    size_t pos = pages_brace + 1;
    std::string fb_title, fb_extract, fb_thumb, fb_wt;
    while (pos < json.size()) {
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] == '}') break;
        if (json[pos] == ',') { ++pos; continue; }
        std::string page_id_key;
        if (!read_json_string(json, pos, page_id_key)) break;
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] != ':') break;
        ++pos;
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] != '{') break;

        // Find matching closing '}' for this page object.
        const size_t obj_start = pos;
        int depth = 0;
        bool in_str = false;
        while (pos < json.size()) {
            const char c = json[pos++];
            if (in_str) {
                if (c == '\\' && pos < json.size()) ++pos;
                else if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '{') ++depth;
                else if (c == '}') {
                    --depth;
                    if (depth == 0) break;
                }
            }
        }
        const std::string page_obj = json.substr(obj_start, pos - obj_start);
        if (page_obj.find("\"missing\"") != std::string::npos && page_obj.find("\"extract\"") == std::string::npos) {
            continue;
        }
        std::string cand_title, cand_extract, cand_thumb, cand_wt;
        find_json_string_field(page_obj, "title", 0, cand_title);
        if (const size_t paren = cand_title.find(" ("); paren != std::string::npos) {
            cand_title.erase(paren);
        }
        find_json_string_field(page_obj, "extract", 0, cand_extract);
        for (char& ch : cand_extract) {
            if (ch == '\n' || ch == '\r') ch = ' ';
        }
        if (const size_t thumb = page_obj.find("\"thumbnail\""); thumb != std::string::npos) {
            find_json_string_field(page_obj, "source", thumb, cand_thumb);
        }
        if (const size_t revs = page_obj.find("\"revisions\""); revs != std::string::npos) {
            find_json_string_field(page_obj, "*", revs, cand_wt);
        }

        if (is_n64_game_article(cand_extract, cand_wt) && !cand_extract.empty()) {
            article_title = std::move(cand_title);
            extract = std::move(cand_extract);
            thumbnail_url = std::move(cand_thumb);
            if (wikitext) *wikitext = std::move(cand_wt);
            return true;
        }
        if (fb_extract.empty() && !cand_extract.empty()) {
            fb_title = std::move(cand_title);
            fb_extract = std::move(cand_extract);
            fb_thumb = std::move(cand_thumb);
            fb_wt = std::move(cand_wt);
        }
    }
    if (!fb_extract.empty() && is_n64_game_article(fb_extract, fb_wt)) {
        article_title = std::move(fb_title);
        extract = std::move(fb_extract);
        thumbnail_url = std::move(fb_thumb);
        if (wikitext) *wikitext = std::move(fb_wt);
        return true;
    }
    return false;
}

MetadataStore::MetadataStore(std::filesystem::path local_root, bool enable_network)
    : local_root_(std::move(local_root)),
      covers_dir_(local_root_ / L"covers"),
      store_file_(local_root_ / L"shell-metadata.json"),
      enable_network_(enable_network) {
    std::error_code ec;
    std::filesystem::create_directories(covers_dir_, ec);
    load_from_disk();
    if (enable_network_) {
        constexpr int kWorkerCount = 4;
        workers_.reserve(kWorkerCount);
        for (int i = 0; i < kWorkerCount; ++i) {
            workers_.emplace_back([this] { worker_loop(); });
        }
    }
}

MetadataStore::~MetadataStore() {
    stop_ = true;
    cv_.notify_all();
    for (std::thread& t : workers_) {
        if (t.joinable()) t.join();
    }
}

void MetadataStore::load_from_disk() {
    std::ifstream file(store_file_, std::ios::binary);
    if (!file) return;
    std::ostringstream ss;
    ss << file.rdbuf();
    const std::string content = ss.str();
    if (content.empty()) return;

    // Parse array of flat entry objects: {"key":...,"display_title":...,"description":...,"players":...,"rating":...,"custom_cover":...,"scraped":...,"user_edited":...}
    size_t pos = content.find('[');
    if (pos == std::string::npos) return;
    while ((pos = content.find('{', pos)) != std::string::npos) {
        // Find matching closing '}' outside strings.
        size_t end = pos + 1;
        bool in_str = false;
        while (end < content.size()) {
            const char c = content[end];
            if (in_str) {
                if (c == '\\') ++end;
                else if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '}') break;
            }
            ++end;
        }
        if (end >= content.size()) break;
        const std::string obj = content.substr(pos, end - pos + 1);
        GameMetadata meta;
        if (find_json_string_field(obj, "key", 0, meta.key) && !meta.key.empty()) {
            find_json_string_field(obj, "display_title", 0, meta.display_title);
            find_json_string_field(obj, "description", 0, meta.description);
            find_json_string_field(obj, "release_year", 0, meta.release_year);
            find_json_string_field(obj, "genre", 0, meta.genre);
            find_json_string_field(obj, "developer", 0, meta.developer);
            find_json_int_field(obj, "players", 0, meta.players);
            find_json_int_field(obj, "rating", 0, meta.rating);
            find_json_string_field(obj, "custom_cover", 0, meta.custom_cover);
            find_json_bool_field(obj, "scraped", 0, meta.scraped);
            find_json_bool_field(obj, "user_edited", 0, meta.user_edited);
            meta.players = std::clamp(meta.players, 0, 4);
            meta.rating = std::clamp(meta.rating, 0, 10);
            entries_[meta.key] = std::move(meta);
        }
        pos = end + 1;
    }
}

void MetadataStore::save_to_disk_locked() const {
    std::error_code ec;
    std::filesystem::create_directories(local_root_, ec);
    const auto tmp = store_file_.wstring() + L".tmp";
    std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
    if (!file) return;
    file << "[\n";
    bool first = true;
    for (const auto& [key, m] : entries_) {
        if (!first) file << ",\n";
        first = false;
        file << "  {\"key\":\"" << json_escape(m.key) << "\""
             << ",\"display_title\":\"" << json_escape(m.display_title) << "\""
             << ",\"description\":\"" << json_escape(m.description) << "\""
             << ",\"release_year\":\"" << json_escape(m.release_year) << "\""
             << ",\"genre\":\"" << json_escape(m.genre) << "\""
             << ",\"developer\":\"" << json_escape(m.developer) << "\""
             << ",\"players\":" << m.players
             << ",\"rating\":" << m.rating
             << ",\"custom_cover\":\"" << json_escape(m.custom_cover) << "\""
             << ",\"scraped\":" << (m.scraped ? "true" : "false")
             << ",\"user_edited\":" << (m.user_edited ? "true" : "false") << "}";
    }
    file << "\n]\n";
    file.close();
    MoveFileExW(tmp.c_str(), store_file_.c_str(), MOVEFILE_REPLACE_EXISTING);
}

GameMetadata MetadataStore::get(const Game& game) const {
    const std::string key = metadata_key(game);
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it != entries_.end()) return it->second;
    GameMetadata empty;
    empty.key = key;
    return empty;
}

void MetadataStore::set_user_metadata(const Game& game, int players, int rating, const std::string& description) {
    const std::string key = metadata_key(game);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        GameMetadata& meta = entries_[key];
        meta.key = key;
        meta.players = std::clamp(players, 0, 4);
        meta.rating = std::clamp(rating, 0, 10);
        meta.description = description;
        meta.user_edited = true;
        save_to_disk_locked();
    }
    ++generation_;
}

bool MetadataStore::set_custom_cover(const Game& game, const std::string& source_image_path, std::string& error) {
    const std::filesystem::path src = widen(source_image_path);
    std::wstring ext = src.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (ext != L".png" && ext != L".jpg" && ext != L".jpeg" && ext != L".bmp") {
        error = "Unsupported image format (use PNG, JPG, or BMP).";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(covers_dir_, ec);
    const std::string key = metadata_key(game);
    const std::wstring dest_name = widen(sanitize_filename(key)) + L"_custom" + ext;
    const std::filesystem::path dest = covers_dir_ / dest_name;

    SetFileAttributesW(dest.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!CopyFileFromAppW(src.c_str(), dest.c_str(), FALSE)) {
        error = "Cannot copy cover image (Windows error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    SetFileAttributesW(dest.c_str(), FILE_ATTRIBUTE_NORMAL);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        GameMetadata& meta = entries_[key];
        meta.key = key;
        meta.custom_cover = narrow(dest_name);
        updated_cover_keys_.push_back(key);
        save_to_disk_locked();
    }
    ++generation_;
    return true;
}

void MetadataStore::clear_custom_cover(const Game& game) {
    const std::string key = metadata_key(game);
    std::wstring old_file;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(key);
        if (it == entries_.end() || it->second.custom_cover.empty()) return;
        old_file = widen(it->second.custom_cover);
        it->second.custom_cover.clear();
        updated_cover_keys_.push_back(key);
        save_to_disk_locked();
    }
    if (!old_file.empty()) {
        std::error_code ec;
        std::filesystem::remove(covers_dir_ / old_file, ec);
    }
    ++generation_;
}

void MetadataStore::clear_auto_cache() {
    std::set<std::wstring> keep_custom;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.clear();
        queued_keys_.clear();
        attempted_keys_.clear();
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (!it->second.custom_cover.empty()) keep_custom.insert(widen(it->second.custom_cover));
            if (it->second.user_edited || !it->second.custom_cover.empty()) {
                it->second.scraped = false;
                ++it;
            } else {
                it = entries_.erase(it);
            }
        }
        save_to_disk_locked();
    }
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(covers_dir_, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (keep_custom.count(entry.path().filename().wstring()) == 0) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
    ++generation_;
}

std::filesystem::path MetadataStore::find_cover_locked(const Game& game) const {
    const std::string key = metadata_key(game);
    std::error_code ec;

    auto it = entries_.find(key);
    if (it != entries_.end() && !it->second.custom_cover.empty()) {
        const auto p = covers_dir_ / widen(it->second.custom_cover);
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }

    static const wchar_t* const kExts[] = {L".png", L".jpg", L".jpeg", L".bmp"};
    const std::wstring key_stem = widen(sanitize_filename(key));
    for (const wchar_t* ext : kExts) {
        const auto p = covers_dir_ / (key_stem + ext);
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }

    const std::wstring title_stem = widen(sanitize_filename(game.title));
    if (title_stem != key_stem) {
        for (const wchar_t* ext : kExts) {
            const auto p = covers_dir_ / (title_stem + ext);
            if (std::filesystem::is_regular_file(p, ec)) return p;
        }
    }
    return {};
}

std::filesystem::path MetadataStore::find_cover_path(const Game& game) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return find_cover_locked(game);
}

void MetadataStore::request_scrape(const Game& game, bool force) {
    if (!enable_network_) return;
    const std::string key = metadata_key(game);
    if (key.empty()) return;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool has_cover = !find_cover_locked(game).empty();
        if (!force) {
            if (attempted_keys_.count(key)) return;
            auto it = entries_.find(key);
            const bool already_scraped = it != entries_.end() && it->second.scraped;
            const bool meta_ok =
                it != entries_.end() && (it->second.user_edited || is_metadata_complete(it->second));
            // Skip when we already have complete metadata (or user-edited metadata) AND a cover.
            // Incomplete scraped entries (e.g. from earlier rate-limited runs) self-heal once per session.
            if (already_scraped && meta_ok && has_cover) return;
        }
        if (active_keys_.count(key)) return;
        if (queued_keys_.count(key)) {
            // Bump to the top of the LIFO stack so the focused game fetches next.
            auto it = std::find_if(queue_.begin(), queue_.end(),
                                   [&](const ScrapeJob& j) { return metadata_key(j.game) == key; });
            if (it != queue_.end()) {
                ScrapeJob bumped = std::move(*it);
                bumped.force = bumped.force || force;
                queue_.erase(it);
                queue_.push_back(std::move(bumped));
            }
            return;
        }
        queued_keys_.insert(key);
        queue_.push_back({game, force});
    }
    cv_.notify_one();
}

bool MetadataStore::is_scraping(const std::string& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_keys_.count(key) != 0 || queued_keys_.count(key) != 0;
}

bool MetadataStore::scraping_any() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !active_keys_.empty() || !queue_.empty();
}

size_t MetadataStore::pending_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_keys_.size() + queue_.size();
}

std::vector<std::string> MetadataStore::take_updated_cover_keys() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    out.swap(updated_cover_keys_);
    return out;
}

void MetadataStore::worker_loop() {
#ifndef G64_SHELL_NO_HTTP
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }
    // One persistent HttpClient per worker reuses TLS/HTTP2 connections across games.
    winrt::Windows::Web::Http::HttpClient client;
    client.DefaultRequestHeaders().UserAgent().TryParseAdd(
        L"Gopher64-Xbox/1.0 (https://github.com/marcelofrau/gopher64; UWP)");
    void* client_ptr = &client;
#else
    void* client_ptr = nullptr;
#endif
    while (!stop_.load()) {
        ScrapeJob job;
        std::string key;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stop_.load() || !queue_.empty(); });
            if (stop_.load()) break;
            // LIFO: most recently focused game downloads first.
            job = std::move(queue_.back());
            queue_.pop_back();
            key = metadata_key(job.game);
            queued_keys_.erase(key);
            active_keys_.insert(key);
        }
        scrape_one(job, client_ptr);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_keys_.erase(key);
        }
    }
}

void MetadataStore::scrape_one(const ScrapeJob& job, void* http_client) {
#ifdef G64_SHELL_NO_HTTP
    (void)job;
    (void)http_client;
#else
    auto& client = *static_cast<winrt::Windows::Web::Http::HttpClient*>(http_client);
    const std::string key = metadata_key(job.game);
    bool has_cover = false;
    bool user_edited = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        has_cover = !find_cover_locked(job.game).empty();
        auto it = entries_.find(key);
        if (it != entries_.end()) user_edited = it->second.user_edited;
    }

    // 1. Boxart strictly from Libretro Thumbnails GitHub (Named_Boxarts — never logos/marquees).
    // Write atomically and notify Shell immediately so covers pop in live without waiting for Wikipedia.
    if (!has_cover || job.force) {
        const auto candidates = build_libretro_candidates(job.game);
        for (const std::string& cand : candidates) {
            if (stop_.load()) return;
            const std::string url =
                "https://raw.githubusercontent.com/libretro-thumbnails/Nintendo_-_Nintendo_64/master/Named_Boxarts/" +
                url_encode(cand) + ".png";
            const auto bytes = http_get_bytes(client, url);
            if (!bytes) continue;
            if (const char* ext = sniff_image_ext(*bytes)) {
                const auto dest = covers_dir_ / (widen(sanitize_filename(key)) + widen(ext));
                const auto tmp = dest.wstring() + L".tmp";
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                if (out) {
                    out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
                    out.close();
                    if (MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        has_cover = true;
                        {
                            std::lock_guard<std::mutex> lock(mutex_);
                            updated_cover_keys_.push_back(key);
                        }
                        ++generation_;
                        break;
                    }
                }
            }
        }
    }

    if (stop_.load()) return;

    // 2. Description + players + rating + year/genre/developer from Wikipedia API.
    // Serialized & paced through wiki_mutex_ so 4 parallel cover workers never trigger Wikipedia HTTP 429.
    bool need_wiki = job.force;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(key);
        if (it == entries_.end() || (!it->second.user_edited && !is_metadata_complete(it->second))) {
            need_wiki = true;
        }
    }
    std::string wiki_title, wiki_extract, wiki_thumb, wiki_text;
    bool wiki_transient_error = false;
    bool wiki_matched = false;
    if (need_wiki) {
        auto sleep_interruptible = [&](int total_ms) {
            for (int elapsed = 0; elapsed < total_ms && !stop_.load(); elapsed += 50) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        };
        auto wiki_fetch = [&](const std::string& url) -> HttpResult {
            std::lock_guard<std::mutex> wlock(wiki_mutex_);
            if (stop_.load()) return {};
            const auto now = std::chrono::steady_clock::now();
            if (last_wiki_request_.time_since_epoch().count() != 0) {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - last_wiki_request_).count();
                if (elapsed < 350) sleep_interruptible(static_cast<int>(350 - elapsed));
            }
            if (stop_.load()) return {};
            HttpResult res = http_get_result(client, url);
            last_wiki_request_ = std::chrono::steady_clock::now();
            if (res.transient_error && !stop_.load()) {
                // Back off on HTTP 429 / 503 and retry once.
                sleep_interruptible(1500);
                if (!stop_.load()) {
                    res = http_get_result(client, url);
                    last_wiki_request_ = std::chrono::steady_clock::now();
                }
            }
            return res;
        };

        auto try_exact_title = [&](const std::string& title) -> bool {
            if (title.empty() || stop_.load() || wiki_transient_error) return false;
            const std::string url =
                "https://en.wikipedia.org/w/api.php?action=query&format=json&redirects=1&titles=" +
                url_encode(title) +
                "&prop=extracts%7Crevisions&exintro=1&explaintext=1&exchars=650&rvprop=content&rvslots=main";
            const HttpResult res = wiki_fetch(url);
            if (res.transient_error) {
                wiki_transient_error = true;
                return false;
            }
            if (!res.body) return false;
            std::string t, e, th, wt;
            if (parse_wikipedia_response(*res.body, t, e, th, &wt) && !e.empty() && is_n64_game_article(e, wt)) {
                wiki_title = std::move(t);
                wiki_extract = std::move(e);
                wiki_thumb = std::move(th);
                wiki_text = std::move(wt);
                return true;
            }
            return false;
        };

        auto try_search_title = [&](const std::string& title) -> bool {
            if (title.empty() || stop_.load() || wiki_transient_error) return false;
            const std::string search_url =
                "https://en.wikipedia.org/w/api.php?action=query&format=json&generator=search&gsrsearch=" +
                url_encode("\"" + title + "\" \"Nintendo 64\"") +
                "&gsrlimit=5&prop=extracts%7Crevisions&exintro=1&explaintext=1&exchars=650&rvprop=content&rvslots=main";
            const HttpResult res = wiki_fetch(search_url);
            if (res.transient_error) {
                wiki_transient_error = true;
                return false;
            }
            if (!res.body) return false;
            std::string t, e, th, wt;
            if (parse_wikipedia_best_n64_page(*res.body, t, e, th, &wt)) {
                wiki_title = std::move(t);
                wiki_extract = std::move(e);
                wiki_thumb = std::move(th);
                wiki_text = std::move(wt);
                return true;
            }
            return false;
        };

        const std::string exact_title = wikipedia_article_title(job.game.title);
        if (!exact_title.empty()) {
            // 1. Exact title ("Super Mario 64", "GoldenEye 007", "Cruis'n USA")
            wiki_matched = try_exact_title(exact_title);
            // 2. Disambiguated game title ("Banjo-Kazooie (video game)", "Paper Mario (video game)", "Super Smash Bros. (video game)")
            if (!wiki_matched && !wiki_transient_error) {
                wiki_matched = try_exact_title(exact_title + " (video game)");
            }
            // 3. Multi-candidate search ("Bomberman 64 (1997 video game)", regional subtitle differences, etc.)
            if (!wiki_matched && !wiki_transient_error) {
                wiki_matched = try_search_title(exact_title);
            }
            // 4. Fallback to internal N64 header title if different from filename
            if (!wiki_matched && !wiki_transient_error && !job.game.internal_name.empty()) {
                const std::string internal_title = wikipedia_article_title(job.game.internal_name);
                if (!internal_title.empty() && _stricmp(internal_title.c_str(), exact_title.c_str()) != 0) {
                    wiki_matched = try_exact_title(internal_title) || try_search_title(internal_title);
                }
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        attempted_keys_.insert(key);
        GameMetadata& meta = entries_[key];
        meta.key = key;
        if (wiki_matched) {
            if (!wiki_title.empty() && (meta.display_title.empty() || job.force)) meta.display_title = wiki_title;
            if (meta.release_year.empty() || job.force) {
                const std::string y = guess_year_from_wikitext(wiki_text, wiki_extract);
                if (!y.empty()) meta.release_year = y;
            }
            if (meta.genre.empty() || job.force) {
                const std::string g = guess_genre_from_wikitext(wiki_text);
                if (!g.empty()) meta.genre = g;
            }
            if (meta.developer.empty() || job.force) {
                const std::string dev = guess_developer_from_wikitext(wiki_text);
                if (!dev.empty()) meta.developer = dev;
            }
            if (!user_edited || job.force) {
                if (!wiki_extract.empty()) meta.description = wiki_extract;
                if (meta.players == 0 || job.force) {
                    const int guessed = guess_players_from_wikitext(wiki_text, wiki_extract);
                    if (guessed > 0) meta.players = guessed;
                }
                if (meta.rating == 0 || job.force) {
                    const int guessed_rating = guess_rating_from_wikitext(wiki_text);
                    if (guessed_rating > 0) meta.rating = guessed_rating;
                }
            }
        }
        // Only mark scraped when we didn't hit a transient 429/network error.
        if (!wiki_transient_error) {
            meta.scraped = true;
        }
        save_to_disk_locked();
    }
    ++generation_;
#endif
}

}  // namespace g64shell
