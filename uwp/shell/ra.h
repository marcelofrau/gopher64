#pragma once
// Port-owned (P5 shell): RetroAchievements account/config sync (sharing LocalState\config\retroachievements.json
// with src/retroachievements.rs), N64 ROM MD5 hashing, per-game trophy & unlock fetching, and badge icon cache.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "library.h"

namespace g64shell {

// Exact mirror of Rust `RAConfig` in `src/retroachievements.rs` (`LocalState\config\retroachievements.json`).
struct RASettings {
    std::string username;
    std::string token;
    bool enabled = false;
    bool hardcore = true;
    bool challenge = true;
    bool leaderboard = true;
    bool rich_presence = false;
};

struct RAUserProfile {
    bool logged_in = false;
    bool logging_in = false;
    std::string username;
    std::string display_name;
    uint32_t score = 0;
    uint32_t score_softcore = 0;
    uint32_t unread_messages = 0;
    std::string avatar_url;
    std::string status_message;  // visible status or server error
};

enum class RAAchievementType : uint8_t { Standard = 0, Missable = 1, Progression = 2, Win = 3 };

struct RAAchievement {
    uint32_t id = 0;
    uint32_t points = 0;
    std::string title;
    std::string description;
    std::string author;
    std::string badge_name;
    std::string badge_url;
    std::string badge_locked_url;
    RAAchievementType type = RAAchievementType::Standard;
    float rarity = 100.0f;
    float rarity_hardcore = 100.0f;
    bool unlocked_casual = false;
    bool unlocked_hardcore = false;

    bool unlocked() const { return unlocked_casual || unlocked_hardcore; }
};

struct RAGameData {
    enum class Status : uint8_t { Unknown = 0, Checking, NoSet, Ready, Error };
    Status status = Status::Unknown;
    std::string rom_md5;
    uint32_t game_id = 0;
    std::string title;
    std::string badge_name;
    std::string badge_url;
    std::string error;
    std::vector<RAAchievement> achievements;

    uint32_t total_count() const { return static_cast<uint32_t>(achievements.size()); }
    uint32_t unlocked_count() const {
        uint32_t n = 0;
        for (const auto& a : achievements) {
            if (a.unlocked()) ++n;
        }
        return n;
    }
    uint32_t hardcore_count() const {
        uint32_t n = 0;
        for (const auto& a : achievements) {
            if (a.unlocked_hardcore) ++n;
        }
        return n;
    }
    uint32_t total_points() const {
        uint32_t pts = 0;
        for (const auto& a : achievements) pts += a.points;
        return pts;
    }
    uint32_t unlocked_points() const {
        uint32_t pts = 0;
        for (const auto& a : achievements) {
            if (a.unlocked()) pts += a.points;
        }
        return pts;
    }
};

// Pure helpers (unit-tested in uwp/shell/tests/ra_test.cpp).
std::string md5_hex(const uint8_t* data, size_t size);
std::string hash_n64_rom_bytes(const uint8_t* data, size_t size);
bool load_ra_settings_file(const std::filesystem::path& config_file, RASettings& out);
bool save_ra_settings_file(const std::filesystem::path& config_file, const RASettings& settings);

bool parse_ra_login_response(const std::string& json, std::string& user_out, std::string& token_out,
                             uint32_t& score_out, uint32_t& softcore_out, uint32_t& messages_out,
                             std::string& avatar_url_out, std::string& error_out);
bool parse_ra_gameid_response(const std::string& json, uint32_t& game_id_out, std::string& error_out);
bool parse_ra_patch_response(const std::string& json, RAGameData& out, std::string& error_out);
bool parse_ra_unlocks_response(const std::string& json, std::set<uint32_t>& ids_out, std::string& error_out);

class RetroAchievementsStore {
public:
    RetroAchievementsStore(std::filesystem::path local_root, std::string user_agent, bool enable_network = true);
    ~RetroAchievementsStore();
    RetroAchievementsStore(const RetroAchievementsStore&) = delete;
    RetroAchievementsStore& operator=(const RetroAchievementsStore&) = delete;

    RASettings settings() const;
    RAUserProfile profile() const;

    // Updates toggles (enabled, hardcore, challenge, leaderboard) and persists to config/retroachievements.json.
    void set_toggles(bool enabled, bool hardcore, bool challenge, bool leaderboard);

    // Starts async password login (persists username + token on success; never writes password to disk).
    void login_with_password(const std::string& username, const std::string& password);
    void logout();

    // Returns current cached or in-progress achievement state for `game`.
    RAGameData get_game(const Game& game) const;

    // Queues ROM hashing + RetroAchievements game/unlock query in LIFO order.
    void request_game(const Game& game, bool force = false);
    bool is_busy_for(const Game& game) const;
    size_t pending_count() const;

    // Resolves a cached badge/avatar PNG on disk, or queues a background download and returns empty.
    std::filesystem::path resolve_or_queue_badge(const std::string& badge_key, const std::string& url);

    // Deterministic seeding for offline tests and shell_preview captures.
    void seed_preview_data(const RAUserProfile& user, const Game& game, const RAGameData& data);

    uint64_t generation() const { return generation_.load(); }
    std::vector<std::string> take_updated_badge_keys();

private:
    struct AuthJob {
        std::string username;
        std::string password;
        std::string token;
    };
    struct GameJob {
        Game game;
        bool force = false;
    };
    struct BadgeJob {
        std::string key;
        std::string url;
    };
    struct CachedRomHash {
        uint64_t file_size = 0;
        std::string md5;
    };

    void load_cache_from_disk();
    void save_cache_to_disk_locked() const;
    std::string compute_or_get_rom_md5(const Game& game, void* temp_slot);
    void api_worker_loop();
    void badge_worker_loop(int worker_idx);
    void clear_unlock_cache_locked();
    void run_auth_job(const AuthJob& job, void* http_client);
    void run_game_job(const GameJob& job, void* http_client, int worker_slot);
    void run_badge_job(const BadgeJob& job, void* http_client);

    std::filesystem::path local_root_;
    std::filesystem::path config_file_;
    std::filesystem::path cache_dir_;
    std::filesystem::path badges_dir_;
    std::filesystem::path cache_file_;
    std::string user_agent_;
    bool enable_network_ = true;

    mutable std::mutex mutex_;
    RASettings settings_;
    RAUserProfile profile_;
    std::map<std::string, CachedRomHash> rom_hashes_;  // game.path -> {size, md5}
    std::map<std::string, RAGameData> games_by_path_;  // game.path -> RAGameData
    std::set<std::string> refreshed_paths_this_session_;

    std::optional<AuthJob> pending_auth_;
    bool auth_active_ = false;
    std::vector<GameJob> game_queue_;  // LIFO
    std::set<std::string> queued_paths_;
    std::set<std::string> active_paths_;

    std::vector<BadgeJob> badge_queue_;  // LIFO
    std::set<std::string> queued_badges_;
    std::set<std::string> active_badges_;
    std::set<std::string> failed_badges_;
    std::vector<std::string> updated_badge_keys_;

    std::condition_variable api_cv_;
    std::condition_variable badge_cv_;
    std::vector<std::thread> api_workers_;
    std::vector<std::thread> badge_workers_;
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> generation_{0};
};

}  // namespace g64shell
