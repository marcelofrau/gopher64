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
    std::string title;  // file name without extension, UTF-8
    std::string path;   // absolute path, UTF-8
};

class Library {
public:
    explicit Library(std::filesystem::path local_root);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    void add_folder(const std::string& folder);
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
    enum class Kind { Drive, Folder, Rom };
    Kind kind;
    std::string name;  // UTF-8, as shown
    std::string path;  // absolute, UTF-8
};
// Drives the app can enumerate (A: to Z:), e.g. "E:\".
std::vector<DirEntry> list_drives();
// Sub-folders, then ROM files (.z64 .n64 .v64 .zip .7z), each sorted by name. Sets ok to false
// when the folder cannot be opened (missing broadFileSystemAccess, unplugged drive...).
std::vector<DirEntry> list_directory(const std::string& folder, bool& ok);
bool is_archive(const std::string& path);

// Copies `source` next to the staging ROM, keeping its extension (the core picks the zip/7z
// loader from the extension). Returns the staged path, or an empty string and sets `error`.
std::string stage_rom(const std::filesystem::path& local_root, const std::string& source, std::string& error);

std::wstring widen(const std::string& text);
std::string narrow(const std::wstring& text);

}  // namespace g64shell
