// Port-owned unit tests for RetroAchievements shell support (MD5, N64 endian ROM hashing,
// retroachievements.json RAConfig compatibility, and dorequest.php JSON parsing).
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "../ra.h"

int main() {
    using namespace g64shell;

    // 1. RFC 1321 MD5 test vectors.
    assert(md5_hex(nullptr, 0) == "d41d8cd98f00b204e9800998ecf8427e");
    assert(md5_hex(reinterpret_cast<const uint8_t*>("abc"), 3) == "900150983cd24fb0d6963f7d28e17f72");
    const char* msg = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    assert(md5_hex(reinterpret_cast<const uint8_t*>(msg), std::strlen(msg)) == "d174ab98d277d9f5a5611c2c9f419d9f");

    // 2. N64 ROM hashing: .z64 (big-endian), .v64 (16-bit swapped), and .n64 (32-bit swapped)
    //    must produce the exact same RetroAchievements MD5 hash.
    std::vector<uint8_t> z64(131072, 0);
    z64[0] = 0x80;
    z64[1] = 0x37;
    z64[2] = 0x12;
    z64[3] = 0x40;
    for (size_t i = 4; i < z64.size(); ++i) z64[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xFFu);

    std::vector<uint8_t> v64 = z64;
    for (size_t i = 0; i + 1 < v64.size(); i += 2) std::swap(v64[i], v64[i + 1]);

    std::vector<uint8_t> n64 = z64;
    for (size_t i = 0; i + 3 < n64.size(); i += 4) {
        std::swap(n64[i], n64[i + 3]);
        std::swap(n64[i + 1], n64[i + 2]);
    }

    const std::string h_z64 = hash_n64_rom_bytes(z64.data(), z64.size());
    const std::string h_v64 = hash_n64_rom_bytes(v64.data(), v64.size());
    const std::string h_n64 = hash_n64_rom_bytes(n64.data(), n64.size());
    assert(h_z64.size() == 32);
    assert(h_z64 == h_v64);
    assert(h_z64 == h_n64);

    // Invalid ROM magic returns empty.
    const uint8_t bad[16] = {'P', 'K', 3, 4};
    assert(hash_n64_rom_bytes(bad, sizeof(bad)).empty());

    // 3. retroachievements.json round-trip (must preserve all 7 RAConfig fields).
    const std::filesystem::path tmp_dir = std::filesystem::temp_directory_path() / L"g64_ra_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    const std::filesystem::path cfg_path = tmp_dir / L"config" / L"retroachievements.json";
    RASettings saved;
    saved.username = "MarioPlayer";
    saved.token = "tok_12345_xyz";
    saved.enabled = true;
    saved.hardcore = true;
    saved.challenge = false;
    saved.leaderboard = true;
    saved.rich_presence = false;
    assert(save_ra_settings_file(cfg_path, saved));

    RASettings loaded;
    assert(load_ra_settings_file(cfg_path, loaded));
    assert(loaded.username == "MarioPlayer");
    assert(loaded.token == "tok_12345_xyz");
    assert(loaded.enabled == true);
    assert(loaded.hardcore == true);
    assert(loaded.challenge == false);
    assert(loaded.leaderboard == true);
    assert(loaded.rich_presence == false);

    // 4. login2 JSON parsing (success & error).
    std::string user, token, avatar, err;
    uint32_t score = 0, softcore = 0, msgs = 0;
    assert(parse_ra_login_response(
        R"({"Success":true,"User":"MarceloFrau","Token":"abc999","Score":2450,"SoftcoreScore":180,"Messages":2})",
        user, token, score, softcore, msgs, avatar, err));
    assert(user == "MarceloFrau");
    assert(token == "abc999");
    assert(score == 2450);
    assert(softcore == 180);
    assert(msgs == 2);
    assert(avatar == "https://media.retroachievements.org/UserPic/MarceloFrau.png");

    assert(!parse_ra_login_response(R"({"Success":false,"Error":"Invalid User/Password combination."})", user, token,
                                    score, softcore, msgs, avatar, err));
    assert(err == "Invalid User/Password combination.");

    // 5. gameid JSON parsing.
    uint32_t gid = 0;
    assert(parse_ra_gameid_response(R"({"Success":true,"GameID":10003})", gid, err));
    assert(gid == 10003);
    assert(parse_ra_gameid_response(R"({"Success":true,"GameID":0})", gid, err));
    assert(gid == 0);

    // 6. patch + unlocks JSON parsing (Core Flags==3 filtering, [m] missable tag, badge URLs).
    const char* patch_json = R"JSON({
        "Success": true,
        "PatchData": {
            "ID": 10003,
            "Title": "Super Mario 64",
            "ConsoleID": 2,
            "ImageIcon": "/Images/045123.png",
            "RichPresencePatch": "Display:\nMario",
            "Achievements": [
                {
                    "ID": 501,
                    "Title": "Big Bob-omb on the Summit",
                    "Description": "Defeat King Bob-omb.",
                    "Flags": 3,
                    "Points": 5,
                    "Author": "Scott",
                    "BadgeName": "11223",
                    "Type": "progression",
                    "Rarity": 88.5,
                    "RarityHardcore": 62.25
                },
                {
                    "ID": 502,
                    "Title": "[m] Mario Wings to the Sky",
                    "Description": "Collect the Wing Cap star.",
                    "Flags": 3,
                    "Points": 10,
                    "Author": "Scott",
                    "BadgeName": "11224",
                    "Type": "",
                    "Rarity": 24.0,
                    "RarityHardcore": 12.0
                },
                {
                    "ID": 999,
                    "Title": "Unofficial Test",
                    "Description": "Should be ignored.",
                    "Flags": 5,
                    "Points": 1,
                    "Author": "Tester",
                    "BadgeName": "00001"
                }
            ]
        }
    })JSON";
    RAGameData gdata;
    assert(parse_ra_patch_response(patch_json, gdata, err));
    assert(gdata.game_id == 10003);
    assert(gdata.title == "Super Mario 64");
    assert(gdata.badge_name == "045123");
    assert(gdata.badge_url == "https://media.retroachievements.org/Images/045123.png");
    assert(gdata.achievements.size() == 2);
    assert(gdata.achievements[0].id == 501);
    assert(gdata.achievements[0].type == RAAchievementType::Progression);
    assert(gdata.achievements[0].badge_url == "https://media.retroachievements.org/Badge/11223.png");
    assert(gdata.achievements[0].badge_locked_url == "https://media.retroachievements.org/Badge/11223_lock.png");
    assert(gdata.achievements[1].id == 502);
    assert(gdata.achievements[1].title == "Mario Wings to the Sky");
    assert(gdata.achievements[1].type == RAAchievementType::Missable);
    assert(gdata.total_points() == 15);

    std::set<uint32_t> unlocked;
    assert(parse_ra_unlocks_response(R"({"Success":true,"UserUnlocks":[501,777],"GameID":10003,"HardcoreMode":true})",
                                     unlocked, err));
    assert(unlocked.count(501) == 1 && unlocked.count(502) == 0);

    std::filesystem::remove_all(tmp_dir, ec);
    std::printf("ra_test: all assertions passed.\n");
    return 0;
}
