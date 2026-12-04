// Port-owned unit tests for N64 ROM header parsing, title cleaning, Libretro candidates,
// Wikipedia JSON parsing, and MetadataStore persistence + custom cover management.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../library.h"
#include "../metadata.h"

using namespace g64shell;

static void test_n64_headers() {
    // Build a valid .z64 big-endian 64-byte header: "SUPER MARIO 64      " + cart ID "NSME" + CRC1/CRC2.
    uint8_t z64[64] = {};
    z64[0] = 0x80; z64[1] = 0x37; z64[2] = 0x12; z64[3] = 0x40;
    z64[0x10] = 0x63; z64[0x11] = 0x5A; z64[0x12] = 0x2B; z64[0x13] = 0xFF;
    z64[0x14] = 0x8B; z64[0x15] = 0x02; z64[0x16] = 0x23; z64[0x17] = 0x26;
    const char* name = "SUPER MARIO 64      ";
    std::memcpy(z64 + 0x20, name, 20);
    std::memcpy(z64 + 0x3B, "NSME", 4);

    std::string id, region, internal, crc;
    assert(parse_n64_header(z64, sizeof(z64), id, region, internal, &crc));
    assert(id == "NSME");
    assert(region == "USA");
    assert(internal == "SUPER MARIO 64");
    assert(crc == "635A2BFF-8B022326-C:45");

    // Byte-swapped .v64
    uint8_t v64[64];
    std::memcpy(v64, z64, 64);
    v64[0x3E] = 'P';  // Europe (0x50)
    for (size_t i = 0; i < 64; i += 2) std::swap(v64[i], v64[i + 1]);
    assert(parse_n64_header(v64, sizeof(v64), id, region, internal, &crc));
    assert(id == "NSMP");
    assert(region == "Europe");
    assert(internal == "SUPER MARIO 64");
    assert(crc == "635A2BFF-8B022326-C:50");

    // Little-endian .n64
    uint8_t n64[64];
    std::memcpy(n64, z64, 64);
    n64[0x3E] = 'J';  // Japan (0x4A)
    for (size_t i = 0; i < 64; i += 4) {
        std::swap(n64[i], n64[i + 3]);
        std::swap(n64[i + 1], n64[i + 2]);
    }
    assert(parse_n64_header(n64, sizeof(n64), id, region, internal, &crc));
    assert(id == "NSMJ");
    assert(region == "Japan");
    assert(internal == "SUPER MARIO 64");
    assert(crc == "635A2BFF-8B022326-C:4A");

    // Invalid magic
    uint8_t bad[64] = {};
    assert(!parse_n64_header(bad, sizeof(bad), id, region, internal));
}

static void test_title_and_libretro() {
    assert(clean_game_title("Super Mario 64 (U) [!]") == "Super Mario 64");
    assert(clean_game_title("SUPER_MARIO_64") == "Super Mario 64");
    assert(clean_game_title("Legend of Zelda, The - Ocarina of Time (USA) (Rev 2)") ==
           "Legend of Zelda, The - Ocarina of Time");
    assert(libretro_sanitize("007: GoldenEye / A&B") == "007_ GoldenEye _ A_B");

    Game g;
    g.title = "Mario Kart 64 (USA)";
    g.cart_id = "NKTE";
    g.region = "USA";
    g.internal_name = "MARIOKART64";
    const auto cands = build_libretro_candidates(g);
    assert(!cands.empty());
    assert(cands[0] == "Mario Kart 64 (USA)");
    // Ensure no duplicates
    for (size_t i = 0; i < cands.size(); ++i) {
        for (size_t j = i + 1; j < cands.size(); ++j) assert(cands[i] != cands[j]);
    }
}

static void test_wikipedia_and_players() {
    const std::string sample =
        R"JSON({"query":{"pages":{"123":{"title":"Mario Kart 64 (video game)","extract":"Mario Kart 64 is a kart racing game for up to four players.\nReleased in 1996.","thumbnail":{"source":"https://upload.wikimedia.org/thumb.jpg"}}}}})JSON";
    std::string title, extract, thumb;
    assert(parse_wikipedia_response(sample, title, extract, thumb));
    assert(title == "Mario Kart 64");
    assert(extract.find("four players") != std::string::npos);
    assert(extract.find('\n') == std::string::npos);
    assert(thumb == "https://upload.wikimedia.org/thumb.jpg");
    assert(guess_players_from_text(extract) == 4);
    assert(guess_players_from_text("A classic single-player platformer.") == 1);
}

static void test_store_persistence_and_custom_cover() {
    const auto tmp = std::filesystem::temp_directory_path() / L"g64_shell_metadata_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    Game g;
    g.title = "Super Mario 64 (USA)";
    g.cart_id = "NSME";
    g.region = "USA";

    {
        MetadataStore store(tmp, /*enable_network=*/false);
        store.set_user_metadata(g, 1, 10, "Classic 3D platformer.\n\"Best\" launch title!");
        const GameMetadata m = store.get(g);
        assert(m.players == 1);
        assert(m.rating == 10);
        assert(m.user_edited);
        assert(m.description == "Classic 3D platformer.\n\"Best\" launch title!");

        // Create a dummy PNG and set as custom cover.
        const auto src_img = tmp / L"my_cover.png";
        {
            std::ofstream f(src_img, std::ios::binary);
            const uint8_t png_hdr[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
            f.write(reinterpret_cast<const char*>(png_hdr), sizeof(png_hdr));
        }
        std::string err;
        assert(store.set_custom_cover(g, narrow(src_img.wstring()), err));
        assert(err.empty());
        const auto found = store.find_cover_path(g);
        assert(!found.empty());
        assert(found.filename() == L"NSME_custom.png");
    }

    // Reload from disk and verify everything survived.
    {
        MetadataStore reloaded(tmp, /*enable_network=*/false);
        const GameMetadata m = reloaded.get(g);
        assert(m.players == 1);
        assert(m.rating == 10);
        assert(m.user_edited);
        assert(m.description == "Classic 3D platformer.\n\"Best\" launch title!");
        assert(m.custom_cover == "NSME_custom.png");
        assert(reloaded.find_cover_path(g).filename() == L"NSME_custom.png");

        reloaded.clear_custom_cover(g);
        assert(reloaded.get(g).custom_cover.empty());
        assert(reloaded.find_cover_path(g).empty());
    }

    std::filesystem::remove_all(tmp, ec);
}

void test_wikitext_players_and_rating() {
    assert(wikipedia_article_title("Legend of Zelda, The - Ocarina of Time (U) (V1.2) [!]") ==
           "The Legend of Zelda: Ocarina of Time");
    assert(wikipedia_article_title("Super Mario 64 (U) [!]") == "Super Mario 64");

    const std::string sm64_wt =
        "| modes = [[Single-player]]\n"
        "| GR = 96%<ref/>\n"
        "| MC = 94/100<ref/>\n"
        "| IGN = 9.8/10<ref/>\n";
    assert(guess_players_from_wikitext(sm64_wt, "") == 1);
    assert(guess_rating_from_wikitext(sm64_wt) == 9);

    const std::string mk64_wt =
        "| modes = [[Single-player]], [[multiplayer]]\n"
        "Up to four players can race simultaneously.\n"
        "|MC = 83/100<ref/>\n";
    assert(guess_players_from_wikitext(mk64_wt, "") == 4);
    assert(guess_rating_from_wikitext(mk64_wt) == 8);

    const std::string zelda_wt =
        "| modes = [[Single-player]]\n"
        "| MC = 99/100<ref/>\n";
    assert(guess_players_from_wikitext(zelda_wt, "") == 1);
    assert(guess_rating_from_wikitext(zelda_wt) == 10);

    const std::string ign_only_wt = "| IGN = N64: 8.6/10<ref/>\n";
    assert(guess_rating_from_wikitext(ign_only_wt) == 9);

    // Multi-language USA/Europe boxart tags must appear BEFORE Japan so Diddy Kong Racing & ISS 2000 get US covers.
    Game dkr;
    dkr.title = "Diddy Kong Racing (U) [!]";
    dkr.region = "USA";
    const auto dkr_cands = build_libretro_candidates(dkr);
    const auto it_us_enfr = std::find(dkr_cands.begin(), dkr_cands.end(), "Diddy Kong Racing (USA) (En,Fr)");
    const auto it_jp = std::find(dkr_cands.begin(), dkr_cands.end(), "Diddy Kong Racing (Japan)");
    assert(it_us_enfr != dkr_cands.end() && it_jp != dkr_cands.end() && it_us_enfr < it_jp);

    Game iss;
    iss.title = "International Superstar Soccer 2000 (U) [!]";
    iss.region = "USA";
    const auto iss_cands = build_libretro_candidates(iss);
    assert(std::find(iss_cands.begin(), iss_cands.end(), "International Superstar Soccer 2000 (USA) (En,Es)") !=
           iss_cands.end());

    Game mi;
    mi.title = "Mission Impossible (U) [!]";
    mi.region = "USA";
    const auto mi_cands = build_libretro_candidates(mi);
    assert(std::find(mi_cands.begin(), mi_cands.end(), "Mission - Impossible (USA)") != mi_cands.end());
}

int main() {
    test_n64_headers();
    test_title_and_libretro();
    test_wikipedia_and_players();
    test_wikitext_players_and_rating();
    test_store_persistence_and_custom_cover();
    std::printf("metadata_test: all assertions passed.\n");
    return 0;
}
