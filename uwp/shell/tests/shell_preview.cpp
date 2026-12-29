// Port-owned desktop preview: runs the real Shell without a console or a GPU. The few SDL calls
// the shell makes are implemented here (PNG decode via Windows WIC), ImGui's draw
// lists are rasterised on the CPU, and the clock is simulated so every capture lands on an exact
// point of the boot timeline. Run through scripts/uwp/shell-preview.ps1.
//   shell_preview <out_dir> <assets_root> <local_root>
#include <windows.h>
#include <wincodec.h>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <imgui_internal.h>

#include "../netplay_abi.h"
#include "../shell.h"

// ---- minimal SDL surface used by the shell ----------------------------------------------------
namespace {
uint64_t fake_ticks = 0;
struct FakeTexture {
    SDL_Texture base;
    std::vector<uint32_t> rgba;  // ImGui byte order: R G B A
};
std::vector<uint32_t> to_rgba(const unsigned char* data, int w, int h) {
    std::vector<uint32_t> out(static_cast<size_t>(w) * h);
    std::memcpy(out.data(), data, out.size() * 4);
    return out;
}
}  // namespace

extern "C" {
Uint64 SDL_GetTicks(void) { return fake_ticks; }
const char* SDL_GetError(void) { return "WIC decode failed"; }
void SDL_Log(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
    std::fputc('\n', stderr);
}
void SDL_free(void* mem) { std::free(mem); }
void* SDL_LoadFile(const char* file, size_t* datasize) {
    FILE* f = std::fopen(file, "rb");
    if (!f) return nullptr;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    void* data = std::malloc(size);
    *datasize = std::fread(data, 1, size, f);
    std::fclose(f);
    return data;
}
SDL_Surface* SDL_LoadPNG(const char* file) {
    static IWICImagingFactory* factory = [] {
        IWICImagingFactory* f = nullptr;
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    if (!factory) return nullptr;
    const std::wstring path = g64shell::widen(file);
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapSource* rgba = nullptr;
    SDL_Surface* surface = nullptr;
    if (SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) &&
        SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, frame, &rgba))) {
        UINT w = 0, h = 0;
        rgba->GetSize(&w, &h);
        void* pixels = std::malloc(static_cast<size_t>(w) * h * 4);
        if (SUCCEEDED(rgba->CopyPixels(nullptr, w * 4, w * h * 4, static_cast<BYTE*>(pixels)))) {
            surface = new SDL_Surface{};
            surface->w = static_cast<int>(w);
            surface->h = static_cast<int>(h);
            surface->pitch = static_cast<int>(w * 4);
            surface->pixels = pixels;
        } else {
            std::free(pixels);
        }
    }
    if (rgba) rgba->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    return surface;
}
SDL_Surface* SDL_CreateSurface(int width, int height, SDL_PixelFormat) {
    auto* surface = new SDL_Surface{};
    surface->w = width;
    surface->h = height;
    surface->pitch = width * 4;
    surface->pixels = std::malloc(static_cast<size_t>(width) * height * 4);
    return surface;
}
void SDL_DestroySurface(SDL_Surface* surface) {
    if (!surface) return;
    std::free(surface->pixels);
    delete surface;
}
SDL_Texture* SDL_CreateTextureFromSurface(SDL_Renderer*, SDL_Surface* surface) {
    auto* texture = new FakeTexture{};
    texture->base.w = surface->w;
    texture->base.h = surface->h;
    texture->rgba = to_rgba(static_cast<unsigned char*>(surface->pixels), surface->w, surface->h);
    return &texture->base;
}
void SDL_DestroyTexture(SDL_Texture* texture) { delete reinterpret_cast<FakeTexture*>(texture); }

// In-memory stand-in for the Rust config ABI (src/ui/uwp/entry.rs), seeded with gopher64 defaults.
static std::map<std::string, int64_t> fake_config = {
    {"/video/upscale", 1}, {"/video/scaling_filter", 0}, {"/video/ssaa", 0}, {"/video/integer_scaling", 0},
    {"/video/widescreen", 0},
    {"/video/vsync", 1}, {"/video/crt", 0}, {"/emulation/overclock", 0}, {"/emulation/disable_expansion_pak", 0},
    {"/emulation/rewind", 0}, {"/emulation/usb", 0}, {"/input/controller_enabled/0", 1},
    {"/input/controller_enabled/1", 0}, {"/input/controller_enabled/2", 0}, {"/input/controller_enabled/3", 0},
    {"/input/transfer_pak/0", 0}, {"/input/transfer_pak/1", 0}, {"/input/transfer_pak/2", 0},
    {"/input/transfer_pak/3", 0}, {"/input/emulate_vru", 0}, {"/input/input_profiles/default/deadzone", 5}};
static std::map<std::string, std::string> fake_config_str = {
    {"/input/gb_rom_path/0", ""}, {"/input/gb_rom_path/1", ""}, {"/input/gb_rom_path/2", ""}, {"/input/gb_rom_path/3", ""},
    {"/input/gb_ram_path/0", ""}, {"/input/gb_ram_path/1", ""}, {"/input/gb_ram_path/2", ""}, {"/input/gb_ram_path/3", ""}};
bool gopher64_uwp_config_get_int(const char* pointer, int64_t* out) {
    auto found = fake_config.find(pointer);
    if (found == fake_config.end()) return false;
    *out = found->second;
    return true;
}
bool gopher64_uwp_config_set_int(const char* pointer, int64_t value) {
    if (!fake_config.count(pointer)) return false;
    fake_config[pointer] = value;
    return true;
}
char* gopher64_uwp_config_get_str(const char* pointer) {
    auto found = fake_config_str.find(pointer ? pointer : "");
    return _strdup(found == fake_config_str.end() ? "" : found->second.c_str());
}
bool gopher64_uwp_config_set_str(const char* pointer, const char* value) {
    if (!pointer || !value) return false;
    fake_config_str[pointer] = value;
    return true;
}
bool gopher64_uwp_config_reset() { return true; }
const char* gopher64_uwp_last_error() { return "fake"; }
void gopher64_uwp_string_free(char* ptr) { std::free(ptr); }
char* gopher64_uwp_rom_crc(const char*) { return _strdup("635A2BFF-8B022326-C:45"); }
char* gopher64_uwp_cheats_for_crc(const char*) {
    return _strdup(
        R"JSON([{"name":"Infinite\\Health","note":"Keeps the health bar full at all times. This note is deliberately long, like some in the real database: turn it on after the title screen, wait for the first level to load, then pause and resume the game once. Do not save while it is on, because some versions of the game store the changed value, and turn it off before the final battle or the ending will not play.","enabled":true,"selected":"","options":[]},{"name":"Infinite\\Lives","note":"Pick starting/locked life count.","enabled":true,"selected":"99 Lives","options":["3 Lives","99 Lives"]},{"name":"Moon Jump","note":"Hold L to jump higher.","enabled":false,"selected":"","options":[]}])JSON");
}
bool gopher64_uwp_cheat_set(const char*, const char*, const char*, bool) { return true; }
bool gopher64_uwp_cheats_clear(const char*) { return true; }

// Netplay rooms: the test sets the view, and commands are recorded.
static NetplayView fake_room = [] { NetplayView view{}; view.phase = kNetplayNone; return view; }();
static std::string netplay_commands;
static int fake_nearby = 0;
void gopher64_uwp_netplay_view(NetplayView* out) { *out = fake_room; }
void gopher64_uwp_netplay_discover(bool) {}
int32_t gopher64_uwp_netplay_rooms(NetplayRoom* out, int32_t) {
    if (fake_nearby > 0) out[0] = {"K7M2P9QX", "Marcelo", "Alpha Racer", 1, 4, true};
    if (fake_nearby > 1) out[1] = {"AB12CD34", "Living room Xbox", "Blue Planet Odyssey (USA) (Rev 1) with a very long file name", 2, 2, true};
    if (fake_nearby > 2) out[2] = {"QQ12CD34", "Bia", "Echo Kart", 1, 4, false};
    if (fake_nearby > 3) out[3] = {"RR12CD34", "Leo", "Kite Rally", 2, 4, true};
    return fake_nearby;
}
bool gopher64_uwp_netplay_identify(const char*, char* crc, char* hash) {
    std::strcpy(crc, "crc");
    std::strcpy(hash, "hash");
    return true;
}
void gopher64_uwp_netplay_create(const char*, const char* title, const char*, const char*, int32_t max, bool internet) {
    netplay_commands += "create " + std::string(title) + " " + std::to_string(max) + (internet ? " internet;" : " local;");
}
bool gopher64_uwp_netplay_join(const char* code, const char*) {
    netplay_commands += "join " + std::string(code) + ";";
    return std::strlen(code) == 8;
}
bool gopher64_uwp_netplay_command(const char* command, const char* id, int32_t value) {
    netplay_commands += std::string(command) + " " + id + " " + std::to_string(value) + ";";
    return true;
}
void gopher64_uwp_netplay_dismiss() { fake_room.phase = kNetplayNone; }
bool gopher64_uwp_netplay_take_launch() { return false; }
void gopher64_uwp_netplay_launch_failed(const char*) {}
int32_t gopher64_uwp_netplay_qr(const char*, uint8_t* out, int32_t) {
    constexpr int kSize = 45;  // the size of a real invitation; the pattern is not a real code
    for (int i = 0; i < kSize * kSize; ++i) out[i] = (i * 7919 / 13 + i / kSize) % 2;
    return kSize;
}
}

// ---- CPU rasteriser for ImGui draw data ---------------------------------------------------------
namespace {
constexpr int kW = 1920, kH = 1080;

struct Frame {
    std::vector<float> rgb = std::vector<float>(kW * kH * 3, 0.0f);

    static void unpack(uint32_t c, float out[4]) {
        for (int i = 0; i < 4; ++i) out[i] = ((c >> (8 * i)) & 0xff) / 255.0f;
    }
    void triangle(const ImDrawVert& a, const ImDrawVert& b, const ImDrawVert& c, const FakeTexture* tex, ImVec4 clip) {
        const float area = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x);
        if (std::fabs(area) < 1e-8f) return;
        const int x0 = std::max<int>(static_cast<int>(clip.x), static_cast<int>(std::floor(std::min({a.pos.x, b.pos.x, c.pos.x}))));
        const int x1 = std::min<int>(static_cast<int>(std::ceil(clip.z)), static_cast<int>(std::ceil(std::max({a.pos.x, b.pos.x, c.pos.x}))));
        const int y0 = std::max<int>(static_cast<int>(clip.y), static_cast<int>(std::floor(std::min({a.pos.y, b.pos.y, c.pos.y}))));
        const int y1 = std::min<int>(static_cast<int>(std::ceil(clip.w)), static_cast<int>(std::ceil(std::max({a.pos.y, b.pos.y, c.pos.y}))));
        float ca[4], cb[4], cc[4];
        unpack(a.col, ca);
        unpack(b.col, cb);
        unpack(c.col, cc);
        for (int y = std::max(0, y0); y < std::min(kH, y1); ++y) {
            for (int x = std::max(0, x0); x < std::min(kW, x1); ++x) {
                const float px = x + 0.5f, py = y + 0.5f;
                const float w0 = ((b.pos.x - px) * (c.pos.y - py) - (b.pos.y - py) * (c.pos.x - px)) / area;
                const float w1 = ((c.pos.x - px) * (a.pos.y - py) - (c.pos.y - py) * (a.pos.x - px)) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float col[4];
                for (int i = 0; i < 4; ++i) col[i] = ca[i] * w0 + cb[i] * w1 + cc[i] * w2;
                if (tex) {
                    const float u = a.uv.x * w0 + b.uv.x * w1 + c.uv.x * w2;
                    const float v = a.uv.y * w0 + b.uv.y * w1 + c.uv.y * w2;
                    const int tx = std::clamp(static_cast<int>(u * tex->base.w), 0, tex->base.w - 1);
                    const int ty = std::clamp(static_cast<int>(v * tex->base.h), 0, tex->base.h - 1);
                    float t[4];
                    unpack(tex->rgba[static_cast<size_t>(ty) * tex->base.w + tx], t);
                    for (int i = 0; i < 4; ++i) col[i] *= t[i];
                }
                float* dst = &rgb[(static_cast<size_t>(y) * kW + x) * 3];
                for (int i = 0; i < 3; ++i) dst[i] += (col[i] - dst[i]) * col[3];
            }
        }
    }
    void draw(const ImDrawData* data) {
        std::fill(rgb.begin(), rgb.end(), 0.0f);
        for (const ImDrawList* list : data->CmdLists) {
            for (const ImDrawCmd& cmd : list->CmdBuffer) {
                if (cmd.UserCallback) continue;
                const auto* tex = reinterpret_cast<const FakeTexture*>(static_cast<intptr_t>(cmd.GetTexID()));
                for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                    const ImDrawIdx* idx = &list->IdxBuffer[cmd.IdxOffset + i];
                    triangle(list->VtxBuffer[cmd.VtxOffset + idx[0]], list->VtxBuffer[cmd.VtxOffset + idx[1]],
                             list->VtxBuffer[cmd.VtxOffset + idx[2]], tex, cmd.ClipRect);
                }
            }
        }
    }
    bool save_bmp(const std::string& path) const {
        FILE* file = std::fopen(path.c_str(), "wb");
        if (!file) return false;
        const uint32_t data_size = kW * kH * 4;
        uint8_t header[54] = {'B', 'M'};
        auto put32 = [&](int offset, uint32_t value) {
            for (int i = 0; i < 4; ++i) header[offset + i] = static_cast<uint8_t>(value >> (8 * i));
        };
        put32(2, 54 + data_size);
        put32(10, 54);
        put32(14, 40);
        put32(18, kW);
        put32(22, static_cast<uint32_t>(-kH));
        header[26] = 1;
        header[28] = 32;
        put32(34, data_size);
        std::fwrite(header, 1, sizeof(header), file);
        std::vector<uint8_t> bgra(data_size);
        for (size_t i = 0; i < static_cast<size_t>(kW) * kH; ++i) {
            for (int c = 0; c < 3; ++c) bgra[i * 4 + 2 - c] = static_cast<uint8_t>(std::clamp(rgb[i * 3 + c], 0.0f, 1.0f) * 255.0f + 0.5f);
            bgra[i * 4 + 3] = 255;
        }
        std::fwrite(bgra.data(), 1, bgra.size(), file);
        return std::fclose(file) == 0;
    }
};

// ImGui 1.92 texture protocol: own every atlas page as a FakeTexture.
void update_textures() {
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
        if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
            auto* fake = reinterpret_cast<FakeTexture*>(static_cast<intptr_t>(tex->GetTexID()));
            if (!fake) fake = new FakeTexture{};
            fake->base.w = tex->Width;
            fake->base.h = tex->Height;
            fake->rgba = to_rgba(static_cast<const unsigned char*>(tex->GetPixels()), tex->Width, tex->Height);
            tex->SetTexID(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(fake)));
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0) {
            delete reinterpret_cast<FakeTexture*>(static_cast<intptr_t>(tex->GetTexID()));
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: shell_preview <out_dir> <assets_root> <local_root>\n");
        return 2;
    }
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(kW, kH);
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_HasGamepad;
    io.IniFilename = nullptr;
    io.DeltaTime = 1.0f / 60.0f;
    int failures = 0;
    {
        g64shell::ShellOptions options;
        options.assets_root = std::filesystem::u8path(argv[2]);
        options.local_root = std::filesystem::u8path(argv[3]);
        options.version = "v0.2528.0.0-uwp";
        options.enable_network = false;
        g64shell::Shell shell(nullptr, options);
        // Let the background library scan finish so the grid is populated at the end.
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        // Seed one game's metadata and RetroAchievements trophies so Home, GameDetails, GameTrophies,
        // and the RetroAchievements account page all render realistic populated states.
        g64shell::Game sample_game;
        sample_game.title = "Alpha Racer";
        sample_game.path = (std::filesystem::u8path(argv[3]).parent_path() / L"roms" / L"Alpha Racer.z64").u8string();
        shell.metadata().set_user_metadata(
            sample_game, 4, 9,
            "High-speed futuristic N64 circuit racer featuring split-screen multiplayer and custom tracks.");
        g64shell::RAUserProfile ra_user;
        ra_user.logged_in = true;
        ra_user.username = "MarceloFrau";
        ra_user.display_name = "MarceloFrau";
        ra_user.score = 1840;
        ra_user.score_softcore = 320;
        ra_user.status_message = "Signed in as MarceloFrau";
        g64shell::RAGameData ra_game;
        ra_game.status = g64shell::RAGameData::Status::Ready;
        ra_game.game_id = 10042;
        ra_game.title = "Alpha Racer 64";
        ra_game.achievements = {
            {101, 5, "Pole Position", "Qualify 1st on Neon Speedway.", "Scott", "1001", "", "",
             g64shell::RAAchievementType::Progression, 84.0f, 61.0f, true, true},
            {102, 10, "Supersonic Lap", "Finish a lap in under 42 seconds without wall hits.", "Scott", "1002", "", "",
             g64shell::RAAchievementType::Standard, 38.0f, 19.0f, true, false},
            {103, 25, "Secret Shortcut", "Take the hidden canyon shortcut on Lap 3.", "Scott", "1003", "", "",
             g64shell::RAAchievementType::Missable, 14.0f, 8.0f, false, false},
            {104, 50, "Grand Prix Champion", "Win all 4 cups on 150cc Master class.", "Scott", "1004", "", "",
             g64shell::RAAchievementType::Win, 9.0f, 5.0f, false, false},
        };
        shell.ra().seed_preview_data(ra_user, sample_game, ra_game);
        // Boot timeline, then a scripted gamepad session: tile -> Y (Game Details) -> B -> sidebar ->
        // Browse -> a drive -> back -> Settings -> change Resolution -> next row -> back -> sidebar -> Input ->
        // About -> Home scrolled -> Game Trophies -> RetroAchievements page -> Cheats.
        struct Capture { float t; const char* name; };
        struct Press { float t; ImGuiKey key; };
        const Capture captures[] = {{0.50f, "boot-black"}, {1.45f, "boot-fade"}, {2.35f, "boot-spin"},
                                    {4.40f, "boot-cross"}, {5.00f, "boot-logo"}, {5.55f, "gui-fade"},
                                    {6.25f, "logo-slide"}, {7.05f, "reveal"}, {8.05f, "home"},
                                    {8.45f, "game-details"}, {9.35f, "browser-root"}, {10.15f, "browser-drive"},
                                    {11.75f, "settings"}, {12.35f, "settings-changed"}, {13.25f, "input"},
                                    {14.45f, "about"}, {15.75f, "home-scrolled"}, {16.85f, "game-trophies"},
                                    {18.15f, "retroachievements"}, {19.45f, "cheats"}};
        const Press presses[] = {{8.25f, ImGuiKey_GamepadFaceUp}, {8.55f, ImGuiKey_GamepadFaceRight},
                                 {8.75f, ImGuiKey_GamepadDpadLeft}, {8.95f, ImGuiKey_GamepadFaceDown},
                                 {9.55f, ImGuiKey_GamepadDpadDown}, {9.75f, ImGuiKey_GamepadFaceDown},
                                 {10.35f, ImGuiKey_GamepadFaceRight}, {10.55f, ImGuiKey_GamepadFaceRight},
                                 {10.75f, ImGuiKey_GamepadDpadLeft}, {10.95f, ImGuiKey_GamepadDpadDown},
                                 {11.15f, ImGuiKey_GamepadDpadDown}, {11.35f, ImGuiKey_GamepadFaceDown},
                                 {11.95f, ImGuiKey_GamepadDpadRight}, {12.15f, ImGuiKey_GamepadDpadDown},
                                 {12.55f, ImGuiKey_GamepadFaceRight}, {12.65f, ImGuiKey_GamepadDpadLeft},
                                 {12.75f, ImGuiKey_GamepadDpadDown}, {12.85f, ImGuiKey_GamepadFaceDown},
                                 {13.45f, ImGuiKey_GamepadFaceRight}, {13.65f, ImGuiKey_GamepadDpadLeft},
                                 {13.80f, ImGuiKey_GamepadDpadDown}, {13.95f, ImGuiKey_GamepadDpadDown},
                                 {14.10f, ImGuiKey_GamepadDpadDown}, {14.25f, ImGuiKey_GamepadFaceDown},
                                 {14.65f, ImGuiKey_GamepadFaceRight}, {14.85f, ImGuiKey_GamepadFaceRight},
                                 {15.05f, ImGuiKey_GamepadDpadDown}, {15.25f, ImGuiKey_GamepadDpadDown},
                                 {15.95f, ImGuiKey_GamepadDpadUp}, {16.15f, ImGuiKey_GamepadDpadUp},
                                 {16.35f, ImGuiKey_GamepadFaceUp}, {16.55f, ImGuiKey_GamepadFaceDown},
                                 {17.05f, ImGuiKey_GamepadFaceRight}, {17.25f, ImGuiKey_GamepadFaceRight},
                                 {17.45f, ImGuiKey_GamepadDpadLeft}, {17.65f, ImGuiKey_GamepadDpadUp},
                                 {17.85f, ImGuiKey_GamepadFaceDown}, {18.35f, ImGuiKey_GamepadFaceRight},
                                 {18.55f, ImGuiKey_GamepadDpadLeft}, {18.70f, ImGuiKey_GamepadDpadUp},
                                 {18.85f, ImGuiKey_GamepadFaceDown}, {19.10f, ImGuiKey_GamepadDpadDown}};
        Frame frame;
        size_t next = 0, press = 0;
        ImGuiKey held = ImGuiKey_None;
        for (int step = 0; next < sizeof(captures) / sizeof(captures[0]); ++step) {
            fake_ticks = static_cast<uint64_t>(step * 1000 / 60);
            const float now = fake_ticks / 1000.0f;
            if (held != ImGuiKey_None) {
                io.AddKeyEvent(held, false);
                held = ImGuiKey_None;
            } else if (press < sizeof(presses) / sizeof(presses[0]) && now >= presses[press].t) {
                held = presses[press++].key;
                io.AddKeyEvent(held, true);
            }
            ImGui::NewFrame();
            const g64shell::Action action = shell.frame("", false);
            if (action != g64shell::Action::None) std::printf("action %d at t=%.2f\n", static_cast<int>(action), now);
            ImGui::Render();
            update_textures();
            if (now >= captures[next].t) {
                frame.draw(ImGui::GetDrawData());
                char name[96];
                std::snprintf(name, sizeof(name), "/shell-%02zu-%s.bmp", next, captures[next].name);
                if (!frame.save_bmp(argv[1] + std::string(name))) ++failures;
                std::printf("%s%s\n", argv[1], name);
                ++next;
            }
        }
    }
    ImGui::DestroyContext();

    // First run: an empty LocalState shows the welcome guide.
    ImGui::CreateContext();
    ImGuiIO& first_io = ImGui::GetIO();
    first_io.DisplaySize = ImVec2(kW, kH);
    first_io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    first_io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_HasGamepad;
    first_io.IniFilename = nullptr;
    first_io.DeltaTime = 1.0f / 60.0f;
    {
        const auto local = std::filesystem::u8path(argv[3]).parent_path() / L"local-first-run";
        const auto roms = local.parent_path() / L"roms";
        const auto marker = local / L"shell-welcome.txt";
        std::filesystem::remove_all(local);
        std::filesystem::create_directories(local);
        if (FILE* state = _wfopen((local / L"shell-browser.txt").c_str(), L"wb")) {
            const std::string folder = roms.u8string();
            std::fwrite(folder.data(), 1, folder.size(), state);
            std::fclose(state);
        }
        g64shell::ShellOptions options;
        options.assets_root = std::filesystem::u8path(argv[2]);
        options.local_root = local;
        options.enable_network = false;
        options.intro = false;
        g64shell::Shell shell(nullptr, options);
        Frame frame;
        auto run = [&](int frames) {
            for (int i = 0; i < frames; ++i) {
                fake_ticks += 16;
                ImGui::NewFrame();
                shell.frame("", false);
                ImGui::Render();
                update_textures();
            }
        };
        auto press_key = [&](ImGuiKey key) {
            first_io.AddKeyEvent(key, true);
            run(2);
            first_io.AddKeyEvent(key, false);
            run(3);
        };
        auto capture = [&](const char* name) {
            frame.draw(ImGui::GetDrawData());
            if (!frame.save_bmp(argv[1] + std::string("/shell-welcome-") + name + ".bmp")) ++failures;
        };
        auto expect = [&](bool ok, const char* what) {
            if (ok) return;
            std::fprintf(stderr, "FAIL: welcome: %s\n", what);
            ++failures;
        };
        run(5);
        capture("1-start");
        press_key(ImGuiKey_GamepadFaceDown);
        capture("2-games");
        press_key(ImGuiKey_GamepadFaceDown);  // browser, opened on the fake ROM folder (AddFolder already focused)
        press_key(ImGuiKey_GamepadFaceDown);  // add this folder
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        run(250);  // let the toast fade
        expect(shell.library().folders().size() == 1, "folder added");
        capture("3-games-added");
        press_key(ImGuiKey_GamepadDpadDown);
        press_key(ImGuiKey_GamepadFaceDown);
        press_key(ImGuiKey_GamepadDpadRight);
        expect(fake_config["/video/upscale"] != 1, "resolution changed");
        capture("4-picture");
        for (int i = 0; i < 3; ++i) press_key(ImGuiKey_GamepadDpadDown);
        press_key(ImGuiKey_GamepadFaceDown);
        capture("5-controls");
        press_key(ImGuiKey_GamepadFaceRight);
        for (int i = 0; i < 3; ++i) press_key(ImGuiKey_GamepadDpadDown);
        press_key(ImGuiKey_GamepadFaceDown);
        press_key(ImGuiKey_GamepadFaceDown);
        capture("6-ready");
        expect(!std::filesystem::exists(marker), "marker is only written at the end");
        press_key(ImGuiKey_GamepadFaceDown);
        run(30);
        expect(std::filesystem::exists(marker), "guide finished");
        capture("7-library");
    }
    ImGui::DestroyContext();

    // Netplay page: every state of a room, for the host and for a guest.
    ImGui::CreateContext();
    ImGuiIO& net_io = ImGui::GetIO();
    net_io.DisplaySize = ImVec2(kW, kH);
    net_io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    net_io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_HasGamepad;
    net_io.IniFilename = nullptr;
    net_io.DeltaTime = 1.0f / 60.0f;
    {
        g64shell::ShellOptions options;
        options.assets_root = std::filesystem::u8path(argv[2]);
        options.local_root = std::filesystem::u8path(argv[3]).parent_path() / L"local-first-run";  // only the fake ROMs
        options.enable_network = false;
        options.intro = false;
        g64shell::Shell shell(nullptr, options);
        for (int i = 0; i < 100 && shell.library().scanning(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        Frame frame;
        auto run = [&](int frames) {
            for (int i = 0; i < frames; ++i) {
                fake_ticks += 16;
                ImGui::NewFrame();
                shell.frame("", false);
                ImGui::Render();
                update_textures();
            }
        };
        auto press_key = [&](ImGuiKey key) {
            net_io.AddKeyEvent(key, true);
            run(2);
            net_io.AddKeyEvent(key, false);
            run(3);
        };
        auto capture = [&](const char* name) {
            frame.draw(ImGui::GetDrawData());
            if (!frame.save_bmp(argv[1] + std::string("/shell-netplay-") + name + ".bmp")) ++failures;
        };
        auto expect = [&](const std::string& command) {
            if (netplay_commands.find(command) == std::string::npos) {
                std::fprintf(stderr, "FAIL: netplay: expected \"%s\", got \"%s\"\n", command.c_str(), netplay_commands.c_str());
                ++failures;
            }
            netplay_commands.clear();
        };
        auto member = [](NetplayMember& m, const char* id, const char* name, bool self, bool host, bool ready, int ping) {
            m = {};
            std::strcpy(m.id, id);
            std::strcpy(m.name, name);
            m.is_self = self; m.is_host = host; m.ready = ready; m.ping_ms = ping;
        };
        run(5);
        const auto down = ImGuiKey_GamepadDpadDown, up = ImGuiKey_GamepadDpadUp, a = ImGuiKey_GamepadFaceDown;
        const auto left = ImGuiKey_GamepadDpadLeft, right = ImGuiKey_GamepadDpadRight, b = ImGuiKey_GamepadFaceRight;
        auto times = [&](int count, ImGuiKey key) { while (count-- > 0) press_key(key); };
        auto where = [] { return ImGui::GetCurrentContext()->NavId; };
        auto expect_true = [&](bool ok, const char* what) {
            if (!ok) {
                std::fprintf(stderr, "FAIL: netplay: %s\n", what);
                ++failures;
            }
        };
        // Up and Down stay on the page: far more presses than rows end on the last row, and come back.
        auto stays = [&](const char* what) {
            times(12, up);
            const ImGuiID first = where();
            times(12, down);
            const ImGuiID last = where();
            times(3, down);
            expect_true(where() == last, what);
            times(12, up);
            expect_true(where() == first && (first != last), what);
        };
        shell.open_netplay();
        fake_nearby = 2;
        run(5);
        capture("1-start");
        stays("start page keeps the focus");
        press_key(left);  // only Left goes to the sidebar, and Right comes back
        press_key(left);
        const ImGuiID sidebar = where();
        press_key(right);
        expect_true(where() != sidebar, "Right returns from the sidebar");
        times(3, up);
        press_key(left);
        press_key(a);
        capture("2-games");
        press_key(right);
        press_key(a);
        capture("2-create");
        stays("create page keeps the focus");
        times(1, down);
        press_key(left);
        times(2, down);
        press_key(a);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        expect("create Blue Planet Odyssey 4 internet;");
        press_key(b);
        press_key(b);
        press_key(right);
        press_key(a);
        capture("3-join");
        stays("join page keeps the focus");
        press_key(a);
        expect("join K7M2P9QX;");
        times(2, down);
        capture("3-join-code");
        press_key(a);  // the code row is reachable below the rooms
        capture("3-join-keyboard");
        press_key(b);
        fake_nearby = 0;
        run(5);
        capture("3-join-empty");
        fake_nearby = 4;
        run(5);
        capture("3-join-four");
        fake_nearby = 2;

        std::strcpy(fake_room.code, "K7M2P9QX");
        fake_room.phase = kNetplaySearching;
        fake_room.internet = kNetplayReady;
        run(5);
        capture("4-searching");
        std::strcpy(fake_room.game, "Alpha Racer");
        fake_room.phase = kNetplayWaiting;
        member(fake_room.members[0], "h", "Marcelo", false, true, true, -1);
        fake_room.member_count = 1;
        run(5);
        capture("4-waiting");
        press_key(b);
        expect("leave  0;");
        fake_room.phase = kNetplayNone;
        run(5);

        std::strcpy(fake_room.hash, "hash");
        fake_room.phase = kNetplayInside;
        fake_room.host = fake_room.delay_automatic = true;
        fake_room.max = 4;
        fake_room.delay = 2;
        fake_room.member_count = 2;
        fake_room.pending_count = 2;
        member(fake_room.members[0], "h", "Marcelo", true, true, true, -1);
        member(fake_room.members[1], "g", "Ana", false, false, true, 34);
        member(fake_room.members[2], "t", "Beto", false, false, true, -1);
        fake_room.members[2].trouble = true;
        member(fake_room.pending[0], "p", "Carla", false, false, false, -1);
        member(fake_room.pending[1], "q", "Davi", false, false, false, -1);
        std::strcpy(fake_room.blocker, "Connecting to Ana...");
        netplay_commands.clear();
        run(5);
        press_key(a);  // too early: this press was meant for the page below
        expect_true(netplay_commands.empty(), "a new request ignores the first moment");
        run(40);
        capture("5-host-request");
        press_key(a);
        expect_true(netplay_commands == "accept p 0;", "A accepts and does nothing else");
        netplay_commands.clear();
        fake_room.pending[0] = fake_room.pending[1];
        fake_room.pending_count = 1;
        run(40);
        press_key(ImGuiKey_GamepadFaceLeft);
        expect_true(netplay_commands == "refuse q 0;", "X declines and removes nobody");
        netplay_commands.clear();
        fake_room.pending_count = 0;
        fake_room.member_count = 3;
        run(300);
        stays("room keeps the focus");
        press_key(down);
        capture("5-host-trouble");
        press_key(ImGuiKey_GamepadFaceLeft);
        expect("kick t 0;");
        fake_room.member_count = 2;
        fake_room.blocker[0] = 0;
        run(5);
        times(4, up);
        press_key(down);
        capture("6-host-ready");
        press_key(a);
        expect("start  0;");
        press_key(down);
        press_key(right);
        expect("delay  0;");
        press_key(b);  // B goes to that choice, but does not close the room
        expect_true(netplay_commands.find("leave") == std::string::npos, "B does not close the room");
        capture("6-host-leave");
        fake_room.max = 2;
        run(300);
        capture("6-host-two");
        fake_room.max = 4;

        fake_room.host = false;
        fake_room.cheats = 2;
        member(fake_room.members[0], "h", "Marcelo", false, true, true, 34);
        member(fake_room.members[1], "g", "Ana", true, false, false, -1);
        run(5);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        run(300);
        expect("ready  1;");
        fake_room.members[1].ready = true;
        run(5);
        capture("7-guest-ready");
        fake_room.phase = kNetplayEnded;
        std::strcpy(fake_room.message, "The host closed the room.");
        run(5);
        capture("8-ended");
        press_key(a);
        press_key(right);
        press_key(a);
        press_key(ImGuiKey_GamepadFaceUp);
        capture("9-code");
    }
    ImGui::DestroyContext();

    // Folder browser UX: entering a subfolder scrolls to top & highlights AddFolder;
    // going up restores the subfolder focus; pressing X adds the folder and closes the browser.
    ImGui::CreateContext();
    ImGuiIO& b_io = ImGui::GetIO();
    b_io.DisplaySize = ImVec2(kW, kH);
    b_io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    b_io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_HasGamepad;
    b_io.IniFilename = nullptr;
    b_io.DeltaTime = 1.0f / 60.0f;
    {
        const auto root_test = std::filesystem::u8path(argv[3]).parent_path() / L"browser-ux-test";
        const auto local = root_test / L"local";
        const auto tree = root_test / L"tree";
        std::filesystem::remove_all(root_test);
        std::filesystem::create_directories(local);
        for (int i = 0; i < 12; ++i) {
            char name[32];
            std::snprintf(name, sizeof(name), "dir-%02d", i);
            std::filesystem::create_directories(tree / name);
        }
        const auto target_sub = tree / L"dir-09";
        std::filesystem::create_directories(target_sub / L"nested");
        if (FILE* state = _wfopen((local / L"shell-browser.txt").c_str(), L"wb")) {
            const std::string folder = tree.u8string();
            std::fwrite(folder.data(), 1, folder.size(), state);
            std::fclose(state);
        }
        if (FILE* welcome = _wfopen((local / L"shell-welcome.txt").c_str(), L"wb")) {
            std::fputs("done", welcome);
            std::fclose(welcome);
        }
        g64shell::ShellOptions options;
        options.assets_root = std::filesystem::u8path(argv[2]);
        options.local_root = local;
        options.enable_network = false;
        options.intro = false;
        g64shell::Shell shell(nullptr, options);
        auto run = [&](int frames) {
            for (int i = 0; i < frames; ++i) {
                fake_ticks += 16;
                ImGui::NewFrame();
                shell.frame("", false);
                ImGui::Render();
                update_textures();
            }
        };
        auto press_key = [&](ImGuiKey key) {
            b_io.AddKeyEvent(key, true);
            run(2);
            b_io.AddKeyEvent(key, false);
            run(3);
        };
        auto expect_ok = [&](bool ok, const char* what) {
            if (!ok) {
                std::fprintf(stderr, "FAIL: browser-ux: %s\n", what);
                ++failures;
            }
        };
        run(5);
        // Open Browse from sidebar (Games is empty so sidebar Browse is the first/active item on Left).
        press_key(ImGuiKey_GamepadDpadLeft);
        press_key(ImGuiKey_GamepadFaceDown);  // Browse
        const ImGuiID add_id_in_tree = ImGui::GetCurrentContext()->NavId;
        // Move down to dir-09 (row 1 is AddFolder, rows 2..13 are dir-00..dir-11, so 10 presses Down -> row 11 = dir-09).
        for (int i = 0; i < 10; ++i) press_key(ImGuiKey_GamepadDpadDown);
        const ImGuiID dir09_id = ImGui::GetCurrentContext()->NavId;
        expect_ok(dir09_id != add_id_in_tree, "moved focus down to dir-09");
        // Enter dir-09: focus should jump back to AddFolder (row 1) and scroll should reset to top (0).
        press_key(ImGuiKey_GamepadFaceDown);
        const ImGuiID nav_after_enter = ImGui::GetCurrentContext()->NavId;
        expect_ok(nav_after_enter == add_id_in_tree, "entering subfolder focuses AddFolder at top");
        ImGuiWindow* browser_child = ImGui::FindWindowByName("##shell/##browser");
        if (browser_child) expect_ok(browser_child->Scroll.y <= 1.0f, "entering subfolder scrolls to top");
        // Press B to ascend back to tree: focus should remember dir-09!
        press_key(ImGuiKey_GamepadFaceRight);
        const ImGuiID nav_after_up = ImGui::GetCurrentContext()->NavId;
        expect_ok(nav_after_up == dir09_id, "ascending remembers previous subfolder position");
        // Re-enter dir-09, move down off AddFolder, then press X to quick-add current folder & close browser.
        press_key(ImGuiKey_GamepadFaceDown);
        press_key(ImGuiKey_GamepadDpadDown);  // focus nested subfolder
        press_key(ImGuiKey_GamepadFaceLeft);  // X: add dir-09 immediately & close browser
        run(5);
        const auto folders = shell.library().folders();
        expect_ok(folders.size() == 1 && folders[0].find("dir-09") != std::string::npos, "X adds current folder");
        expect_ok(ImGui::FindWindowByName("##shell/##browser") == nullptr ||
                      !ImGui::FindWindowByName("##shell/##browser")->WasActive,
                  "X closes the browser");
    }
    ImGui::DestroyContext();
    return failures ? 1 : 0;
}
