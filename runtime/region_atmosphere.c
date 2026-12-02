#include <stdatomic.h>
#include <string.h>
#include "hle.h"
#include "region_atmosphere.h"

static const char *const keys[REGION_ATMOSPHERE_COUNT] = {"region", "sand_dust", "dense_fog", "heat_haze"};
static atomic_int current;

int region_atmosphere_find(const char *key) {
    for (int i = 0; key && i < REGION_ATMOSPHERE_COUNT; i++)
        if (!strcmp(key, keys[i])) return i;
    return -1;
}

const char *region_atmosphere_key(int mode) {
    return mode >= 0 && mode < REGION_ATMOSPHERE_COUNT ? keys[mode] : NULL;
}

bool region_atmosphere_set(int mode) {
    if (!region_atmosphere_key(mode)) return false;
#ifdef SW_METAL
    if (mode != REGION_NATURAL) return false;
#endif
    atomic_store_explicit(&current, mode, memory_order_relaxed);
    return true;
}

int region_atmosphere_current(void) {
    return atomic_load_explicit(&current, memory_order_relaxed);
}

RT_ON_RESET(region_atmosphere_reset) { region_atmosphere_set(REGION_NATURAL); }
