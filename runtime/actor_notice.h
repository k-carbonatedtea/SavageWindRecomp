#pragma once
#include "actor_spawn.h"

#include "cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

void actor_notice_spawned(Cpu *c, const char *actor, int count);
void actor_notice_spawned_with(Cpu *c, const char *actor, int count, const ActorSpawnNotice *notice);
void actor_notice_tick(Cpu *c);
void actor_notice_clear(void);
void actor_notice_strike(const char *message, int matched, int hit, int killed);
void actor_notice_message(const char *message);
int rt_actor_notice_hud_text(uint64_t component, uint64_t out);

#ifdef __cplusplus
}
#endif
