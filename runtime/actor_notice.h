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
void actor_notice_strike(const char *message, int matched, int hit, int killed, ActorNoticeOptions options);
void actor_notice_message(const char *message, ActorNoticeOptions options);
int rt_actor_notice_hud_text(uint64_t component, uint64_t out);
int actor_notice_update_begin(uint64_t component);
void actor_notice_update_end(uint64_t component, int flags);

#ifdef __cplusplus
}
#endif
