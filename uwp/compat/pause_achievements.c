// UWP-PORT: hands the running game's achievements to the pause menu. (D-45)
#include <rc_client.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

rc_client_t *g64_uwp_ra_client(void); // retroachievements/retroachievements.c

// uwp/shell/pause_menu.h
void g64_pause_add_achievement(const char *title, const char *description,
                               const char *progress, uint32_t points,
                               bool unlocked);
void g64_pause_set_achievements_message(const char *message);

void g64_uwp_pause_list_achievements(void) {
  rc_client_t *client = g64_uwp_ra_client();
  if (!client || !rc_client_get_user_info(client)) {
    g64_pause_set_achievements_message(
        "RetroAchievements is off or signed out. Exit to the library to set it "
        "up, then start the game again.");
    return;
  }
  if (!rc_client_is_game_loaded(client)) {
    g64_pause_set_achievements_message(
        "RetroAchievements did not recognise this game, or could not be "
        "reached when it started.");
    return;
  }

  rc_client_achievement_list_t *list = rc_client_create_achievement_list(
      client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
      RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
  if (!list)
    return;
  for (uint32_t i = 0; i < list->num_buckets; i++) {
    const rc_client_achievement_bucket_t *bucket = &list->buckets[i];
    for (uint32_t j = 0; j < bucket->num_achievements; j++) {
      const rc_client_achievement_t *item = bucket->achievements[j];
      const bool unlocked = item->state == RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED;
      g64_pause_add_achievement(item->title, item->description,
                                unlocked ? "" : item->measured_progress,
                                item->points, unlocked);
    }
  }
  rc_client_destroy_achievement_list(list);
}
