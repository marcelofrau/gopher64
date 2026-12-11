#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <windows.h>
#include <ppltasks.h>
#include <share.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <utility>
#include <mutex>
#include <sstream>
#include <string>

#include "host_log.h"
#include "probe_server.h"
#include "../shell/shell.h"

int g64_dozen_probe(void (*log)(const char*), bool enable_8bit, void* core_window);
#include <vector>

extern "C" void gopher64_uwp_set_root(const char* root);
extern "C" void gopher64_uwp_set_log_callback(void (*callback)(const char*));
extern "C" int gopher64_uwp_main(int argc, char** argv);
extern "C" bool gopher64_uwp_has_resume();
extern "C" bool gopher64_uwp_request_resume();
extern "C" void gopher64_uwp_clear_resume();

namespace {
std::mutex log_mutex; // guards last_rust_error
std::string last_rust_error;

void log(const std::string& message) { host_log("host", message); }

void rust_log(const char* message) noexcept {
    try {
        std::istringstream lines(message ? message : "(null)");
        std::string line;
        while (std::getline(lines, line)) {
            if (line.rfind("error running game: ", 0) == 0) {
                std::lock_guard<std::mutex> lock(log_mutex);
                last_rust_error = line.substr(20);
            }
            host_log("rust", line);
        }
    } catch (...) {
        OutputDebugStringA("[gopher64] failed to write a Rust log message\n");
    }
}

void close_log() {
    probe_server_stop();
    gopher64_uwp_set_log_callback(nullptr);
    host_log_close();
}

std::string utf8(const std::wstring& text) {
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                   nullptr, 0, nullptr, nullptr);
    if (!size) return {};
    std::string result(size, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                             result.data(), size, nullptr, nullptr)) return {};
    return result;
}

struct PickerState {
    std::mutex mutex;
    bool pending = false;
    bool done = false;
    bool is_cover = false;
    std::string path;
    std::string error;
    std::string progress;
};

void choose_file(const std::shared_ptr<PickerState>& state, bool for_cover) {
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->pending) return;
        state->pending = true;
        state->done = false;
        state->is_cover = for_cover;
        state->path.clear();
        state->error.clear();
        state->progress.clear();
    }
    try {
        auto picker = ref new Windows::Storage::Pickers::FileOpenPicker();
        if (for_cover) {
            for (auto extension : {L".png", L".jpg", L".jpeg", L".bmp"}) {
                picker->FileTypeFilter->Append(ref new Platform::String(extension));
            }
        } else {
            for (auto extension : {L".n64", L".v64", L".z64", L".bin", L".zip", L".7z"}) {
                picker->FileTypeFilter->Append(ref new Platform::String(extension));
            }
        }
        concurrency::create_task(picker->PickSingleFileAsync()).then(
            [state, for_cover](Windows::Storage::StorageFile^ file) -> concurrency::task<Windows::Storage::StorageFile^> {
                if (!file) return concurrency::task_from_result<Windows::Storage::StorageFile^>(nullptr);
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    state->progress = for_cover ? "Copying selected cover image..."
                                                : "Copying selected ROM to the app staging file...";
                }
                auto root = Windows::Storage::ApplicationData::Current->LocalFolder;
                return concurrency::create_task(root->CreateFolderAsync(
                    L"gopher64-staging", Windows::Storage::CreationCollisionOption::OpenIfExists)).then(
                    [file, for_cover](Windows::Storage::StorageFolder^ folder) -> concurrency::task<Windows::Storage::StorageFile^> {
                        // Keep the extension: the core picks the zip/7z loader (and cover loader picks format) from it.
                        auto name = ref new Platform::String(for_cover ? L"picked-cover" : L"gopher64-staged") + file->FileType;
                        auto destination = std::filesystem::path(folder->Path->Data()) / name->Data();
                        if (_wcsicmp(file->Path->Data(), destination.c_str()) == 0)
                            return concurrency::task_from_result(file);
                        return concurrency::create_task(file->CopyAsync(
                            folder, name, Windows::Storage::NameCollisionOption::ReplaceExisting));
                    });
            }).then(
            [state](concurrency::task<Windows::Storage::StorageFile^> result) {
                std::string path;
                std::string error;
                try {
                    auto file = result.get();
                    if (file) {
                        auto value = file->Path;
                        path = utf8(std::wstring(value->Data(), value->Length()));
                        if (path.empty()) error = "The selected file has no usable path.";
                    }
                } catch (Platform::Exception^ exception) {
                    auto message = exception->Message;
                    error = utf8(std::wstring(message->Data(), message->Length()));
                    if (error.empty()) error = "Windows could not complete the file picker.";
                } catch (const std::exception& exception) {
                    error = exception.what();
                }
                std::lock_guard<std::mutex> lock(state->mutex);
                state->path = std::move(path);
                state->error = std::move(error);
                state->pending = false;
                state->done = true;
            }, concurrency::task_continuation_context::use_current());
    } catch (Platform::Exception^ exception) {
        auto message = exception->Message;
        std::lock_guard<std::mutex> lock(state->mutex);
        state->error = utf8(std::wstring(message->Data(), message->Length()));
        if (state->error.empty()) state->error = "Windows could not open the file picker.";
        state->pending = false;
        state->done = true;
    }
}

int run_rust(const std::string& rom) {
    {
        std::lock_guard<std::mutex> lock(log_mutex);
        last_rust_error.clear();
    }
    std::vector<char> game(rom.begin(), rom.end());
    game.push_back('\0');
    char executable[] = "gopher64";
    char* args[] = {executable, game.data()};
    log("Calling Rust with ROM: " + rom);
    const int result = gopher64_uwp_main(2, args);
    log("Rust returned " + std::to_string(result));
    return result;
}

std::string run_probe(const std::filesystem::path& root) {
    const auto missing = root / L"__gopher64_p2_probe__" / L"missing.n64";
    std::error_code error;
    if (std::filesystem::exists(missing, error) || error) {
        return "Cannot safely run probe: test path exists or cannot be checked.";
    }
    const int result = run_rust(utf8(missing.wstring()));
    return "Rust probe returned " + std::to_string(result) + " (expected 1: ROM not found).";
}

bool run_jit_smoke() {
    // shortcut: fixed x64 arithmetic only; a guest-instruction emitter belongs to step 1b.
    constexpr unsigned char code[] = {0x8B, 0xC1, 0x83, 0xC0, 0x2A, 0xC3}; // mov eax, ecx; add eax, 42; ret
    void* memory = VirtualAllocFromApp(nullptr, sizeof(code), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!memory) {
        log("jit-smoke: FAIL step=VirtualAllocFromApp gle=" + std::to_string(GetLastError()));
        return false;
    }

    std::memcpy(memory, code, sizeof(code));
    ULONG old_protection = 0;
    const char* failed_step = nullptr;
    DWORD error = 0;
    int result = 0;
    if (!VirtualProtectFromApp(memory, sizeof(code), PAGE_EXECUTE_READ, &old_protection)) {
        failed_step = "VirtualProtectFromApp";
        error = GetLastError();
    } else if (old_protection != PAGE_READWRITE) {
        failed_step = "old protection";
        error = old_protection;
    } else if (!FlushInstructionCache(GetCurrentProcess(), memory, sizeof(code))) {
        failed_step = "FlushInstructionCache";
        error = GetLastError();
    } else {
        using JitFunction = int (*)(int);
        result = reinterpret_cast<JitFunction>(memory)(100);
        if (result != 142) failed_step = "result";
    }

    const bool freed = VirtualFree(memory, 0, MEM_RELEASE) != 0;
    const DWORD free_error = freed ? 0 : GetLastError();
    if (failed_step) {
        log("jit-smoke: FAIL step=" + std::string(failed_step) + " error=" + std::to_string(error) +
            " ret=" + std::to_string(result));
    }
    if (!freed) log("jit-smoke: FAIL step=VirtualFree gle=" + std::to_string(free_error));
    if (failed_step || !freed) return false;
    log("jit-smoke: PASS (ret=142)");
    return true;
}
}

int main(int, char**) {
    std::wstring root;
    try {
        auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path;
        root.assign(path->Data(), path->Length());
    } catch (Platform::Exception^ error) {
        OutputDebugStringW(error->Message->Data());
        return 1;
    }
    const auto root_utf8 = utf8(root);
    if (root_utf8.empty()) {
        OutputDebugStringA("Gopher64: could not convert LocalState path to UTF-8\n");
        return 1;
    }
    const auto root_path = std::filesystem::path(root);
    const bool log_file_open = host_log_open(root);
    log("Starting Gopher64 UWP; LocalState: " + root_utf8);
    SetEnvironmentVariableW(L"G64_LOCALSTATE", root.c_str()); // where the VI probe writes its BMP dumps (D-07)
    // UWP-PORT: Mesa's only usable sink on a retail console is a file the app can read back;
    // Dozen diagnostics (G64-DZN-*) go there since the fork switched them to mesa_loge. (D-07)
    SetEnvironmentVariableW(L"MESA_LOG_FILE", (root + L"\\gopher64-mesa.log").c_str());
#ifdef _DEBUG
    const char* configuration = "Debug";
#else
    const char* configuration = "Release";
#endif
    std::string pkg_ver_str = "unknown";
    std::string dev_family_str = "unknown";
    try {
        auto version = Windows::ApplicationModel::Package::Current->Id->Version;
        auto family = Windows::System::Profile::AnalyticsInfo::VersionInfo->DeviceFamily;
        pkg_ver_str = std::to_string(version.Major) + "." + std::to_string(version.Minor) + "." +
                      std::to_string(version.Build) + "." + std::to_string(version.Revision);
        dev_family_str = utf8(std::wstring(family->Data(), family->Length()));
        log("package " + pkg_ver_str + "; device family " + dev_family_str + "; host build " + configuration);
        // shortcut: PC mimics the assumed Xbox D3D12 caps (D-07); confirm against Xbox G64-DZN-CAPS, env.txt DZN_DEBUG overrides
        if (std::wstring(family->Data(), family->Length()) != L"Windows.Xbox" &&
            SetEnvironmentVariableW(L"DZN_DEBUG", L"legacycaps"))
            log("PC parity: DZN_DEBUG=legacycaps (Dozen legacy barriers/casting/copy pitch)");
    } catch (Platform::Exception^) {
        log("package/device information unavailable");
    }
    {
        ProbeHostInfo pinfo;
        pinfo.local_state_dir = root;
        pinfo.package_version = pkg_ver_str;
        pinfo.device_family = dev_family_str;
        pinfo.configuration = configuration;
        pinfo.get_memory_usage = [](uint64_t* used, uint64_t* limit) {
            try {
                if (used) *used = Windows::System::MemoryManager::AppMemoryUsage;
                if (limit) *limit = Windows::System::MemoryManager::AppMemoryUsageLimit;
            } catch (Platform::Exception^) {}
        };
        probe_server_start(pinfo);
    }
    // UWP-PORT: per-run defaults so Xbox F5 runs need no env.txt; stale LocalState/env.txt is no
    // longer loaded (live HTTP /mode + GUI settings replaced it). (D-07)
    const struct { const wchar_t* name; const wchar_t* value; } g64_env_defaults[] = {
        { L"G64_UBERSHADER", L"0" },
    };
    for (const auto& def : g64_env_defaults) {
        wchar_t existing[8] = {};
        if (!GetEnvironmentVariableW(def.name, existing, ARRAYSIZE(existing)))
            SetEnvironmentVariableW(def.name, def.value);
    }
    gopher64_uwp_set_log_callback(rust_log);
    gopher64_uwp_set_root(root_utf8.c_str());

    std::error_code jit_error;
    if (std::filesystem::exists(root_path / L"jit-smoke.txt", jit_error)) {
        if (!run_jit_smoke()) {
            close_log();
            return 1;
        }
    } else if (jit_error) {
        log("jit-smoke: FAIL step=marker error=" + jit_error.message());
        close_log();
        return 1;
    }

    std::error_code probe_error;
    if (std::filesystem::exists(root_path / L"p3-dozen-probe.txt", probe_error)) {
        log("Dozen probe starting");
        std::ifstream marker(root_path / L"p3-dozen-probe.txt");
        std::string mode;
        marker >> mode;
        SDL_Window* window = nullptr;
        void* core_window = nullptr;
        if (mode == "surface") {
            if (!SDL_Init(SDL_INIT_VIDEO) || !(window = SDL_CreateWindow("Dozen surface probe", 640, 480, 0))) {
                log(std::string("Dozen surface probe SDL initialization failed: ") + SDL_GetError());
                SDL_Quit();
                close_log();
                return 1;
            }
            core_window = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WINRT_WINDOW_POINTER, nullptr);
            if (!core_window) {
                log("Dozen surface probe: SDL did not provide a CoreWindow");
                SDL_DestroyWindow(window);
                SDL_Quit();
                close_log();
                return 1;
            }
        }
        const int probe_result = g64_dozen_probe([](const char* message) { log(std::string("[dozen] ") + message); },
                                                 mode == "8bit" || mode == "surface", core_window);
        if (window) {
            SDL_DestroyWindow(window);
            SDL_Quit();
        }
        log("Dozen probe finished with code " + std::to_string(probe_result));
        close_log();
        return probe_result;
    }
    if (probe_error) log("Could not check Dozen probe marker: " + probe_error.message());

    std::string rom;
    const auto config_path = root_path / L"autoboot.txt";
    std::ifstream config(config_path, std::ios::binary);
    const bool config_open = config.is_open();
    if (config) {
        std::getline(config, rom);
        if (!rom.empty() && rom.back() == '\r') rom.pop_back();
        if (rom.compare(0, 3, "\xef\xbb\xbf") == 0) rom.erase(0, 3);
        config.close();
    }
    std::string status;
    std::error_code config_error;
    const bool config_exists = std::filesystem::exists(config_path, config_error);
    if (config_error) status = "Cannot check autoboot.txt: " + config_error.message();
    else if (config_exists && !config_open) status = "Cannot open autoboot.txt.";
    else if (config_open && rom.empty()) status = "autoboot.txt is empty.";
    bool autoboot = false;
    if (rom.find('\0') != std::string::npos) {
        status = "Autoboot path contains a null byte.";
    } else if (!rom.empty()) {
        std::error_code error;
        try {
            const auto rom_path = std::filesystem::u8path(rom);
            if (!rom_path.is_absolute()) {
                status = "Autoboot path must be absolute.";
            } else if (!std::filesystem::is_regular_file(rom_path, error)) {
                status = "Autoboot ROM is unavailable: " + rom;
                if (error) status += " (" + error.message() + ")";
            } else {
                autoboot = true;
                status = "Autoboot ROM found; starting after the first frame.";
            }
        } catch (const std::exception& exception) {
            status = std::string("Invalid ROM path: ") + exception.what();
        }
    }
    log(status);
    if (!log_file_open) status += " Host log file could not be opened; see debugger output.";

    int result = 0;
    bool after_game = false;
    std::string resumable_rom;
    std::wstring resumable_title;
    for (;;) {
        SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1");
        SDL_SetHint(SDL_HINT_WINRT_HANDLE_BACK_BUTTON, "1");
        if (!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_WGI, false)) {
            log("Input: Windows Gaming Input is disabled by an SDL hint override");
        }
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
            log(std::string("SDL_Init failed: ") + SDL_GetError());
            close_log();
            return 1;
        }
        SDL_Window* window = SDL_CreateWindow("Gopher64", 1280, 720, SDL_WINDOW_RESIZABLE);
        SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
        if (!window || !renderer) {
            log(std::string("SDL window/renderer failed: ") + SDL_GetError());
            if (renderer) SDL_DestroyRenderer(renderer);
            if (window) SDL_DestroyWindow(window);
            SDL_Quit();
            close_log();
            return 1;
        }
        log(std::string("SDL renderer: ") + SDL_GetRendererName(renderer));

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        // NoMouseCursorChange: SDL_SetCursor throws on Xbox (CoreWindow has no cursor resources).
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad |
                                      ImGuiConfigFlags_NoMouseCursorChange;
        ImGui::StyleColorsDark();
        const bool vsync = SDL_SetRenderVSync(renderer, 1);
        if (!vsync) log(std::string("SDL_SetRenderVSync failed: ") + SDL_GetError());
        const bool imgui_platform = ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
        const bool imgui_renderer = imgui_platform && ImGui_ImplSDLRenderer3_Init(renderer);
        if (!imgui_renderer) {
            log("ImGui initialization failed");
            if (imgui_platform) ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext();
            SDL_DestroyRenderer(renderer);
            SDL_DestroyWindow(window);
            SDL_Quit();
            close_log();
            return 1;
        }
        log("Status screen initialized");

        bool running = true;
        bool first_frame = true;
        bool launch = false;
        bool frontend_failed = false;
        bool probe_done = false;
        std::error_code probe_error;
        const bool auto_probe = !autoboot && std::filesystem::is_regular_file(root_path / L"p2-probe.txt", probe_error);
        std::error_code debug_error;
        std::error_code test_error;
        const bool auto_close_test = after_game && std::filesystem::is_regular_file(root_path / L"p2-rom-test.txt", test_error);
        const auto picker = std::make_shared<PickerState>();
        bool open_picker = false;
        bool open_cover_picker = false;
        std::string pending_launch;
        int launch_delay = 0; // frames to present the "Loading" status before the blocking copy
        g64shell::ShellOptions shell_options;
        shell_options.local_root = root_path;
        if (const char* base = SDL_GetBasePath()) shell_options.assets_root = std::filesystem::u8path(base) / L"shell";
        shell_options.version = "v" + pkg_ver_str + "-uwp";
        shell_options.intro = !after_game && !autoboot && !auto_probe;
        shell_options.can_resume = !resumable_rom.empty() && gopher64_uwp_has_resume();
        auto shell = std::make_unique<g64shell::Shell>(renderer, shell_options);
        if (!after_game && std::filesystem::is_regular_file(root_path / L"p2-debug-wait.txt", debug_error)) {
            log("Diagnostic mode: waiting 8 seconds for debugger attachment");
            SDL_Delay(8000);
        }
        log("Entering frontend loop");
        while (running) {
            SDL_Event event;
            int traced_events = 0;
            if (first_frame) log("First frame: polling events; window flags=" + std::to_string(SDL_GetWindowFlags(window)));
            while (SDL_PollEvent(&event)) {
                if (first_frame && traced_events++ < 8) log("First frame: SDL event " + std::to_string(event.type));
                ImGui_ImplSDL3_ProcessEvent(&event);
                if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
            }
            if (first_frame) log("First frame: beginning ImGui frame");
            ImGui_ImplSDLRenderer3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            if (first_frame) log("First frame: building shell");
            bool picker_pending;
            {
                std::lock_guard<std::mutex> lock(picker->mutex);
                picker_pending = picker->pending;
                if (!picker->progress.empty()) {
                    status = std::exchange(picker->progress, {});
                    log(status);
                }
                if (picker->done) {
                    picker->done = false;
                    if (picker->is_cover) {
                        if (!picker->error.empty()) status = "Cover picker failed: " + picker->error;
                        else if (picker->path.empty()) status = "No cover image selected.";
                        else {
                            shell->apply_picked_cover(picker->path);
                            status.clear();
                        }
                    } else {
                        if (!picker->error.empty()) status = "ROM picker failed: " + picker->error;
                        else if (picker->path.empty()) status = "No ROM selected. Select a ROM to try again.";
                        else {
                            gopher64_uwp_clear_resume();
                            resumable_rom.clear();
                            resumable_title.clear();
                            rom = picker->path;
                            autoboot = true;
                            status = "ROM copied to local staging; starting.";
                        }
                    }
                    log(status.empty() ? "Cover image applied" : status);
                }
            }
            const bool busy = picker_pending || autoboot || !pending_launch.empty();
            switch (shell->frame(status, busy)) {
            case g64shell::Action::OpenRom: open_picker = true; break;
            case g64shell::Action::PickCover: open_cover_picker = true; break;

            case g64shell::Action::Launch:
                gopher64_uwp_clear_resume();
                resumable_rom.clear();
                resumable_title.clear();
                pending_launch = shell->launch_path();
                launch_delay = 2;
                status = "Loading " + pending_launch + "...";
                log(status);
                break;
            case g64shell::Action::Resume:
                if (!resumable_rom.empty() && gopher64_uwp_request_resume()) {
                    if (!resumable_title.empty()) SetEnvironmentVariableW(L"G64_GAME_TITLE", resumable_title.c_str());
                    rom = resumable_rom;
                    autoboot = true;
                    status = "Resuming game...";
                    log(status);
                } else {
                    resumable_rom.clear();
                    resumable_title.clear();
                    status = "No suspended game to resume.";
                }
                break;
            case g64shell::Action::Quit: running = false; break;
            case g64shell::Action::None: break;
            }
            ImGui::Render();
            if (first_frame) log("First frame: rendering draw data");
            SDL_SetRenderDrawColor(renderer, 20, 22, 28, 255);
            SDL_RenderClear(renderer);
            ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
            if (first_frame) log("First frame: presenting");
            if (!SDL_RenderPresent(renderer)) {
                log(std::string("SDL_RenderPresent failed: ") + SDL_GetError());
                frontend_failed = true;
                running = false;
            } else if (first_frame) {
                log("First status frame presented");
                if (after_game) log("Restored status frame presented");
                first_frame = false;
            }
            if (auto_close_test && !first_frame) {
                running = false;
            }
            if (auto_probe && !first_frame && !probe_done && running) {
                status = run_probe(root_path);
                log(status);
                probe_done = true;
                running = false;
            }
            if (open_picker && !first_frame && running) {
                open_picker = false;
                status = "Waiting for ROM selection...";
                log("Opening ROM file picker");
                choose_file(picker, false);
            }
            if (open_cover_picker && !first_frame && running) {
                open_cover_picker = false;
                status = "Waiting for cover image selection...";
                log("Opening cover image file picker");
                choose_file(picker, true);
            }
            if (!pending_launch.empty() && running && --launch_delay <= 0) {
                // Runs after the "Loading" frame was presented; the core cannot open paths
                // outside the package, so the ROM is copied into LocalState first.
                const std::wstring title_stem = std::filesystem::u8path(pending_launch).stem().wstring();
                resumable_title = title_stem;
                SetEnvironmentVariableW(L"G64_GAME_TITLE", title_stem.c_str());
                std::string error;
                const std::string staged = g64shell::stage_rom(root_path, pending_launch, error);
                pending_launch.clear();
                if (staged.empty()) status = error;
                else {
                    rom = staged;
                    autoboot = true;
                }
                log(staged.empty() ? status : "ROM staged at " + staged);
            }
            if (autoboot && running) {
                launch = true;
                running = false;
            }
            if (!vsync) SDL_Delay(10);
        }

        shell.reset();
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        log("Frontend shut down");
        if (frontend_failed) { result = 1; break; }
        if (!launch) break;
        result = run_rust(rom);
        if (result == 0 && gopher64_uwp_has_resume()) {
            resumable_rom = rom;
            status = "Game paused. Select Resume to continue.";
        } else {
            gopher64_uwp_clear_resume();
            resumable_rom.clear();
            resumable_title.clear();
            std::lock_guard<std::mutex> lock(log_mutex);
            if (result == 0) status = "Game session ended.";
            else if (last_rust_error.empty()) status = "Game failed with code " + std::to_string(result) + ". See the host log.";
            else status = "Game failed: " + last_rust_error;
        }
        autoboot = false;
        after_game = true;
        log("Restoring frontend: " + status);
    }
    gopher64_uwp_clear_resume();
    log("Host exiting with code " + std::to_string(result));
    close_log();
    return result;
}
