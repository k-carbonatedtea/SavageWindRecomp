// Exercise the asynchronous socket/game-thread hand-off without a guest binary.
#include <assert.h>
#include "../runtime/hle.h"
#undef RT_ON_RESET
#define RT_ON_RESET(fn) static void fn(void)
#include "../runtime/actor_live.c"

static uint64_t now = 1;
static int scans, strikes, notices;
static int weather_changes, weather_notices;
static bool weather_error;
static int atmosphere_changes;
static bool atmosphere_unsupported;
const char *region_atmosphere_key(int mode) {
    static const char *const keys[] = {"region", "sand_dust", "dense_fog", "heat_haze"};
    return mode >= 0 && mode < 4 ? keys[mode] : NULL;
}
bool region_atmosphere_set(int mode) {
    assert(mode == REGION_DENSE_FOG || mode == REGION_NATURAL);
    atmosphere_changes++;
    return !atmosphere_unsupported;
}
static const char *weather_status = "applied";
const char *const g_weather_keys[WEATHER_COUNT] = {"game", "no_rain", "no_storms", "clear", "cloudy", "rain",
    "heavy_rain", "snow", "heavy_snow", "thunderstorm", "thunder_rain", "sun_shower"};
uint64_t plat_now_ns(void) { return now; }
const char *weather_apply_now(int setting, WeatherResult *result) {
    assert(setting == 5);
    weather_changes++;
    *result = (WeatherResult){.status=weather_status, .now=2};
    return weather_error ? "no world for weather changes" : NULL;
}
void actor_notice_message(const char *message) {
    assert(!strcmp(message, "weather %n {count}"));
    weather_notices++;
}

const char *actor_combat_scan(Cpu *cpu, float radius, ActorCombatVisitor visit, void *user) {
    (void)cpu;
    assert(radius == 50);
    scans++;
    visit("Enemy_Test", "test\"name", 3.25f, user);
    return NULL;
}
const char *actor_combat_strike(Cpu *cpu, uint64_t vt, float radius, int damage, bool defeat, ActorCombatResult *out) {
    (void)cpu;
    assert(vt == 32 && radius == 50 && !defeat && damage == 7);
    strikes++;
    *out = (ActorCombatResult){.matched=4, .hit=3, .killed=2};
    return NULL;
}
void actor_notice_strike(const char *message, int matched, int hit, int killed) {
    assert(!strcmp(message, "{hit}") && matched == 4 && hit == 3 && killed == 2);
    notices++;
}
int main(void) {
    ActorLiveCommand cmd = {.radius=50};
    uint64_t t = 0;
    char *reply = NULL;
    const char *error = NULL;
    actor_live_reset();
    assert(actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 1);
    assert(!actor_live_submit(&cmd, &t));
    assert(!actor_live_poll(t, &reply, &error));
    actor_live_tick(NULL, 32, 1);
    assert(actor_live_poll(t, &reply, &error) && !error);
    assert(!strcmp(reply, "[{\"actor\":\"Enemy_Test\",\"name\":\"test\\\"name\",\"distance\":3.25}]\n"));
    free(reply);
    cmd = (ActorLiveCommand){.strike=true,.radius=50,.damage=7,.notice="{hit}"};
    assert(!actor_live_submit(&cmd, &t));
    actor_live_cancel(t);
    actor_live_tick(NULL, 32, 1);
    assert(!actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 2); // another Link, no effect on the new world
    assert(actor_live_poll(t, &reply, &error) && error);
    assert(!actor_live_submit(&cmd, &t));
    now += 3000000000ull;
    assert(actor_live_poll(t, &reply, &error) && error);
    actor_live_tick(NULL, 32, 2);
    assert(!actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 2);
    actor_live_tick(NULL, 32, 2);
    assert(actor_live_poll(t, &reply, &error) && !error);
    assert(!strcmp(reply, "{\"matched\":4,\"hit\":3,\"killed\":2}\n"));
    free(reply);
    assert(scans == 1 && strikes == 1 && notices == 1);
    cmd = (ActorLiveCommand){.weather=true,.weather_setting=5,.notice="weather %n {count}"};
    assert(!actor_live_submit(&cmd, &t));
    assert(!actor_live_poll(t, &reply, &error) && !weather_changes);
    actor_live_tick(NULL, 32, 2);
    actor_live_tick(NULL, 32, 2);
    assert(actor_live_poll(t, &reply, &error) && !error);
    assert(!strcmp(reply, "{\"weather\":\"rain\",\"status\":\"applied\",\"now\":\"rain\"}\n"));
    free(reply);
    assert(weather_changes == 1 && weather_notices == 1);
    weather_status = "cutscene_deferred";
    cmd.notice[0] = 0;
    assert(!actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 2);
    assert(actor_live_poll(t, &reply, &error) && !error);
    assert(strstr(reply, "\"status\":\"cutscene_deferred\""));
    free(reply);
    weather_error = true;
    strcpy(cmd.notice, "weather %n {count}");
    assert(!actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 2);
    reply = NULL;
    assert(actor_live_poll(t, &reply, &error) && error && !reply);
    assert(weather_changes == 3 && weather_notices == 1);
    assert(!actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 3);
    assert(actor_live_poll(t, &reply, &error) && error);
    assert(weather_changes == 3);
    cmd = (ActorLiveCommand){.atmosphere=true,.atmosphere_setting=REGION_DENSE_FOG,.notice="weather %n {count}"};
    assert(!actor_live_submit(&cmd, &t));
    assert(!actor_live_poll(t, &reply, &error) && !atmosphere_changes);
    actor_live_tick(NULL, 32, 3);
    actor_live_tick(NULL, 32, 3);
    assert(actor_live_poll(t, &reply, &error) && !error);
    assert(!strcmp(reply, "{\"atmosphere\":\"dense_fog\",\"status\":\"applied\"}\n"));
    free(reply);
    assert(atmosphere_changes == 1 && weather_notices == 2);
    cmd.atmosphere_setting = REGION_NATURAL;
    cmd.notice[0] = 0;
    assert(!actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 3);
    assert(actor_live_poll(t, &reply, &error) && !error);
    assert(!strcmp(reply, "{\"atmosphere\":\"region\",\"status\":\"released\"}\n"));
    free(reply);
    atmosphere_unsupported = true;
    strcpy(cmd.notice, "weather %n {count}");
    assert(!actor_live_submit(&cmd, &t));
    actor_live_tick(NULL, 32, 3);
    reply = NULL;
    assert(actor_live_poll(t, &reply, &error) && error && !reply);
    assert(atmosphere_changes == 3 && weather_notices == 2);
    actor_live_reset();
    assert(actor_live_submit(&cmd, &t));
    puts("actor live requests: replies, cancellation, timeout, world changes, exactly-once strikes, weather and atmosphere passed");
}
