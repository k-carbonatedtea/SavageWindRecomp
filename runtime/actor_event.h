// Native EventFlow requests, executed at the playable manager update.
#pragma once
#include <stdbool.h>

typedef struct Cpu Cpu;

bool actor_event_available(void);
bool actor_event_busy(void);
const char *actor_event_validate(const char *flow, const char *entry);
const char *actor_event_start(Cpu *cpu, const char *flow, const char *entry);
