#include <rc_client.h>

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

extern "C" {
void g64_uwp_pause_list_achievements(void);
}

namespace {
struct AddedItem {
    std::string title;
    std::string description;
    std::string progress;
    uint32_t points = 0;
    bool unlocked = false;
};

rc_client_t fake_client{};
rc_client_user_t fake_user{"PlayerOne"};
rc_client_t* current_client = nullptr;
const rc_client_user_t* current_user = nullptr;
int game_loaded = 0;
rc_client_achievement_list_t* next_list = nullptr;
int destroy_calls = 0;
int last_category = 0;
int last_grouping = 0;
std::string last_message;
std::vector<AddedItem> added;

void reset() {
    current_client = nullptr;
    current_user = nullptr;
    game_loaded = 0;
    next_list = nullptr;
    destroy_calls = 0;
    last_category = 0;
    last_grouping = 0;
    last_message.clear();
    added.clear();
}
} // namespace

extern "C" {
rc_client_t* g64_uwp_ra_client(void) { return current_client; }

const rc_client_user_t* rc_client_get_user_info(const rc_client_t*) { return current_user; }

int rc_client_is_game_loaded(const rc_client_t*) { return game_loaded; }

rc_client_achievement_list_t* rc_client_create_achievement_list(rc_client_t*, int category, int grouping) {
    last_category = category;
    last_grouping = grouping;
    return next_list;
}

void rc_client_destroy_achievement_list(rc_client_achievement_list_t*) { ++destroy_calls; }

void g64_pause_add_achievement(const char* title, const char* description, const char* progress, uint32_t points,
                               bool unlocked) {
    added.push_back({title ? title : "", description ? description : "", progress ? progress : "", points, unlocked});
}

void g64_pause_set_achievements_message(const char* message) { last_message = message ? message : ""; }
}

int main() {
    // 1. Null client -> signed-out guidance
    reset();
    g64_uwp_pause_list_achievements();
    assert(last_message.find("signed out") != std::string::npos);
    assert(added.empty());

    // 2. Client present but user not signed in
    reset();
    current_client = &fake_client;
    g64_uwp_pause_list_achievements();
    assert(last_message.find("signed out") != std::string::npos);

    // 3. Signed in but game not loaded
    reset();
    current_client = &fake_client;
    current_user = &fake_user;
    g64_uwp_pause_list_achievements();
    assert(last_message.find("did not recognise") != std::string::npos);

    // 4. Game loaded but list creation fails -> silent no-op, no destroy
    reset();
    current_client = &fake_client;
    current_user = &fake_user;
    game_loaded = 1;
    g64_uwp_pause_list_achievements();
    assert(last_message.empty());
    assert(added.empty());
    assert(destroy_calls == 0);

    // 5. Multi-bucket list: unlocked clears progress, locked keeps progress, destroys list
    reset();
    current_client = &fake_client;
    current_user = &fake_user;
    game_loaded = 1;

    rc_client_achievement_t a1{"First Star", "Collect 1 star", "1/1", 5, RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED};
    rc_client_achievement_t a2{"120 Stars", "Collect all stars", "42/120", 50, RC_CLIENT_ACHIEVEMENT_STATE_LOCKED};
    const rc_client_achievement_t* b0_items[] = {&a1};
    const rc_client_achievement_t* b1_items[] = {&a2};
    rc_client_achievement_bucket_t buckets[2] = {
        {b0_items, 1},
        {b1_items, 1},
    };
    rc_client_achievement_list_t list{buckets, 2};
    next_list = &list;

    g64_uwp_pause_list_achievements();
    assert(last_category == RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE);
    assert(last_grouping == RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
    assert(destroy_calls == 1);
    assert(last_message.empty());
    assert(added.size() == 2);
    assert(added[0].title == "First Star" && added[0].unlocked && added[0].progress.empty() && added[0].points == 5);
    assert(added[1].title == "120 Stars" && !added[1].unlocked && added[1].progress == "42/120" &&
           added[1].points == 50);

    std::puts("PASS: pause_achievements");
    return 0;
}
