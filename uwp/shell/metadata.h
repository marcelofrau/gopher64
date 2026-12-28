#pragma once
// Port-owned (P5 shell): per-game metadata store (players, rating, description, custom cover) and
// keyless background scraper (Libretro Thumbnails CDN + Wikipedia API via WinRT HttpClient).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "library.h"

namespace g64shell {

struct GameMetadata {
    std::string key;
    std::string display_title;
    std::string description;
    std::string release_year;  // e.g. "1996", or empty
    std::string genre;         // e.g. "Platform", or empty
    std::string developer;     // e.g. "Nintendo EAD", or empty
    int players = 0;           // 0 = unknown, 1..4
    int rating = 0;            // 0 = unrated, 1..10 (half-star steps: 1 = 0.5/5 .. 10 = 5.0/5)
    std::string custom_cover;  // file name inside LocalState/covers/, or empty
    bool scraped = false;
    bool user_edited = false;
};

// Pure helpers (unit-tested in uwp/shell/tests/).
std::string metadata_key(const Game& game);
std::string sanitize_filename(const std::string& name);
std::string clean_game_title(const std::string& raw);
std::string url_encode(const std::string& text);
// The Libretro cover for this title, first in the region of the ROM. Empty when there is none.
std::string find_boxart_name(const Game& game);
// True when a file of this size is another cover of the same game.
bool is_wrong_boxart(const Game& game, uint64_t file_size);
bool is_n64_game_article(const std::string& extract, const std::string& wikitext);
std::string extract_infobox_field(const std::string& wikitext, const std::string& field_name);
int guess_players_from_text(const std::string& text);
int guess_players_from_wikitext(const std::string& wikitext, const std::string& extract);
int guess_rating_from_wikitext(const std::string& wikitext);
std::string guess_year_from_wikitext(const std::string& wikitext, const std::string& extract);
std::string guess_genre_from_wikitext(const std::string& wikitext);
std::string guess_developer_from_wikitext(const std::string& wikitext);
std::string wikipedia_article_title(const std::string& raw_title);

// Minimal JSON helpers for LocalState/shell-metadata.json and Wikipedia API responses.
std::string json_escape(const std::string& text);
bool parse_wikipedia_response(const std::string& json, std::string& article_title, std::string& extract,
                              std::string& thumbnail_url, std::string* wikitext = nullptr);
bool parse_wikipedia_best_n64_page(const std::string& json, std::string& article_title, std::string& extract,
                                   std::string& thumbnail_url, std::string* wikitext = nullptr);

class MetadataStore {
public:
    explicit MetadataStore(std::filesystem::path local_root, bool enable_network = true);
    ~MetadataStore();
    MetadataStore(const MetadataStore&) = delete;
    MetadataStore& operator=(const MetadataStore&) = delete;

    GameMetadata get(const Game& game) const;
    void set_user_metadata(const Game& game, int players, int rating, const std::string& description);

    // Copies `source_image_path` into LocalState/covers/ so it persists if a USB drive is removed.
    bool set_custom_cover(const Game& game, const std::string& source_image_path, std::string& error);
    void clear_custom_cover(const Game& game);
    // Clears auto-downloaded covers & scraped flags (preserves user custom covers & user-edited metadata).
    void clear_auto_cache();

    // Resolves the best available cover image on disk (custom > key > title), or empty if none.
    std::filesystem::path find_cover_path(const Game& game) const;

    // Queues background scraping (LIFO so the focused tile wins). No-op when network is disabled.
    void request_scrape(const Game& game, bool force = false);
    bool is_scraping(const std::string& key) const;
    bool scraping_any() const;
    size_t pending_count() const;

    // Incremented whenever metadata or cover files change.
    uint64_t generation() const { return generation_.load(); }
    // Drains keys whose covers changed since last call (so Shell only reloads those textures).
    std::vector<std::string> take_updated_cover_keys();

private:
    struct ScrapeJob {
        Game game;
        bool force = false;
    };

    void load_from_disk();
    void save_to_disk_locked() const;
    std::filesystem::path find_cover_locked(const Game& game) const;
    bool has_good_cover_locked(const Game& game) const;
    void worker_loop();
    void scrape_one(const ScrapeJob& job, void* http_client);

    std::filesystem::path local_root_;
    std::filesystem::path covers_dir_;
    std::filesystem::path store_file_;
    bool enable_network_ = true;

    mutable std::mutex mutex_;
    std::map<std::string, GameMetadata> entries_;
    std::vector<ScrapeJob> queue_;  // LIFO stack
    std::set<std::string> queued_keys_;
    std::set<std::string> attempted_keys_;  // per-session guard so missing covers retry on next launch
    std::vector<std::string> updated_cover_keys_;
    std::set<std::string> active_keys_;
    std::condition_variable cv_;
    std::vector<std::thread> workers_;
    std::mutex wiki_mutex_;  // serializes & paces Wikipedia API requests to avoid HTTP 429
    std::chrono::steady_clock::time_point last_wiki_request_{};
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> generation_{0};
};

}  // namespace g64shell
