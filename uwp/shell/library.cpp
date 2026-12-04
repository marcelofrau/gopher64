// Port-owned (P5 shell). See library.h.
#include "library.h"

#include <windows.h>
#include <fileapifromapp.h>

#include <algorithm>
#include <cwctype>
#include <fstream>

namespace g64shell {
namespace {

constexpr int kMaxDepth = 4;

bool is_rom(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".z64" || ext == L".n64" || ext == L".v64" || ext == L".zip" || ext == L".7z";
}

void scan(const std::wstring& folder, int depth, const std::atomic<bool>& stop, std::vector<Game>& out) {
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExFromAppW((folder + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch,
                                          nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = data.cFileName;
        if (name == L"." || name == L"..") continue;
        const std::wstring path = folder + L"\\" + name;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < kMaxDepth) scan(path, depth + 1, stop, out);
        } else if (is_rom(name)) {
            out.push_back({narrow(name.substr(0, name.find_last_of(L'.'))), narrow(path)});
        }
    } while (!stop.load() && FindNextFileW(find, &data));
    FindClose(find);
}

}  // namespace

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
    return result;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
    return result;
}

Library::Library(std::filesystem::path local_root) : folders_file_(local_root / L"shell-library.txt") {
    std::ifstream file(folders_file_);
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) folders_.push_back(line);
    }
    rescan();
}

Library::~Library() { join(); }

void Library::join() {
    stop_ = true;
    if (worker_.joinable()) worker_.join();
    stop_ = false;
}

void Library::add_folder(const std::string& folder) {
    if (std::find(folders_.begin(), folders_.end(), folder) == folders_.end()) {
        folders_.push_back(folder);
        std::ofstream file(folders_file_, std::ios::trunc);
        for (const auto& entry : folders_) file << entry << '\n';
    }
    rescan();
}

void Library::rescan() {
    join();
    scanning_ = true;
    // shortcut: rescans every folder on each start and add; cache the list (Ymir's
    // shell_library.toml) if scanning large USB drives turns out slow on the console.
    worker_ = std::thread([this, folders = folders_] {
        std::vector<Game> found;
        for (const auto& folder : folders) scan(widen(folder), 0, stop_, found);
        std::sort(found.begin(), found.end(), [](const Game& a, const Game& b) { return _stricmp(a.title.c_str(), b.title.c_str()) < 0; });
        {
            std::lock_guard<std::mutex> lock(mutex_);
            games_ = std::move(found);
            ++generation_;
        }
        scanning_ = false;
    });
}

uint64_t Library::snapshot(uint64_t generation, std::vector<Game>& games) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation != generation_) games = games_;
    return generation_;
}

std::string stage_rom(const std::filesystem::path& local_root, const std::string& source, std::string& error) {
    const std::filesystem::path source_path = widen(source);
    const auto folder = local_root / L"gopher64-staging";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    const auto destination = folder / (L"gopher64-staged" + source_path.extension().wstring());
    if (!CopyFileFromAppW(source_path.c_str(), destination.c_str(), FALSE)) {
        error = "Cannot copy the ROM (Windows error " + std::to_string(GetLastError()) + ").";
        return {};
    }
    return narrow(destination.wstring());
}

}  // namespace g64shell
