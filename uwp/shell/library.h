#pragma once
// Port-owned (P5 shell): ROM folders chosen by the user, scanned on a background thread with the
// brokered ...FromApp Win32 calls (plain CreateFileW is denied outside the package on UWP).

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace g64shell {

struct Game {
    std::string title;          // file name without extension, UTF-8
    std::string path;           // absolute path, UTF-8
    std::string cart_id;        // 4-char N64 header game code (e.g. "NSME"), empty if unavailable
    std::string region;         // derived from cart_id[3] ("USA", "Europe", "Japan", "Australia"), or empty
    std::string internal_name;  // 20-char N64 header internal title, trimmed
    std::string crc;            // "{CRC1:08X}-{CRC2:08X}-C:{COUNTRY:02X}", empty for archives until probed
};

// Parses a 64-byte N64 ROM header (.z64, .v64, .n64) and extracts cart_id, region, internal_name, and optional crc.
bool parse_n64_header(const uint8_t* data, size_t size, std::string& cart_id, std::string& region,
                      std::string& internal_name, std::string* crc = nullptr);

class Library {
public:
    explicit Library(std::filesystem::path local_root);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    void add_folder(const std::string& folder);
    void remove_folder(const std::string& folder);
    std::vector<std::string> folders() const { return folders_; }
    void rescan();
    bool scanning() const { return scanning_.load(); }
    // Copies the game list when it changed since `generation`; returns the current generation.
    uint64_t snapshot(uint64_t generation, std::vector<Game>& games) const;

private:
    void join();
    std::filesystem::path folders_file_;
    std::vector<std::string> folders_;
    mutable std::mutex mutex_;
    std::vector<Game> games_;
    uint64_t generation_ = 0;
    std::thread worker_;
    std::atomic<bool> scanning_{false};
    std::atomic<bool> stop_{false};
};

struct DirEntry {
    enum class Kind { Drive, Folder, Rom, Image, File };
    Kind kind;
    std::string name;  // UTF-8, as shown
    std::string path;  // absolute, UTF-8
};
enum class BrowseFilter { Roms, Images, GameBoyRom, GameBoySave };
// Drives the app can enumerate (A: to Z:), e.g. "E:\".
std::vector<DirEntry> list_drives();
// Sub-folders, then matching files (ROMs, cover images, or Game Boy files), each sorted by name. Sets ok to false
// when the folder cannot be opened (missing broadFileSystemAccess, unplugged drive...).
std::vector<DirEntry> list_directory(const std::string& folder, bool& ok, BrowseFilter filter = BrowseFilter::Roms);
bool is_archive(const std::string& path);
bool is_image(const std::string& path);

// Copies `source` next to the staging ROM, keeping its extension (the core picks the zip/7z
// loader from the extension). Returns the staged path, or an empty string and sets `error`.
std::string stage_rom(const std::filesystem::path& local_root, const std::string& source, std::string& error);
// Copies a Game Boy ROM or save into LocalState\transfer-pak\ so the Rust core can open it on UWP.
std::string stage_transfer_pak_file(const std::filesystem::path& local_root, int player, bool is_ram,
                                    const std::string& source, std::string& error);

std::wstring widen(const std::string& text);
std::string narrow(const std::wstring& text);

}  // namespace g64shell
