// The existing weather fields in synthetic memory; no game code or files.
#include <assert.h>
#include <stdio.h>
#include "../runtime/hle.h"
#undef RT_ON_RESET
#define RT_ON_RESET(fn) static void fn(void)
#include "../runtime/weather.c"

Settings g_settings;
GameSites g_site;
uint64_t rt_log_bytes;
void rt_log_capped(void) { assert(0); }
static unsigned forecast_options;
unsigned settings_weather_forecast_options(void) { return forecast_options; }
unsigned settings_take_weather_refresh(void) {
    unsigned previous = forecast_options;
    forecast_options &= ~FORECAST_REFRESH_PENDING;
    return previous;
}
void guest_call(Cpu *c, uint64_t addr) { (void)c; (void)addr; assert(0); }
const char *const g_weather_keys[WEATHER_COUNT] = {"game", "no_rain", "no_storms", "clear", "cloudy", "rain",
    "heavy_rain", "snow", "heavy_snow", "thunderstorm", "thunder_rain", "sun_shower"};
void control_register(const ControlCmd *cmds, int count) { (void)cmds; (void)count; }
void control_fail(ControlReply *r, const char *fmt, ...) { (void)r; (void)fmt; }
void control_text(ControlReply *r, const char *fmt, ...) { (void)r; (void)fmt; }
void control_field_str(ControlReply *r, const char *key, const char *value) { (void)r; (void)key; (void)value; }

int main(void) {
    union { uint64_t alignment; uint8_t bytes[0x800]; } memory = {0};
    uint64_t manager = (uintptr_t)memory.bytes;
    WeatherResult result = {0};
    assert(weather_find("CLEAR") == -1 && weather_find("3") == -1);
    assert(!weather_set(-1) && !weather_set(WEATHER_COUNT));
    assert(weather_set(5));
    assert(weather_apply_now(3, &result) && g_settings.weather == 5);
    g_site.world_mgr = (uintptr_t)&manager;
    assert(weather_apply_now(3, &result) && g_settings.weather == 5);
    *(uint32_t *)(memory.bytes + 0x5c0) = 1;
    for (int i = 0; i < WEATHER_COUNT; i++) assert(weather_find(g_weather_keys[i]) == i);
    for (int i = 3; i < WEATHER_COUNT; i++) {
        memory.bytes[0x7d1] = 255;
        assert(!weather_apply_now(i, &result));
        assert(!strcmp(result.status, "applied") && result.now == i - 3);
        assert(g_settings.weather == i && memory.bytes[0x7d1] == i - 3);
        assert(*(int32_t *)(memory.bytes + 0x794) == 4);
    }
    assert(!weather_apply_now(0, &result));
    assert(!strcmp(result.status, "released") && memory.bytes[0x7d1] == 8);
    memory.bytes[0x7d6] = 1;
    assert(!weather_apply_now(5, &result));
    assert(!strcmp(result.status, "cutscene_deferred") && memory.bytes[0x7d1] == 8);
    weather_frame();
    assert(memory.bytes[0x7d1] == 8);
    memory.bytes[0x7d6] = 0;
    weather_frame();
    assert(memory.bytes[0x7d1] == 2);
    for (int i = 0; i < 9; i++) {
        memory.bytes[0x7d1] = i;
        assert(!weather_apply_now(1, &result) && !strcmp(result.status, "filter_set"));
        assert(result.now == (i == 2 || i == 3 || i == 6 || i == 7 || i == 8 ? 1 : i));
        memory.bytes[0x7d1] = i;
        assert(!weather_apply_now(2, &result) && !strcmp(result.status, "filter_set"));
        assert(result.now == (i == 6 ? 1 : i == 7 ? 2 : i));
    }
    assert(weather_apply_now(12, &result) && g_settings.weather == 2);
    // An immediate weather override and its release must leave the pending forecast change intact.
    forecast_options = FORECAST_NEVER | FORECAST_REFRESH_PENDING;
    assert(!weather_apply_now(5, &result) && result.now == 2);
    memory.bytes[0x7d1] = 255;
    assert(!weather_apply_now(0, &result) && result.now == -1);
    assert(forecast_options == (FORECAST_NEVER | FORECAST_REFRESH_PENDING));
    assert(rt_weather_forecast(75, 50, 10, 30, 9, 2) == 0);
    logged = 8;
    weather_reset();
    assert(!logged && forecast_options == FORECAST_NEVER);
    puts("weather: strict keys, all modes, filters, release, cutscene deferral and no-world refusal passed");
}
