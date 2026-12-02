#pragma once
#include <stdbool.h>
#include <string.h>

static inline bool actor_id_valid(const char *actor) {
    size_t n = strlen(actor);
    return n > 0 && n <= 63 && strspn(actor, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == n;
}
