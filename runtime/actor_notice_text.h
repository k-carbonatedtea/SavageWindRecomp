#pragma once
#include <stddef.h>
#include <stdint.h>
#include "actor_spawn.h"

#ifdef __cplusplus
extern "C" {
#endif

// Fits one localized line, including its terminator. Returns its length in UTF-16 units, or 0.
size_t actor_notice_text(uint16_t *out, size_t capacity, const char *actor, int count);
size_t actor_notice_message_text(uint16_t *out, size_t capacity, const char *message);
size_t actor_notice_group_title(uint16_t *out, size_t capacity);
size_t actor_notice_strike_text(uint16_t *out, size_t capacity, const char *message, int matched, int hit, int killed);
size_t actor_notice_text_with(uint16_t *out, size_t capacity, const char *actor, int count,
                            const ActorSpawnNotice *notice);

#ifdef __cplusplus
}
#endif
