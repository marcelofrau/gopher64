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
std::optional<std::string> http_get_bytes(winrt::Windows::Web::Http::HttpClient& client, const std::string& url) {
    try {
        const std::wstring wide_url = widen(url);
        const winrt::Windows::Foundation::Uri uri{winrt::hstring(wide_url.c_str())};
        auto response = client.GetAsync(uri).get();
        if (!response.IsSuccessStatusCode()) return std::nullopt;
        auto buffer = response.Content().ReadAsBufferAsync().get();
        const uint32_t len = buffer.Length();
        if (len == 0 || len > kMaxDownloadBytes) return std::nullopt;
        const auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(buffer);
        std::string bytes(len, '\0');
        reader.ReadBytes(winrt::array_view<uint8_t>(reinterpret_cast<uint8_t*>(bytes.data()),
                                                    reinterpret_cast<uint8_t*>(bytes.data() + len)));
        return bytes;
    } catch (...) {
        return std::nullopt;
    }
}
#endif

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
        low.find("up to four") != std::string::npos) {
        return 4;
    }
    if (low.find("three players") != std::string::npos || low.find("three-player") != std::string::npos ||
        low.find("3 players") != std::string::npos) {
        return 3;
    }
    if (low.find("two players") != std::string::npos || low.find("two-player") != std::string::npos ||
        low.find("2 players") != std::string::npos || low.find("2-player") != std::string::npos ||
        low.find("multiplayer") != std::string::npos) {
        return 2;
    }
    if (low.find("single-player") != std::string::npos || low.find("single player") != std::string::npos) {
        return 1;
    }
    return 0;
}

std::string wikipedia_article_title(const std::string& raw_title) {
    std::string t = clean_game_title(raw_title);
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
        // Scan Infobox `| modes = ...` line first.
        size_t pos = 0;
        while (pos < wikitext.size()) {
            const size_t nl = wikitext.find('\n', pos);
            const std::string line =
                wikitext.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = nl == std::string::npos ? wikitext.size() : nl + 1;
            const std::string low_line = to_lower_ascii(line);
            const size_t pipe = low_line.find('|');
            if (pipe == std::string::npos) continue;
            const size_t modes = low_line.find("modes", pipe);
            const size_t eq = low_line.find('=', pipe);
            if (modes != std::string::npos && eq != std::string::npos && modes < eq) {
                const std::string val = low_line.substr(eq + 1);
                const bool has_multi = val.find("multiplayer") != std::string::npos ||
                                       val.find("multi-player") != std::string::npos;
                const bool has_single = val.find("single-player") != std::string::npos ||
                                        val.find("single player") != std::string::npos;
                if (has_multi) {
                    const std::string low_all = to_lower_ascii(wikitext);
                    if (low_all.find("four players") != std::string::npos ||
                        low_all.find("four-player") != std::string::npos ||
                        low_all.find("4 players") != std::string::npos ||
                        low_all.find("4-player") != std::string::npos ||
                        low_all.find("up to four") != std::string::npos ||
                        low_all.find("up to 4") != std::string::npos) {
                        return 4;
                    }
                    if (low_all.find("three players") != std::string::npos ||
                        low_all.find("3 players") != std::string::npos) {
                        return 3;
                    }
                    return 2;
                }
                if (has_single) return 1;
                break;
            }
        }
    }
    return guess_players_from_text(extract);
}

int guess_rating_from_wikitext(const std::string& wikitext) {
    if (wikitext.empty()) return 0;
    // Priority order from {{Video game reviews}} template: Metacritic, GameRankings, IGN, GameSpot.
    static const char* const kKeys[] = {"mc", "gr", "ign", "gs"};
    auto parse_score_out_of_10 = [](const std::string& val) -> int {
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
            } else if (j + 3 <= val.size() && val.compare(j, 3, "/10") == 0) {
                if (num >= 0.5 && num <= 10.0) return std::clamp(static_cast<int>(std::lround(num)), 1, 10);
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
            std::string raw_k = line.substr(pipe + 1, eq - pipe - 1);
            size_t b = 0, e = raw_k.size();
            while (b < e && std::isspace(static_cast<unsigned char>(raw_k[b]))) ++b;
            while (e > b && std::isspace(static_cast<unsigned char>(raw_k[e - 1]))) --e;
            std::string k = to_lower_ascii(raw_k.substr(b, e - b));
            if (k != key) continue;
            const int rating = parse_score_out_of_10(line.substr(eq + 1));
            if (rating > 0) return rating;
        }
    }
    return 0;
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
            auto it = entries_.find(key);
            const bool already_scraped = it != entries_.end() && it->second.scraped;
            // Skip only if we already have BOTH metadata and a cover, or already tried this session.
            if (already_scraped && (has_cover || attempted_keys_.count(key))) return;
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
    client.DefaultRequestHeaders().UserAgent().TryParseAdd(L"Gopher64-Xbox/0.1 (UWP)");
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

    // 2. Description + players + rating from Wikipedia API (keyless; exact title first to avoid DS/remake mismatches).
    bool need_wiki = job.force;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(key);
        if (it == entries_.end() ||
            (!it->second.scraped && (it->second.description.empty() || it->second.players == 0 || it->second.rating == 0))) {
            need_wiki = true;
        }
    }
    std::string wiki_title, wiki_extract, wiki_thumb, wiki_text;
    if (need_wiki) {
        const std::string exact_title = wikipedia_article_title(job.game.title);
        if (!exact_title.empty()) {
            auto looks_n64 = [](const std::string& ext, const std::string& wt) {
                const std::string low_e = to_lower_ascii(ext);
                if (low_e.find("nintendo 64") != std::string::npos || low_e.find("n64") != std::string::npos) return true;
                const std::string low_w = to_lower_ascii(wt);
                return low_w.find("nintendo 64") != std::string::npos;
            };
            // Try exact article title first (avoids e.g. "Super Mario 64 DS" overtaking "Super Mario 64").
            const std::string exact_url =
                "https://en.wikipedia.org/w/api.php?action=query&format=json&redirects=1&titles=" +
                url_encode(exact_title) +
                "&prop=extracts%7Crevisions&exintro=1&explaintext=1&exchars=520&rvprop=content&rvslots=main";
            bool matched = false;
            if (const auto body = http_get_bytes(client, exact_url)) {
                if (parse_wikipedia_response(*body, wiki_title, wiki_extract, wiki_thumb, &wiki_text) &&
                    !wiki_extract.empty() && looks_n64(wiki_extract, wiki_text)) {
                    matched = true;
                }
            }
            if (!matched) {
                wiki_title.clear();
                wiki_extract.clear();
                wiki_text.clear();
                const std::string search_url =
                    "https://en.wikipedia.org/w/api.php?action=query&format=json&generator=search&gsrsearch=" +
                    url_encode("\"" + exact_title + "\" \"Nintendo 64\"") +
                    "&gsrlimit=1&prop=extracts%7Crevisions&exintro=1&explaintext=1&exchars=520&rvprop=content&rvslots=main";
                if (const auto body = http_get_bytes(client, search_url)) {
                    parse_wikipedia_response(*body, wiki_title, wiki_extract, wiki_thumb, &wiki_text);
                }
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        attempted_keys_.insert(key);
        GameMetadata& meta = entries_[key];
        meta.key = key;
        if (!wiki_title.empty() && (meta.display_title.empty() || job.force)) meta.display_title = wiki_title;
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
        meta.scraped = true;
        save_to_disk_locked();
    }
    ++generation_;
#endif
}

}  // namespace g64shell
