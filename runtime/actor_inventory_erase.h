// Exact PouchItem removal without spawning a dropped Actor.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct Cpu Cpu;

bool actor_inventory_erase_available(void);
// The caller holds the native pouch mutex, pins this live item identity and
// performs the ordinary inventory policy checks before calling this helper.
// NULL means the selected record was removed and native reconciliation ran;
// writing a save file remains the responsibility of the game's save system.
const char *actor_inventory_erase_native(Cpu *cpu, uint64_t mgr, uint64_t item);
