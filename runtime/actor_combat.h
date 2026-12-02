// Loaded enemy queries and combat, called only from the native main-frame update.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct Cpu Cpu;

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ActorCombatVisitor)(const char *actor, const char *name, float distance, void *user);
typedef struct { int matched, hit, killed; } ActorCombatResult;

bool actor_combat_available(void);
const char *actor_combat_scan(Cpu *cpu, float radius, ActorCombatVisitor visitor, void *user);
const char *actor_combat_strike(Cpu *cpu, uint64_t sstr_vt, float radius, int damage,
                                bool defeat, ActorCombatResult *result);

#ifdef __cplusplus
}
#endif
