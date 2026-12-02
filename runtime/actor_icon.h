#pragma once
#include <stddef.h>

// A line describing the following binary payload. The caller owns the whole reply.
const char *actor_icon_reply(const char *actor, char **out, size_t *length);
