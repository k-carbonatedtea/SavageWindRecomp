// Live world queries and actions on the ActorMgr socket. Combat runs on the native manager update.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "actor_notice_options.h"
#include "actor_inventory.h"
typedef struct Cpu Cpu;

typedef struct {
    bool strike, defeat, weather, atmosphere;
    bool event;
    bool inventory;
    ActorInventoryCommand inventory_command;
    char event_flow[64], event_entry[128];
    int weather_setting, atmosphere_setting;
    unsigned effect_seconds; // zero: keep the selection until another card
    uint64_t effect_token; // external wall-clock owner; never uses the game-time timer
    char finish_notice[512];
    float radius;
    int damage;
    char notice[512];
    ActorNoticeOptions notice_options;
} ActorLiveCommand;

const char *actor_live_submit(const ActorLiveCommand *cmd, uint64_t *ticket);
bool actor_live_poll(uint64_t ticket, char **reply, const char **error);
void actor_live_cancel(uint64_t ticket);
void actor_live_tick(Cpu *cpu, uint64_t safe_string_vtable, uint64_t player);
// Loading/title screens end temporary effects; menus only suspend their game-time countdown.
void actor_live_weather_clear(void);
void actor_live_weather_frame(void); // apply an external expiry while menus suspend gameplay
const char *actor_live_effect_register(const ActorLiveCommand *cmd);
void actor_live_effect_cancel(bool atmosphere, uint64_t token);
const char *actor_live_effect_status(bool atmosphere, uint64_t token, char **reply);
const char *actor_live_effect_end(bool atmosphere, uint64_t token, const char *notice, char **reply);
// Execute one admitted strike, weather or atmosphere card at the playable manager tick.
void actor_live_execute_card(Cpu *cpu, uint64_t player, const ActorLiveCommand *cmd);
