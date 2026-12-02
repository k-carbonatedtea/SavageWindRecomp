#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "actor_notice_options.h"

typedef struct Cpu Cpu;
enum { INVENTORY_ACTOR, INVENTORY_RANDOM, INVENTORY_SLOT, INVENTORY_EQUIPPED };
enum { INVENTORY_WEAPON, INVENTORY_BOW, INVENTORY_SHIELD, INVENTORY_SWORD,
       INVENTORY_LSWORD, INVENTORY_SPEAR, INVENTORY_EQUIPMENT, INVENTORY_CATEGORY_COUNT };
typedef struct {
    bool remove;
    int selector, category, slot, count;
    char actor[64];
    char display_name[128]; // optional external name, used only for an explicit actor selector
} ActorInventoryCommand;

int actor_inventory_category(const char *key);
const char *actor_inventory_execute(Cpu *, const ActorInventoryCommand *, const char *notice,
                                    ActorNoticeOptions, int *changed, bool *pending);
void actor_inventory_tick(Cpu *);
bool actor_inventory_busy(void);
void actor_inventory_clear(void);
