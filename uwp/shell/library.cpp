// Port-owned (P5 shell). See library.h.
#include "library.h"

#include <windows.h>
#include <fileapifromapp.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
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
    return ext == L".z64" || ext == L".n64" || ext == L".v64" || ext == L".bin" || ext == L".zip" || ext == L".7z";
}

std::string region_from_filename(const std::string& title) {
    if (title.find("(USA") != std::string::npos || title.find("(U)") != std::string::npos ||
        title.find(", USA)") != std::string::npos) {
        return "USA";
    }
    if (title.find("(Europe") != std::string::npos || title.find("(E)") != std::string::npos ||
        title.find(", Europe)") != std::string::npos) {
        return "Europe";
    }
    if (title.find("(Japan") != std::string::npos || title.find("(J)") != std::string::npos) {
        return "Japan";
    }
    if (title.find("(Australia") != std::string::npos) {
        return "Australia";
    }
    return {};
}

bool is_image_ext(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp";
}

bool is_gb_rom_ext(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".gb" || ext == L".gbc";
}

bool is_gb_save_ext(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".sav" || ext == L".ram";
}

bool is_raw_n64_rom(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".z64" || ext == L".n64" || ext == L".v64" || ext == L".bin";
}

void read_rom_header(const std::wstring& path, Game& game) {
    HANDLE file = CreateFile2FromAppW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    uint8_t header[64] = {};
    DWORD bytes = 0;
    const BOOL ok = ReadFile(file, header, sizeof(header), &bytes, nullptr);
    CloseHandle(file);
    if (ok && bytes >= 64) {
        parse_n64_header(header, bytes, game.cart_id, game.region, game.internal_name, &game.crc);
    }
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
            Game game;
            game.title = narrow(name.substr(0, name.find_last_of(L'.')));
            game.path = narrow(path);
            if (is_raw_n64_rom(name)) read_rom_header(path, game);
            if (game.region.empty()) game.region = region_from_filename(game.title);
            out.push_back(std::move(game));
        }
    } while (!stop.load() && FindNextFileW(find, &data));
    FindClose(find);
}

}  // namespace

bool parse_n64_header(const uint8_t* data, size_t size, std::string& cart_id, std::string& region,
                      std::string& internal_name, std::string* crc) {
    cart_id.clear();
    region.clear();
    internal_name.clear();
    if (crc) crc->clear();
    if (!data || size < 64) return false;

    uint8_t buf[64];
    std::memcpy(buf, data, 64);

    if (buf[0] == 0x80 && buf[1] == 0x37 && buf[2] == 0x12 && buf[3] == 0x40) {
        // Big-endian (.z64), already normalized.
    } else if (buf[0] == 0x37 && buf[1] == 0x80 && buf[2] == 0x40 && buf[3] == 0x12) {
        // Byte-swapped (.v64): swap each 16-bit pair.
        for (size_t i = 0; i < 64; i += 2) std::swap(buf[i], buf[i + 1]);
    } else if (buf[0] == 0x40 && buf[1] == 0x12 && buf[2] == 0x37 && buf[3] == 0x80) {
        // Little-endian (.n64): reverse each 32-bit word.
        for (size_t i = 0; i < 64; i += 4) {
            std::swap(buf[i], buf[i + 3]);
            std::swap(buf[i + 1], buf[i + 2]);
        }
    } else {
        return false;
    }

    // CRC key matching src/ui/storage.rs::get_game_crc: "{CRC1:08X}-{CRC2:08X}-C:{COUNTRY:02X}".
    if (crc) {
        const uint32_t crc1 = (static_cast<uint32_t>(buf[0x10]) << 24) | (static_cast<uint32_t>(buf[0x11]) << 16) |
                              (static_cast<uint32_t>(buf[0x12]) << 8) | static_cast<uint32_t>(buf[0x13]);
        const uint32_t crc2 = (static_cast<uint32_t>(buf[0x14]) << 24) | (static_cast<uint32_t>(buf[0x15]) << 16) |
                              (static_cast<uint32_t>(buf[0x16]) << 8) | static_cast<uint32_t>(buf[0x17]);
        char crc_buf[32];
        std::snprintf(crc_buf, sizeof(crc_buf), "%08X-%08X-C:%02X", crc1, crc2, buf[0x3E]);
        *crc = crc_buf;
    }

    // Internal title: offsets 0x20..0x33 (20 bytes).
    for (size_t i = 0x20; i < 0x34; ++i) {
        const unsigned char c = buf[i];
        if (c == 0) break;
        if (c >= 0x20 && c <= 0x7E) internal_name.push_back(static_cast<char>(c));
    }
    while (!internal_name.empty() && internal_name.back() == ' ') internal_name.pop_back();
    while (!internal_name.empty() && internal_name.front() == ' ') internal_name.erase(internal_name.begin());

    // Cart ID: offsets 0x3B..0x3E (4 bytes, e.g. "NSME").
    bool id_ok = true;
    for (size_t i = 0x3B; i < 0x3F; ++i) {
        if (!std::isalnum(buf[i])) {
            id_ok = false;
            break;
        }
    }
    if (id_ok) {
        cart_id.assign(reinterpret_cast<const char*>(buf + 0x3B), 4);
        switch (static_cast<char>(std::toupper(static_cast<unsigned char>(cart_id[3])))) {
        case 'E':
        case 'A': region = "USA"; break;
        case 'J': region = "Japan"; break;
        case 'U': region = "Australia"; break;
        case 'P':
        case 'D':
        case 'F':
        case 'I':
        case 'S':
        case 'X':
        case 'Y': region = "Europe"; break;
        default: break;
        }
    }
    return true;
}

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

void Library::remove_folder(const std::string& folder) {
    auto it = std::find(folders_.begin(), folders_.end(), folder);
    if (it == folders_.end()) return;
    folders_.erase(it);
    std::ofstream file(folders_file_, std::ios::trunc);
    for (const auto& entry : folders_) file << entry << '\n';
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

bool is_archive(const std::string& path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".zip" || ext == ".7z";
}

bool is_image(const std::string& path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp";
}

std::vector<DirEntry> list_drives() {
    std::vector<DirEntry> drives;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        const std::wstring root = std::wstring(1, static_cast<wchar_t>(L'A' + i)) + L":\\";
        // Probe: on UWP a drive is only useful if the brokered API can list it.
        WIN32_FIND_DATAW data;
        HANDLE find = FindFirstFileExFromAppW((root + L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
        if (find == INVALID_HANDLE_VALUE) continue;
        FindClose(find);
        drives.push_back({DirEntry::Kind::Drive, narrow(root), narrow(root)});
    }
    return drives;
}

std::vector<DirEntry> list_directory(const std::string& folder, bool& ok, BrowseFilter filter) {
    // shortcut: lists synchronously on the UI thread; move to a worker (like Library) if huge
    // folders on slow USB drives stall the shell.
    std::vector<DirEntry> folders, files;
    std::wstring base = widen(folder);
    if (!base.empty() && base.back() == L'\\') base.pop_back();
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExFromAppW((base + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                                          FIND_FIRST_EX_LARGE_FETCH);
    ok = find != INVALID_HANDLE_VALUE;
    if (!ok) return {};
    do {
        const std::wstring name = data.cFileName;
        if (name == L"." || name == L".." || (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
        const std::string path = narrow(base + L"\\" + name);
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) folders.push_back({DirEntry::Kind::Folder, narrow(name), path});
        else if (filter == BrowseFilter::Roms && is_rom(name)) files.push_back({DirEntry::Kind::Rom, narrow(name), path});
        else if (filter == BrowseFilter::Images && is_image_ext(name)) files.push_back({DirEntry::Kind::Image, narrow(name), path});
        else if (filter == BrowseFilter::GameBoyRom && is_gb_rom_ext(name)) files.push_back({DirEntry::Kind::File, narrow(name), path});
        else if (filter == BrowseFilter::GameBoySave && is_gb_save_ext(name)) files.push_back({DirEntry::Kind::File, narrow(name), path});
    } while (FindNextFileW(find, &data));
    FindClose(find);
    auto by_name = [](const DirEntry& a, const DirEntry& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; };
    std::sort(folders.begin(), folders.end(), by_name);
    std::sort(files.begin(), files.end(), by_name);
    folders.insert(folders.end(), files.begin(), files.end());
    return folders;
}

std::string stage_rom(const std::filesystem::path& local_root, const std::string& source, std::string& error) {
    const std::filesystem::path source_path = widen(source);
    const auto folder = local_root / L"gopher64-staging";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    const auto destination = folder / (L"gopher64-staged" + source_path.extension().wstring());
    // Clear ReadOnly on any previous staged copy (CopyFileFromAppW preserves ReadOnly from source ROMs,
    // which otherwise causes ERROR_ACCESS_DENIED (5) on every subsequent launch with the same extension).
    SetFileAttributesW(destination.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!CopyFileFromAppW(source_path.c_str(), destination.c_str(), FALSE)) {
        error = "Cannot copy the ROM (Windows error " + std::to_string(GetLastError()) + ").";
        return {};
    }
    SetFileAttributesW(destination.c_str(), FILE_ATTRIBUTE_NORMAL);
    return narrow(destination.wstring());
}

std::string stage_transfer_pak_file(const std::filesystem::path& local_root, int player, bool is_ram,
                                    const std::string& source, std::string& error) {
    const std::filesystem::path source_path = widen(source);
    const auto folder = local_root / L"transfer-pak";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    const std::wstring ext = source_path.extension().wstring();
    const std::wstring name =
        L"p" + std::to_wstring(player + 1) + (is_ram ? L"_save" : L"_rom") + (ext.empty() ? (is_ram ? L".sav" : L".gb") : ext);
    const auto destination = folder / name;
    SetFileAttributesW(destination.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!CopyFileFromAppW(source_path.c_str(), destination.c_str(), FALSE)) {
        error = "Cannot copy Transfer Pak file (Windows error " + std::to_string(GetLastError()) + ").";
        return {};
    }
    SetFileAttributesW(destination.c_str(), FILE_ATTRIBUTE_NORMAL);
    return narrow(destination.wstring());
}

}  // namespace g64shell
