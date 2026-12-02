// Cheats > Weather in the Savage Wind overlay, and `weather` (settings.h weather): holds the weather the player picks,
// or keeps out rain or thunderstorms. No patch in the game's code: once a frame, ksys::world::Manager's current weather
// is replaced before the game reads it, the way the game's own setWeatherType does (mWeatherType at +0x7d1, its timer
// at +0x794). A cutscene's own weather (mWeatherSetForDemo at +0x7d6) is left alone, so story scenes keep theirs.
#include <stdint.h>
#include <string.h>

#include "control.h"
#include "game_sites.h"
#include "hle.h"
#include "settings.h"
#include "weather.h"

// The game's weather types: 0 clear, 1 cloudy, 2 rain, 3 heavy rain, 4 snow, 5 heavy snow, 6 thunderstorm,
// 7 thunder rain, 8 rain in sunshine. The setting: 0 the game's, 1 no rain, 2 no thunderstorms, 3 + n: n held.
static int logged;  // (changes written to the log this boot: the first few)

int weather_find(const char *key) {
    for (int i = 0; i < WEATHER_COUNT; i++)
        if (!strcmp(key, g_weather_keys[i])) return i;
    return -1;
}

bool weather_set(int setting) {
    if (setting < 0 || setting >= WEATHER_COUNT) return false;
    g_settings.weather = setting;
    logged = 0;
    return true;
}

static uint64_t weather_world(void) {
    if (!g_site.world_mgr) return 0;
    uint64_t wm = *(uint64_t *)(uintptr_t)g_site.world_mgr;
    return wm && *(uint32_t *)(uintptr_t)(wm + 0x5c0) ? wm : 0;
}

static void apply(uint64_t wm, int w) {
    if (w <= 0 || w >= WEATHER_COUNT) return;
    if (*(volatile uint8_t *)(uintptr_t)(wm + 0x7d6)) return;   // (a cutscene's weather)
    volatile uint8_t *now = (volatile uint8_t *)(uintptr_t)(wm + 0x7d1);
    uint8_t cur = *now;
    int want = w >= 3 ? w - 3 : -1;
    if (w == 1 && (cur == 2 || cur == 3 || cur == 6 || cur == 7 || cur == 8)) want = 1;  // (rain of any kind: cloudy)
    if (w == 2 && cur == 6) want = 1;                                                    // (a dry storm: cloudy)
    if (w == 2 && cur == 7) want = 2;                                                    // (thunder rain: rain)
    if (want < 0) return;
    if (cur != want && logged < 20 && (cur != 255 || !logged)) {  // (255: none requested; held: rewritten each frame)
        LOG("[weather] %d -> %d (setting %d)\n", cur, want, w);
        logged++;
    }
    *now = (uint8_t)want;
    *(volatile int32_t *)(uintptr_t)(wm + 0x794) = 4;  // (as setWeatherType leaves it: the change is taken up)
}

void weather_frame(void) {
    int setting = g_settings.weather;
    if (setting <= 0 || setting >= WEATHER_COUNT) return;
    uint64_t wm = weather_world();
    if (wm) apply(wm, setting);
}

const char *weather_apply_now(int setting, WeatherResult *result) {
    if (setting < 0 || setting >= WEATHER_COUNT) return "unknown weather key";
    uint64_t wm = weather_world();
    if (!wm) return "no world for weather changes";
    weather_set(setting);
    apply(wm, setting);
    int now = *(volatile uint8_t *)(uintptr_t)(wm + 0x7d1);
    result->now = now < 9 ? now : -1;
    result->status = setting == 0 ? "released" :
        *(volatile uint8_t *)(uintptr_t)(wm + 0x7d6) ? "cutscene_deferred" :
        setting < 3 ? "filter_set" : "applied";
    if (setting >= 3 && !strcmp(result->status, "applied") && now != setting - 3)
        return "weather change was not applied";
    return NULL;
}

// weather: show | <name>: game (the game's own again), no_rain, no_storms, or one weather held (settings.h names)
static void cmd_weather(int argc, char **argv, ControlReply *r) {
    static const char *const usage = "weather: use weather game, no_rain, no_storms, clear, cloudy, rain, heavy_rain, "
                                     "snow, heavy_snow, thunderstorm, thunder_rain or sun_shower";
    if (argc > 2) { control_fail(r, "%s", usage); return; }
    if (argc == 2) {
        int w = weather_find(argv[1]);
        if (w < 0) { control_fail(r, "%s", usage); return; }
        weather_set(w);  // weather_frame writes it from the next frame; the ini isn't written
    }
    int w = g_settings.weather >= 0 && g_settings.weather < WEATHER_COUNT ? g_settings.weather : 0;
    control_field_str(r, "weather", g_weather_keys[w]);
    control_text(r, "Weather: %s", w == 0 ? "the game's own" : g_weather_keys[w]);
    uint64_t wm = g_site.world_mgr ? *(uint64_t *)(uintptr_t)g_site.world_mgr : 0;
    if (wm && *(uint32_t *)(uintptr_t)(wm + 0x5c0)) {
        uint8_t cur = *(volatile uint8_t *)(uintptr_t)(wm + 0x7d1);
        if (cur < 9) {  // (the game's types, as g_weather_keys from 3 on)
            control_field_str(r, "now", g_weather_keys[3 + cur]);
            control_text(r, "Now: %s", g_weather_keys[3 + cur]);
        }
        if (*(volatile uint8_t *)(uintptr_t)(wm + 0x7d6)) control_text(r, "A cutscene sets the weather now: it keeps it");
    } else if (argc == 2) control_text(r, "No world yet: it applies once one is loaded");
}

// (runtime/control_game.c: developer mode only - it writes the game's memory)
void weather_control_init(void) {
    static const ControlCmd cmds[] = {
        {"weather", "[game | no_rain | no_storms | clear | cloudy | rain | heavy_rain | snow | heavy_snow | thunderstorm | "
                    "thunder_rain | sun_shower]",
         "Cheat: show, hold or limit the weather (game: the game's own again)", cmd_weather, 0},
    };
    control_register(cmds, 1);
}

RT_ON_RESET(weather_reset) { logged = 0; }
