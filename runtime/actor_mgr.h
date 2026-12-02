// ActorMgr's local TCP port. Start/stop on the main thread for each game boot.
#pragma once
#include <stdbool.h>

bool actor_mgr_start(unsigned port);
void actor_mgr_stop(void);
typedef struct Cpu Cpu;
void actor_mgr_world_tick(Cpu *cpu);
