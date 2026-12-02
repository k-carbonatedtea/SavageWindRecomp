#include "actor_live.h"
#include "actor_combat.h"
#include "actor_notice.h"
#include "hle.h"
#include "platform.h"
#include "wire_json.h"
#include "settings.h"
#include "weather.h"
#include "region_atmosphere.h"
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

static void clear(Job *job) {
    free(job->reply);
    *job = (Job){0};
}

RT_ON_RESET(actor_live_reset) {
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
        clear(job);
    } else ready = false;
    pthread_mutex_unlock(&lock);
    return ready;
}

void actor_live_cancel(uint64_t ticket) {
    pthread_mutex_lock(&lock);
    Job *job = find(ticket);
    if (job) clear(job);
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

void actor_live_tick(Cpu *cpu, uint64_t vtable, uint64_t player) {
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
            job->state = DONE;
            continue;
        }
        uint64_t ticket = job->ticket;
        ActorLiveCommand cmd = job->cmd;
        job->state = EXECUTING;
        pthread_mutex_unlock(&lock);
        Json body = {0};
        const char *error;
        if (cmd.atmosphere) {
            const char *key = region_atmosphere_key(cmd.atmosphere_setting);
            error = !key ? "unknown regional atmosphere key" :
                !region_atmosphere_set(cmd.atmosphere_setting) ? "regional atmosphere is not supported by this renderer" : NULL;
            if (!error) {
                text(&body, "{\"atmosphere\":"); string(&body, key);
                text(&body, ",\"status\":");
                string(&body, cmd.atmosphere_setting == REGION_NATURAL ? "released" : "applied");
                text(&body, "}");
                if (cmd.notice[0]) actor_notice_message(cmd.notice);
            }
        } else if (cmd.weather) {
            WeatherResult result = {0};
            error = weather_apply_now(cmd.weather_setting, &result);
            if (!error) {
                text(&body, "{\"weather\":"); string(&body, g_weather_keys[cmd.weather_setting]);
                text(&body, ",\"status\":"); string(&body, result.status);
                if (result.now >= 0) {
                    text(&body, ",\"now\":"); string(&body, g_weather_keys[3 + result.now]);
                }
                text(&body, "}");
                if (cmd.notice[0]) actor_notice_message(cmd.notice);
            }
        } else if (cmd.strike) {
            ActorCombatResult result = {0};
            error = actor_combat_strike(cpu, vtable, cmd.radius, cmd.damage, cmd.defeat, &result);
            if (!error) {
                char counts[112];
                snprintf(counts, sizeof counts, "{\"matched\":%d,\"hit\":%d,\"killed\":%d}",
                         result.matched, result.hit, result.killed);
                text(&body, counts);
                if (result.hit && cmd.notice[0])
                    actor_notice_strike(cmd.notice, result.matched, result.hit, result.killed);
            }
        } else {
            text(&body, "[");
            error = actor_combat_scan(cpu, cmd.radius, enemy_row, &body);
            text(&body, "]");
        }
        text(&body, "\n");
        if (body.bad && !error) error = "response exceeds available space";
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
