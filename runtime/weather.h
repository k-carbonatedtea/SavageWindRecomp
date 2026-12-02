#pragma once
#include <stdbool.h>

typedef struct {
    const char *status;
    int now;  // -1 when the world has not selected a concrete weather type
} WeatherResult;

int weather_find(const char *key);
bool weather_set(int setting);  // shared setting update; does not save the ini
// ActorMgr calls this on the game thread, after validating the playable world.
// No world leaves the setting unchanged. Cutscenes retain their own weather.
const char *weather_apply_now(int setting, WeatherResult *result);
