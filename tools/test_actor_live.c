// Exercise the asynchronous socket/game-thread hand-off without a guest binary.
#include <assert.h>
#include "../runtime/hle.h"
#undef RT_ON_RESET
#define RT_ON_RESET(fn) static void fn(void)
#include "../runtime/actor_live.c"

uint64_t rt_log_bytes;  // (rt.h's LOG: runtime/dispatch.c)
void rt_log_capped(void) {}

const char *actor_inventory_execute(Cpu *cpu, const ActorInventoryCommand *command, const char *notice,
    ActorNoticeOptions options, int *changed, bool *pending) { assert(0); return "unexpected inventory call"; }

static int event_calls;
const char *actor_event_start(Cpu *cpu, const char *flow, const char *entry) {
    (void)cpu;
    assert(!strcmp(flow, "Synthetic_Event") && !strcmp(entry, "Synthetic_Entry"));
    event_calls++;
    return NULL;
}

static uint64_t now = 1;
static int scans, strikes, notices;
static uint64_t expected_vtable = 32;
static int weather_changes, weather_notices;
static bool weather_error;
static int atmosphere_changes;
static bool atmosphere_unsupported;
Settings g_settings;
static uint64_t game_frame;
static float game_delta;
static int current_atmosphere, releases, finish_notices;
static ActorNoticeOptions finish_options;
uint64_t framepace_game_frame(void) { return game_frame; }
float framepace_game_delta(void) { return game_delta; }
int region_atmosphere_current(void) { return current_atmosphere; }
bool weather_set(int setting) {
    g_settings.weather = setting;
    if (!setting) releases++;
    return true;
}
const char *region_atmosphere_key(int mode) {
    static const char *const keys[] = {"region", "sand_dust", "dense_fog", "heat_haze"};
    return mode >= 0 && mode < 4 ? keys[mode] : NULL;
}
bool region_atmosphere_set(int mode) {
    assert(mode == REGION_DENSE_FOG || mode == REGION_NATURAL);
    atmosphere_changes++;
    if (!atmosphere_unsupported) current_atmosphere = mode;
    return !atmosphere_unsupported;
}
static const char *weather_status = "applied";
const char *const g_weather_keys[WEATHER_COUNT] = {"game", "no_rain", "no_storms", "clear", "cloudy", "rain",
    "heavy_rain", "snow", "heavy_snow", "thunderstorm", "thunder_rain", "sun_shower"};
uint64_t plat_now_ns(void) { return now; }
const char *weather_apply_now(int setting, WeatherResult *result) {
    assert(setting == 5);
    weather_changes++;
    if (!weather_error) g_settings.weather = setting;
    *result = (WeatherResult){.status=weather_status, .now=2};
    return weather_error ? "no world for weather changes" : NULL;
}
void actor_notice_message(const char *message, ActorNoticeOptions options) {
    if (!strcmp(message, "finished")) {
        finish_notices++;
        finish_options = options;
        return;
    }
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
    assert(vt == expected_vtable && radius == 50 && !defeat && damage == 7);
    strikes++;
    *out = (ActorCombatResult){.matched=4, .hit=3, .killed=2};
    return NULL;
}
void actor_notice_strike(const char *message, int matched, int hit, int killed, ActorNoticeOptions options) {
    assert(!strcmp(message, "{hit}") && matched == 4 && hit == 3 && killed == 2);
    notices++;
}

static void check_effect(bool atmosphere, uint64_t token, const char *state, bool started, uint64_t elapsed) {
    char *reply = NULL, expected[256];
    assert(!actor_live_effect_status(atmosphere, token, &reply));
    snprintf(expected, sizeof expected,
        "{\"lane\":\"%s\",\"token\":\"%llu\",\"state\":\"%s\",\"started\":%s,\"elapsed_ms\":%llu}\n",
        atmosphere ? "atmosphere" : "weather", (unsigned long long)token, state,
        started ? "true" : "false", (unsigned long long)elapsed);
    assert(!strcmp(reply, expected));
    free(reply);
}

static void end_effect(bool atmosphere, uint64_t token, bool expired) {
    char *reply = NULL;
    assert(!actor_live_effect_end(atmosphere, token, "finished", &reply));
    assert(!strcmp(reply, expired ? "{\"expired\":true}\n" : "{\"expired\":false}\n"));
    free(reply);
}

static void external_effects(void) {
    actor_live_reset();
    weather_error = atmosphere_unsupported = false;
    actor_live_tick(NULL, 0, 4);
    ActorLiveCommand rain = {.weather=true, .weather_setting=5, .effect_token=101,
        .notice_options={.group=42, .silent=true, .duration_ms=1500}};
    ActorLiveCommand fog = {.atmosphere=true, .atmosphere_setting=REGION_DENSE_FOG, .effect_token=102};
    assert(!actor_live_effect_register(&rain));
    assert(!actor_live_effect_register(&fog));
    assert(actor_live_effect_register(&rain));
    now += 3600000000000ull; // A menu-queued request has no start time yet.
    actor_live_weather_frame();
    check_effect(false, 101, "pending", false, 0);
    check_effect(true, 102, "pending", false, 0);
    actor_live_execute_card(NULL, 4, &rain);
    actor_live_execute_card(NULL, 4, &fog);
    check_effect(false, 101, "active", true, 0);
    check_effect(true, 102, "active", true, 0);
    now += 5500000000ull;
    check_effect(false, 101, "active", true, 5500);
    // No game timer is armed for externally owned cards, at every frame rate.
    const int rates[] = {30, 60, 90, 120};
    for (size_t rate = 0; rate < sizeof rates / sizeof *rates; rate++) {
        game_delta = 1.0f / rates[rate];
        for (int i = 0; i < rates[rate] * 10; i++) {
            game_frame++;
            actor_live_tick(NULL, 0, 4);
        }
        assert(g_settings.weather == 5 && current_atmosphere == REGION_DENSE_FOG);
    }
    int before = finish_notices;
    end_effect(false, 101, true);
    end_effect(false, 101, false); // Network retry must not duplicate the completion.
    assert(g_settings.weather == 5 && finish_notices == before);
    actor_live_weather_frame(); // Still in a menu: settings restore, HUD stays deferred.
    actor_live_weather_frame();
    assert(!g_settings.weather && current_atmosphere == REGION_DENSE_FOG && finish_notices == before);
    actor_live_tick(NULL, 0, 0);
    assert(finish_notices == before);
    actor_live_tick(NULL, 0, 4);
    assert(finish_notices == before + 1 && finish_options.group == 0 && finish_options.silent);
    check_effect(false, 101, "released", true, 5500);
    end_effect(true, 102, true);
    actor_live_weather_frame();
    assert(current_atmosphere == REGION_NATURAL && finish_notices == before + 1);
    actor_live_tick(NULL, 0, 4);
    assert(finish_notices == before + 2);

    rain.effect_token = 103;
    assert(!actor_live_effect_register(&rain));
    actor_live_execute_card(NULL, 4, &rain);
    rain.effect_token = 104; // A same-setting replacement still owns a different token.
    assert(!actor_live_effect_register(&rain));
    actor_live_execute_card(NULL, 4, &rain);
    check_effect(false, 103, "replaced", true, 0);
    end_effect(false, 103, false);
    actor_live_weather_frame();
    assert(g_settings.weather == 5 && finish_notices == before + 2);
    end_effect(false, 104, true);
    // The next card applies after any requested expiry; the old token cannot reset it later.
    rain.effect_token = 105;
    assert(!actor_live_effect_register(&rain));
    actor_live_execute_card(NULL, 4, &rain);
    actor_live_weather_frame();
    assert(g_settings.weather == 5 && finish_notices == before + 3);
    end_effect(false, 104, false);
    actor_live_weather_frame();
    assert(g_settings.weather == 5);

    // Closing the generator while paused cancels admitted cards before they start.
    rain.effect_token = 106;
    assert(!actor_live_effect_register(&rain));
    end_effect(false, 106, false);
    int changes = weather_changes;
    actor_live_execute_card(NULL, 4, &rain);
    assert(weather_changes == changes);
    check_effect(false, 106, "cancelled", false, 0);
    check_effect(true, 999, "unknown", false, 0);
    end_effect(true, 999, false);

    // A legacy card and a manual selection both invalidate the previous owner.
    rain.effect_token = 0;
    actor_live_execute_card(NULL, 4, &rain);
    end_effect(false, 105, false);
    assert(g_settings.weather == 5);
    rain.effect_token = 107;
    assert(!actor_live_effect_register(&rain));
    actor_live_execute_card(NULL, 4, &rain);
    g_settings.weather = 3;
    game_frame++;
    actor_live_tick(NULL, 0, 4);
    check_effect(false, 107, "replaced", true, 0);
    end_effect(false, 107, false);
    actor_live_weather_frame();
    assert(g_settings.weather == 3);

    fog.effect_token = 108;
    atmosphere_unsupported = true;
    assert(!actor_live_effect_register(&fog));
    actor_live_execute_card(NULL, 4, &fog);
    check_effect(true, 108, "failed", false, 0);
    atmosphere_unsupported = false;
    fog.effect_token = 109;
    assert(!actor_live_effect_register(&fog));
    actor_live_tick(NULL, 0, 5); // A new world's admitted card survives retiring the old owner.
    check_effect(true, 109, "pending", false, 0);
    actor_live_execute_card(NULL, 5, &fog);
    check_effect(true, 109, "active", true, 0);
    fog.effect_token = 110;
    assert(!actor_live_effect_register(&fog));
    actor_live_weather_clear();
    check_effect(true, 109, "cancelled", true, 0);
    check_effect(true, 110, "cancelled", false, 0);
    actor_live_execute_card(NULL, 5, &fog);
    assert(current_atmosphere == REGION_NATURAL);
    actor_live_reset();
    check_effect(false, 101, "unknown", false, 0);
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
    // The shared FIFO calls its head once without a live ticket. Live polling
    // and later manager ticks must not repeat the card or enqueue its notice again.
    expected_vtable = 0;
    weather_error = atmosphere_unsupported = false;
    actor_live_execute_card(NULL, 3, &cmd);
    cmd = (ActorLiveCommand){.weather=true,.weather_setting=5,.notice="weather %n {count}"};
    actor_live_execute_card(NULL, 0, &cmd);
    actor_live_execute_card(NULL, 3, &cmd);
    cmd = (ActorLiveCommand){.strike=true,.radius=50,.damage=7,.notice="{hit}"};
    actor_live_execute_card(NULL, 3, &cmd);
    actor_live_tick(NULL, 0, 3);
    actor_live_tick(NULL, 0, 3);
    assert(strikes == 2 && notices == 2);
    assert(atmosphere_changes == 4 && weather_changes == 4 && weather_notices == 4);
    // Count native game seconds at every supported comparison rate, once per
    // game frame; duplicate manager calls and menu frames spend no duration.
    const int rates[] = {30, 60, 90, 120};
    for (unsigned rate = 0; rate < sizeof rates / sizeof *rates; rate++) {
        actor_live_reset();
        game_frame = 0;
        game_delta = 1.0f / rates[rate];
        actor_live_tick(NULL, 0, 3);
        cmd = (ActorLiveCommand){.weather=true, .weather_setting=5, .effect_seconds=2,
            .notice="weather %n {count}", .finish_notice="finished",
            .notice_options={.group=42,.duration_ms=1500,.silent=true}};
        actor_live_execute_card(NULL, 3, &cmd);
        int before = finish_notices;
        for (int frame = 1; frame < rates[rate] * 2; frame++) {
            game_frame++;
            actor_live_tick(NULL, 0, 3);
            actor_live_tick(NULL, 0, 3);
        }
        assert(g_settings.weather == 5 && finish_notices == before);
        for (int frame = 0; frame < 100; frame++) {
            game_frame++;
            actor_live_tick(NULL, 0, 0);
        }
        assert(g_settings.weather == 5 && finish_notices == before);
        game_frame++;
        actor_live_tick(NULL, 0, 3);
        assert(!g_settings.weather && finish_notices == before + 1);
        assert(!finish_options.group && finish_options.duration_ms == 1500 && finish_options.silent);
    }
    // Weather and visual atmosphere expire independently. A later card owns
    // its channel and cancels the old completion, even if it is permanent.
    game_delta = 1;
    cmd = (ActorLiveCommand){.weather=true,.weather_setting=5,.effect_seconds=1,.finish_notice="finished"};
    actor_live_execute_card(NULL, 3, &cmd);
    ActorLiveCommand fog = {.atmosphere=true,.atmosphere_setting=REGION_DENSE_FOG,.effect_seconds=2,.finish_notice="finished"};
    actor_live_execute_card(NULL, 3, &fog);
    int before = finish_notices;
    game_frame++;
    actor_live_tick(NULL, 0, 3);
    assert(!g_settings.weather && current_atmosphere == REGION_DENSE_FOG && finish_notices == before + 1);
    fog.effect_seconds = 0;
    actor_live_execute_card(NULL, 3, &fog);
    game_frame++;
    actor_live_tick(NULL, 0, 3);
    assert(current_atmosphere == REGION_DENSE_FOG && finish_notices == before + 1);
    actor_live_execute_card(NULL, 3, &cmd);
    actor_live_weather_clear();
    assert(!g_settings.weather && current_atmosphere == REGION_DENSE_FOG);
    actor_live_execute_card(NULL, 3, &cmd);
    game_frame++;
    actor_live_tick(NULL, 0, 4);
    assert(!g_settings.weather && finish_notices == before + 1);
    actor_live_execute_card(NULL, 4, &cmd);
    actor_live_reset();
    assert(!g_settings.weather && finish_notices == before + 1 && releases > 0);
    cmd = (ActorLiveCommand){.event=true,.event_flow="Synthetic_Event",.event_entry="Synthetic_Entry"};
    actor_live_execute_card(NULL, 4, &cmd);
    assert(event_calls == 1);
    external_effects();
    puts("actor live requests: replies, cancellation, timeout, world changes, exactly-once strikes, weather, atmosphere and named events passed");
}
