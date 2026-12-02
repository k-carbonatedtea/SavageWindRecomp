// Live world queries and actions on the ActorMgr socket. Guest operations run on Link's update thread.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct Cpu Cpu;

typedef struct {
    bool strike, defeat, weather, atmosphere;
    int weather_setting, atmosphere_setting;
    float radius;
    int damage;
    char notice[512];
} ActorLiveCommand;

const char *actor_live_submit(const ActorLiveCommand *cmd, uint64_t *ticket);
bool actor_live_poll(uint64_t ticket, char **reply, const char **error);
void actor_live_cancel(uint64_t ticket);
void actor_live_tick(Cpu *cpu, uint64_t safe_string_vtable, uint64_t player);
