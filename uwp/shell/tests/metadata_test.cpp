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
#include "../sfx.h"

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

    Game g;
    g.title = "Mario Kart 64 (USA)";
    g.cart_id = "NKTE";
    g.region = "USA";
    g.internal_name = "MARIOKART64";
    assert(find_boxart_name(g) == "Mario Kart 64 (USA)");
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

    // The cover follows the region of the ROM, whatever languages or subtitle its file name has.
    const auto boxart = [](const char* title, const char* region, const char* internal = "") {
        Game game;
        game.title = title;
        game.region = region;
        game.internal_name = internal;
        return find_boxart_name(game);
    };
    assert(boxart("Diddy Kong Racing (U) (M2) (V1.1) [!]", "USA") == "Diddy Kong Racing (USA) (En,Fr)");
    assert(boxart("Wetrix (U) [!]", "USA") == "Wetrix (USA) (En,Fr,De,Es,It,Nl)");
    assert(boxart("Wetrix (J)", "Japan") == "Wetrix (Japan)");
    assert(boxart("Wetrix (E)", "Europe") == "Wetrix (Europe) (En,Fr,De,Es,It,Nl)");
    assert(boxart("Wave Race 64 (U) (V1.1) [!]", "USA") == "Wave Race 64 - Kawasaki Jet Ski (USA)");
    assert(boxart("World Cup 98 (U) [!]", "USA") == "World Cup 98 (USA) (En,Fr,De,Es,It,Nl,Sv,Da)");
    assert(boxart("Mission Impossible (U) [!]", "USA") == "Mission - Impossible (USA)");
    assert(boxart("Starfox 64 1.1 (U)", "USA", "STARFOX64") == "Star Fox 64 (USA)");
    assert(boxart("Pokemon Stadium - Kiosk (U) (V1.1) [!]", "USA") == "Pokemon Stadium (USA)");
    assert(boxart("Glover (U) [!]", "USA") == "Glover (USA)");
    assert(boxart("A homebrew nobody knows", "USA").empty());

    // A cover of another region saved by an older version is replaced; any other file is kept.
    Game wetrix;
    wetrix.title = "Wetrix (U) [!]";
    wetrix.region = "USA";
    assert(is_wrong_boxart(wetrix, 574250));
    assert(!is_wrong_boxart(wetrix, 352983));
    assert(!is_wrong_boxart(wetrix, 123456));
    // N64 article filter: reject disambiguation & series pages, accept real game infoboxes.
    assert(!is_n64_game_article("Bomberman 64 may refer to: Bomberman 64 (1997 Nintendo 64 game)...",
                                "{{disambiguation}} [[Nintendo 64]]"));
    assert(!is_n64_game_article("Paper Mario is a Nintendo 64 and GameCube series.",
                                "{{Infobox video game series\n| platforms = [[Nintendo 64]]\n}}"));
    assert(is_n64_game_article("Super Mario 64 is a 1996 platform game for the Nintendo 64.",
                               "{{Infobox video game\n| developer = [[Nintendo EAD]]\n| modes = [[Single-player]]\n}}"));

    // Multi-line Infobox fields (Plainlist / ubl), year, genre, developer.
    const std::string rich_wt =
        "{{Infobox video game\n"
        "| title = GoldenEye 007\n"
        "| developer = [[Rare (company)|Rare]]\n"
        "| genre = [[First-person shooter]]\n"
        "| released = {{vgrelease|NA|August 25, 1997|EU|August 25, 1997}}\n"
        "| modes = {{Plainlist|\n"
        "* [[Single-player video game|Single-player]]\n"
        "* [[Multiplayer video game|Multiplayer]]\n"
        "}}\n"
        "}}\n"
        "== Gameplay ==\n"
        "Up to four players compete in split-screen deathmatch.\n"
        "| MC_DS = 63/100\n"
        "| MC_N64 = 96/100<ref name=\"mc\">https://example.com/10/10</ref>\n";
    assert(guess_players_from_wikitext(rich_wt, "") == 4);
    assert(guess_rating_from_wikitext(rich_wt) == 10);
    assert(guess_year_from_wikitext(rich_wt, "") == "1997");
    assert(guess_genre_from_wikitext(rich_wt) == "First-person shooter");
    assert(guess_developer_from_wikitext(rich_wt) == "Rare");

    // Cruis'n USA HTML comment between 51 and % + commented-out Edge score ignored + GSpot key.
    const std::string cruisn_wt =
        "| Edge = <!-- 10/10 -->\n"
        "| GR = (N64) 51<!-- two digits -->%<ref/>\n";
    assert(guess_rating_from_wikitext(cruisn_wt) == 5);
    assert(guess_rating_from_wikitext("| GSpot = 8.6/10<ref/>\n") == 9);
    assert(guess_rating_from_wikitext("| Fami = 36/40<ref/>\n") == 9);

    // Multi-page search response picks the real N64 game page over a disambiguation page.
    const std::string multi_page_json =
        R"JSON({"query":{"pages":{"1":{"title":"Bomberman 64","extract":"Bomberman 64 may refer to: Nintendo 64 games.","revisions":[{"slots":{"main":{"*":"{{disambiguation}} Nintendo 64"}}}]},"2":{"title":"Bomberman 64 (1997 video game)","extract":"Bomberman 64 is a 1997 action game for the Nintendo 64.","revisions":[{"slots":{"main":{"*":"{{Infobox video game\n| developer = [[Hudson Soft]]\n| modes = [[Single-player]], [[multiplayer]]\n}}\nFour-player battle mode.\n| GR = 69%\n"}}}]}}}})JSON";
    std::string mp_title, mp_ext, mp_thumb, mp_wt;
    assert(parse_wikipedia_best_n64_page(multi_page_json, mp_title, mp_ext, mp_thumb, &mp_wt));
    assert(mp_title == "Bomberman 64");
    assert(guess_players_from_wikitext(mp_wt, mp_ext) == 4);
    assert(guess_rating_from_wikitext(mp_wt) == 7);
    assert(guess_developer_from_wikitext(mp_wt) == "Hudson Soft");
    assert(guess_year_from_wikitext(mp_wt, mp_ext) == "1997");

    // Common ROM title aliases.
    assert(wikipedia_article_title("007 - GoldenEye (U) [!]") == "GoldenEye 007");
    assert(wikipedia_article_title("GoldenEye 007 (U) [!]") == "GoldenEye 007");
    assert(wikipedia_article_title("StarFox 64 (U) [!]") == "Star Fox 64");
}

static void test_sfx_synthesizer() {
    for (size_t i = 0; i < static_cast<size_t>(Sfx::Count); ++i) {
        const auto pcm = synthesize_sfx(static_cast<Sfx>(i), 44100);
        assert(pcm.size() > 1000);
        // Smooth anti-click endpoints.
        assert(std::abs(static_cast<int>(pcm.front())) < 200);
        assert(std::abs(static_cast<int>(pcm.back())) < 200);
        int peak = 0;
        for (int16_t s : pcm) peak = std::max(peak, std::abs(static_cast<int>(s)));
        assert(peak > 1500 && peak <= 32767);
    }
}

int main() {
    test_n64_headers();
    test_title_and_libretro();
    test_wikipedia_and_players();
    test_wikitext_players_and_rating();
    test_store_persistence_and_custom_cover();
    test_sfx_synthesizer();
    std::printf("metadata_test: all assertions passed.\n");
    return 0;
}
