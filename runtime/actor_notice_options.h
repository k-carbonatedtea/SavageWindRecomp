// Presentation options supplied by a card deck. Zero initialization selects native defaults.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t group;   // zero: ungrouped
    int duration_ms;  // zero: native duration
    bool silent;     // suppress this notification's sound
} ActorNoticeOptions;
