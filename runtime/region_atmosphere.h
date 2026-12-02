#pragma once
#include <stdbool.h>

// A temporary visual layer over the region's own environment. Weather remains independent.
enum { REGION_NATURAL, REGION_SAND_DUST, REGION_DENSE_FOG, REGION_HEAT_HAZE, REGION_ATMOSPHERE_COUNT };
int region_atmosphere_find(const char *key);
const char *region_atmosphere_key(int mode);
bool region_atmosphere_set(int mode);
int region_atmosphere_current(void);
