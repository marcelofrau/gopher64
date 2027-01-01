#pragma once
// Minimal host-test stub for rcheevos rc_client.h used to test uwp/compat/pause_achievements.c.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rc_client_t { int dummy; } rc_client_t;
typedef struct rc_client_user_t { const char *display_name; } rc_client_user_t;

#define RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE 1
#define RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE 1
#define RC_CLIENT_ACHIEVEMENT_STATE_LOCKED 0
#define RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED 2

typedef struct rc_client_achievement_t {
  const char *title;
  const char *description;
  const char *measured_progress;
  uint32_t points;
  uint8_t state;
} rc_client_achievement_t;

typedef struct rc_client_achievement_bucket_t {
  const rc_client_achievement_t **achievements;
  uint32_t num_achievements;
} rc_client_achievement_bucket_t;

typedef struct rc_client_achievement_list_t {
  rc_client_achievement_bucket_t *buckets;
  uint32_t num_buckets;
} rc_client_achievement_list_t;

const rc_client_user_t *rc_client_get_user_info(const rc_client_t *client);
int rc_client_is_game_loaded(const rc_client_t *client);
rc_client_achievement_list_t *rc_client_create_achievement_list(
    rc_client_t *client, int category, int grouping);
void rc_client_destroy_achievement_list(rc_client_achievement_list_t *list);

#ifdef __cplusplus
}
#endif
