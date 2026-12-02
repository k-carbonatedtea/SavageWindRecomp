#include "actor_live.h"
#include "actor_combat.h"
#include "actor_event.h"
#include "actor_notice.h"
#include "hle.h"
#include "platform.h"
#include "wire_json.h"
#include "settings.h"
#include "weather.h"
#include "region_atmosphere.h"
#include "framepace.h"
#include <math.h>
#include <pthread.h>

enum { WAITING, EXECUTING, DONE };
typedef struct {
    uint64_t ticket, admitted;
    int state;
    ActorLiveCommand cmd;
    char *reply;
    const char *error;
} Job;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Job jobs[4]; // at most one outstanding request per ActorMgr connection
static uint64_t last_player, last_tick, sequence;

typedef struct {
    double remaining;
    int setting;
    uint64_t token;
    bool expire_requested, restored;
    char notice[512];
    ActorNoticeOptions options;
} WeatherTimer;

static pthread_mutex_t weather_lock = PTHREAD_MUTEX_INITIALIZER;
static WeatherTimer weather_timer, atmosphere_timer;
static uint64_t timer_player, timer_frame = UINT64_MAX;

enum { EFFECT_PENDING, EFFECT_ACTIVE, EFFECT_REPLACED, EFFECT_RELEASED, EFFECT_FAILED, EFFECT_CANCELLED };
typedef struct {
    uint64_t token, started_ns, order;
    int state;
    bool atmosphere, started;
} Effect;
// Preserve acknowledgements when several cards execute before the next client poll.
// Pending/active records are never evicted; the shared deck accepts at most 1024 cards.
static Effect effects[2048];
static uint64_t effect_order;

static Effect *effect_find(bool atmosphere, uint64_t token) {
    for (size_t i = 0; i < sizeof effects / sizeof *effects; i++)
        if (effects[i].token == token && effects[i].atmosphere == atmosphere) return &effects[i];
    return NULL;
}

const char *actor_live_effect_register(const ActorLiveCommand *cmd) {
    if (!cmd->effect_token) return NULL;
    pthread_mutex_lock(&weather_lock);
    const char *error = NULL;
    Effect *slot = NULL;
    if (effect_find(cmd->atmosphere, cmd->effect_token)) error = "effect token already exists";
    else {
        for (size_t i = 0; i < sizeof effects / sizeof *effects; i++) {
            Effect *e = &effects[i];
            if (!e->token) { slot = e; break; }
            if (e->state != EFFECT_PENDING && e->state != EFFECT_ACTIVE && (!slot || e->order < slot->order)) slot = e;
        }
        if (!slot) error = "external effect tracking is full";
        else *slot = (Effect){.token=cmd->effect_token, .atmosphere=cmd->atmosphere,
            .state=EFFECT_PENDING, .order=++effect_order};
    }
    pthread_mutex_unlock(&weather_lock);
    return error;
}

void actor_live_effect_cancel(bool atmosphere, uint64_t token) {
    if (!token) return;
    pthread_mutex_lock(&weather_lock);
    Effect *e = effect_find(atmosphere, token);
    if (e && e->state == EFFECT_PENDING) e->state = EFFECT_CANCELLED;
    pthread_mutex_unlock(&weather_lock);
}

const char *actor_live_effect_status(bool atmosphere, uint64_t token, char **reply) {
    static const char *const states[] = {"pending", "active", "replaced", "released", "failed", "cancelled"};
    char body[256];
    pthread_mutex_lock(&weather_lock);
    Effect *e = effect_find(atmosphere, token);
    uint64_t elapsed = e && e->started ? (plat_now_ns() - e->started_ns) / 1000000 : 0;
    snprintf(body, sizeof body,
        "{\"lane\":\"%s\",\"token\":\"%llu\",\"state\":\"%s\",\"started\":%s,\"elapsed_ms\":%llu}\n",
        atmosphere ? "atmosphere" : "weather", (unsigned long long)token, e ? states[e->state] : "unknown",
        e && e->started ? "true" : "false", (unsigned long long)elapsed);
    pthread_mutex_unlock(&weather_lock);
    *reply = strdup(body);
    return *reply ? NULL : "out of memory";
}

const char *actor_live_effect_end(bool atmosphere, uint64_t token, const char *notice, char **reply) {
    pthread_mutex_lock(&weather_lock);
    Effect *e = effect_find(atmosphere, token);
    WeatherTimer *timer = atmosphere ? &atmosphere_timer : &weather_timer;
    bool expired = e && e->state == EFFECT_ACTIVE && timer->token == token;
    if (expired) {
        e->state = EFFECT_RELEASED;
        timer->expire_requested = true;
        snprintf(timer->notice, sizeof timer->notice, "%s", notice);
        timer->options.group = 0;
    } else if (e && e->state == EFFECT_PENDING) e->state = EFFECT_CANCELLED;
    pthread_mutex_unlock(&weather_lock);
    *reply = strdup(expired ? "{\"expired\":true}\n" : "{\"expired\":false}\n");
    return *reply ? NULL : "out of memory";
}

static void weather_expire_locked(bool notices) {
    WeatherTimer *timers[] = {&weather_timer, &atmosphere_timer};
    for (int i = 0; i < 2; i++) {
        WeatherTimer *timer = timers[i];
        if (!timer->expire_requested) continue;
        if (!timer->restored) {
            int current = i ? region_atmosphere_current() : g_settings.weather;
            if (current == timer->setting) {
                if (i) region_atmosphere_set(REGION_NATURAL);
                else weather_set(0);
            }
            timer->restored = true;
        }
        if (notices) {
            if (timer->notice[0]) actor_notice_message(timer->notice, timer->options);
            *timer = (WeatherTimer){0};
        }
    }
}

void actor_live_weather_frame(void) {
    pthread_mutex_lock(&weather_lock);
    weather_expire_locked(false);
    pthread_mutex_unlock(&weather_lock);
}

static void weather_clear_locked(bool cancel_pending) {
    if ((weather_timer.remaining > 0 || weather_timer.token) && !weather_timer.restored && g_settings.weather == weather_timer.setting) weather_set(0);
    if ((atmosphere_timer.remaining > 0 || atmosphere_timer.token) && !atmosphere_timer.restored && region_atmosphere_current() == atmosphere_timer.setting)
        region_atmosphere_set(REGION_NATURAL);
    for (size_t i = 0; i < sizeof effects / sizeof *effects; i++)
        if (effects[i].token && (effects[i].state == EFFECT_ACTIVE || (cancel_pending && effects[i].state == EFFECT_PENDING)))
            effects[i].state = EFFECT_CANCELLED;
    weather_timer = atmosphere_timer = (WeatherTimer){0};
    timer_player = 0;
    timer_frame = UINT64_MAX;
}

void actor_live_weather_clear(void) {
    pthread_mutex_lock(&weather_lock);
    weather_clear_locked(true);
    pthread_mutex_unlock(&weather_lock);
}

static void weather_start_locked(const ActorLiveCommand *cmd) {
    WeatherTimer *timer = cmd->weather ? &weather_timer : &atmosphere_timer;
    int setting = cmd->weather ? cmd->weather_setting : cmd->atmosphere_setting;
    Effect *previous = timer->token ? effect_find(cmd->atmosphere, timer->token) : NULL;
    if (previous && previous->state == EFFECT_ACTIVE) previous->state = EFFECT_REPLACED;
    *timer = (WeatherTimer){0};
    if (cmd->effect_token) {
        Effect *e = effect_find(cmd->atmosphere, cmd->effect_token);
        e->state = setting ? EFFECT_ACTIVE : EFFECT_RELEASED;
        e->started = true;
        e->started_ns = plat_now_ns();
        if (setting) {
            timer->token = cmd->effect_token;
            timer->setting = setting;
            timer->options = cmd->notice_options;
        }
    }
    if (!cmd->effect_token && cmd->effect_seconds && setting) {
        timer->remaining = cmd->effect_seconds;
        timer->setting = setting;
        memcpy(timer->notice, cmd->finish_notice, sizeof timer->notice);
        timer->options = cmd->notice_options;
    }
}

static void weather_timers_tick(uint64_t player) {
    if (!player) return; // Native menus/events suspend playable manager updates.
    pthread_mutex_lock(&weather_lock);
    if (timer_player && timer_player != player) weather_clear_locked(false);
    timer_player = player;
    weather_expire_locked(true);
    uint64_t frame = framepace_game_frame();
    if (frame != timer_frame) {
        timer_frame = frame;
        double step = framepace_game_delta();
        if (isfinite(step) && step > 0) {
            WeatherTimer *timers[] = {&weather_timer, &atmosphere_timer};
            for (int i = 0; i < 2; i++) {
                WeatherTimer *timer = timers[i];
                if (timer->token && (i ? region_atmosphere_current() : g_settings.weather) != timer->setting) {
                    Effect *e = effect_find(i != 0, timer->token);
                    if (e && e->state == EFFECT_ACTIVE) e->state = EFFECT_REPLACED;
                    *timer = (WeatherTimer){0};
                    continue;
                }
                if (timer->remaining <= 0) continue;
                int current = i ? region_atmosphere_current() : g_settings.weather;
                if (current != timer->setting) { *timer = (WeatherTimer){0}; continue; }
                timer->remaining -= step;
                if (timer->remaining > 0.000001) continue;
                if (i) region_atmosphere_set(REGION_NATURAL);
                else weather_set(0);
                LOG("[actor-card] %s timed effect finished\n", i ? "ATMOSPHERE" : "WEATHER");
                if (timer->notice[0]) {
                    // An expiry is a later event, separate from the deck's initial banner group.
                    timer->options.group = 0;
                    actor_notice_message(timer->notice, timer->options);
                }
                *timer = (WeatherTimer){0};
            }
        }
    }
    pthread_mutex_unlock(&weather_lock);
}

static void clear(Job *job) {
    free(job->reply);
    *job = (Job){0};
}

RT_ON_RESET(actor_live_reset) {
    actor_live_weather_clear();
    pthread_mutex_lock(&weather_lock);
    memset(effects, 0, sizeof effects);
    effect_order = 0;
    pthread_mutex_unlock(&weather_lock);
    pthread_mutex_lock(&lock);
    last_player = last_tick = 0;
    for (size_t i = 0; i < sizeof jobs / sizeof *jobs; i++) clear(&jobs[i]);
    pthread_mutex_unlock(&lock);
}

const char *actor_live_submit(const ActorLiveCommand *cmd, uint64_t *ticket) {
    pthread_mutex_lock(&lock);
    uint64_t now = plat_now_ns();
    const char *error = "live action queue is full";
    if (!last_player || now - last_tick > 1000000000ull)
        error = cmd->weather || cmd->atmosphere ? "no playable world for weather changes" : "no playable world for enemy actions";
    else for (size_t i = 0; i < sizeof jobs / sizeof *jobs; i++) {
        if (jobs[i].ticket) continue;
        *ticket = ++sequence;
        jobs[i] = (Job){.ticket=*ticket, .admitted=now, .cmd=*cmd};
        error = NULL;
        break;
    }
    pthread_mutex_unlock(&lock);
    return error;
}

static Job *find(uint64_t ticket) {
    for (size_t i = 0; i < sizeof jobs / sizeof *jobs; i++) if (jobs[i].ticket == ticket) return &jobs[i];
    return NULL;
}

bool actor_live_poll(uint64_t ticket, char **reply, const char **error) {
    pthread_mutex_lock(&lock);
    Job *job = find(ticket);
    bool ready = true;
    if (!job) *error = "world action was cancelled";
    else if (job->state == DONE) {
        *error = job->error;
        *reply = job->reply;
        job->reply = NULL;
        clear(job);
    } else if (job->state == WAITING && plat_now_ns() - job->admitted > 2000000000ull) {
        *error = "world update timed out";
        actor_live_effect_cancel(job->cmd.atmosphere, job->cmd.effect_token);
        clear(job);
    } else ready = false;
    pthread_mutex_unlock(&lock);
    return ready;
}

void actor_live_cancel(uint64_t ticket) {
    pthread_mutex_lock(&lock);
    Job *job = find(ticket);
    if (job) {
        actor_live_effect_cancel(job->cmd.atmosphere, job->cmd.effect_token);
        clear(job);
    }
    pthread_mutex_unlock(&lock);
}

static void enemy_row(const char *actor, const char *name, float distance, void *user) {
    Json *rows = user;
    if (rows->len > 1) text(rows, ",");
    text(rows, "{\"actor\":"); string(rows, actor);
    text(rows, ",\"name\":"); string(rows, name && *name ? name : actor);
    // Keep the wire decimal separator independent of the host locale.
    double meters = floor((double)distance);
    char value[80];
    snprintf(value, sizeof value, ",\"distance\":%.0f.%02d}", meters, (int)((distance - meters) * 100));
    text(rows, value);
}

static const char *execute(Cpu *cpu, uint64_t vtable, const ActorLiveCommand *cmd, Json *body) {
    const char *error;
    if (cmd->inventory) {
        int changed = 0;
        bool pending = false;
        error = actor_inventory_execute(cpu, &cmd->inventory_command, cmd->notice, cmd->notice_options, &changed, &pending);
        if (!error) {
            char result[96];
            snprintf(result, sizeof result, "{\"inventory\":\"%s\",\"changed\":%d,\"pending\":%s}",
                cmd->inventory_command.remove ? "remove" : "add", changed, pending ? "true" : "false");
            text(body, result);
        }
    } else if (cmd->event) {
        error = actor_event_start(cpu, cmd->event_flow, cmd->event_entry);
        if (!error) {
            text(body, "{\"event\":"); string(body, cmd->event_flow);
            text(body, ",\"entry\":"); string(body, cmd->event_entry);
            text(body, ",\"status\":\"requested\"}");
            if (cmd->notice[0]) actor_notice_message(cmd->notice, cmd->notice_options);
        }
    } else if (cmd->weather || cmd->atmosphere) {
        pthread_mutex_lock(&weather_lock);
        Effect *effect = cmd->effect_token ? effect_find(cmd->atmosphere, cmd->effect_token) : NULL;
        if (cmd->effect_token && (!effect || effect->state != EFFECT_PENDING)) {
            pthread_mutex_unlock(&weather_lock);
            return "external effect was cancelled or already executed";
        }
        weather_expire_locked(true);
        if (cmd->atmosphere) {
            const char *key = region_atmosphere_key(cmd->atmosphere_setting);
            error = !key ? "unknown regional atmosphere key" :
                !region_atmosphere_set(cmd->atmosphere_setting) ? "regional atmosphere is not supported by this renderer" : NULL;
            if (!error) {
                weather_start_locked(cmd);
                text(body, "{\"atmosphere\":"); string(body, key);
                text(body, ",\"status\":");
                string(body, cmd->atmosphere_setting == REGION_NATURAL ? "released" : "applied");
                text(body, "}");
                if (cmd->notice[0]) actor_notice_message(cmd->notice, cmd->notice_options);
            }
        } else {
            WeatherResult result = {0};
            error = weather_apply_now(cmd->weather_setting, &result);
            if (!error) {
                weather_start_locked(cmd);
                text(body, "{\"weather\":"); string(body, g_weather_keys[cmd->weather_setting]);
                text(body, ",\"status\":"); string(body, result.status);
                if (result.now >= 0) {
                    text(body, ",\"now\":"); string(body, g_weather_keys[3 + result.now]);
                }
                text(body, "}");
                if (cmd->notice[0]) actor_notice_message(cmd->notice, cmd->notice_options);
            }
        }
        if (error && effect) effect->state = EFFECT_FAILED;
        pthread_mutex_unlock(&weather_lock);
    } else if (cmd->strike) {
        ActorCombatResult result = {0};
        error = actor_combat_strike(cpu, vtable, cmd->radius, cmd->damage, cmd->defeat, &result);
        if (!error) {
            char counts[112];
            snprintf(counts, sizeof counts, "{\"matched\":%d,\"hit\":%d,\"killed\":%d}",
                     result.matched, result.hit, result.killed);
            text(body, counts);
            if (result.hit && cmd->notice[0])
                actor_notice_strike(cmd->notice, result.matched, result.hit, result.killed, cmd->notice_options);
        }
    } else {
        text(body, "[");
        error = actor_combat_scan(cpu, cmd->radius, enemy_row, body);
        text(body, "]");
    }
    text(body, "\n");
    if (body->bad && !error) error = "response exceeds available space";
    return error;
}

// Called once for the shared FIFO head, from the same manager update as live combat.
void actor_live_execute_card(Cpu *cpu, uint64_t player, const ActorLiveCommand *cmd) {
    if (player && (cmd->weather || cmd->atmosphere)) {
        pthread_mutex_lock(&weather_lock);
        if (timer_player && timer_player != player) weather_clear_locked(false);
        timer_player = player;
        pthread_mutex_unlock(&weather_lock);
    }
    Json result = {0};
    const char *action = cmd->inventory ? "INVENTORY" : cmd->event ? "EVENT" : cmd->atmosphere ? "ATMOSPHERE" : cmd->weather ? "WEATHER" : "STRIKE";
    const char *error = player ? execute(cpu, 0, cmd, &result) : "no playable world";
    if (error) LOG("[actor-card] %s ERROR %s\n", action, error);
    else LOG("[actor-card] %s %s", action, result.s);
    free(result.s);
}

void actor_live_tick(Cpu *cpu, uint64_t vtable, uint64_t player) {
    weather_timers_tick(player);
    pthread_mutex_lock(&lock);
    uint64_t now = plat_now_ns();
    bool changed = !player || player != last_player;
    last_player = player;
    last_tick = now;
    for (size_t i = 0; i < sizeof jobs / sizeof *jobs; i++) {
        Job *job = &jobs[i];
        if (!job->ticket || job->state != WAITING) continue;
        if (changed || now - job->admitted > 2000000000ull) {
            job->error = "playable world changed or timed out";
            actor_live_effect_cancel(job->cmd.atmosphere, job->cmd.effect_token);
            job->state = DONE;
            continue;
        }
        uint64_t ticket = job->ticket;
        ActorLiveCommand cmd = job->cmd;
        job->state = EXECUTING;
        pthread_mutex_unlock(&lock);
        Json body = {0};
        const char *error = execute(cpu, vtable, &cmd, &body);
        pthread_mutex_lock(&lock);
        if (job->ticket == ticket) {
            job->state = DONE;
            job->error = error;
            if (!error) { job->reply = body.s; body.s = NULL; }
        }
        free(body.s);
    }
    pthread_mutex_unlock(&lock);
}
