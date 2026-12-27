#pragma once
// Port-owned: C ABI of src/ui/uwp/netplay/abi.rs. Keep the structs in step with it. (D-46)

#include <cstdint>

struct NetplayMember {
    char id[24];
    char name[20];
    bool is_self, is_host, ready, trouble;
    int32_t ping_ms;  // -1 = not connected yet
};

enum NetplayPhase : int32_t { kNetplayNone = -1, kNetplaySearching, kNetplayWaiting, kNetplayInside, kNetplayEnded };
enum NetplayProgress : int32_t { kNetplayOff, kNetplayTrying, kNetplayReady, kNetplayFailed };

struct NetplayView {
    int32_t phase, internet, router;
    int32_t member_count, pending_count, max, delay, cheats;
    bool host, delay_automatic, playing;
    char code[16];
    char direct_code[24];  // empty unless the router opened a port
    char game[128];
    char crc[40];
    char hash[72];
    char blocker[128];  // host: why the game cannot start yet
    char message[256];
    NetplayMember members[4];
    NetplayMember pending[4];
};

struct NetplayRoom {
    char code[16];
    char host[20];
    char game[128];
    int32_t players, max;
    bool same_version;
};

extern "C" {
void gopher64_uwp_netplay_view(NetplayView* out);
char* gopher64_uwp_netplay_json();
void gopher64_uwp_netplay_discover(bool enabled);
int32_t gopher64_uwp_netplay_rooms(NetplayRoom* out, int32_t capacity);
bool gopher64_uwp_netplay_identify(const char* path, char* crc40, char* hash72);
void gopher64_uwp_netplay_create(const char* name, const char* title, const char* crc, const char* hash, int32_t max,
                                 bool internet);
bool gopher64_uwp_netplay_join(const char* code, const char* name);
bool gopher64_uwp_netplay_command(const char* command, const char* id, int32_t value);
void gopher64_uwp_netplay_dismiss();
bool gopher64_uwp_netplay_take_launch();
void gopher64_uwp_netplay_arm();
void gopher64_uwp_netplay_launch_failed(const char* message);
int32_t gopher64_uwp_netplay_qr(const char* content, uint8_t* out, int32_t capacity);
void gopher64_uwp_netplay_shutdown();
}
