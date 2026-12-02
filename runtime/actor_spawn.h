// Native world actor requests, applied by Link's update on the game thread (runtime/items.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "actor_live.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { ACTOR_PARAM_STRING, ACTOR_PARAM_INT, ACTOR_PARAM_FLOAT, ACTOR_PARAM_BOOL, ACTOR_PARAM_VEC3 };
enum { ACTOR_SPAWN_MAX_PARAMS = 16 };

typedef struct {
    char key[48];
    int type;
    union {
        char string[96];
        int32_t integer;
        float number;
        bool boolean;
        float vector[3];
    } value;
} ActorSpawnParam;

typedef struct {
    char text[512];       // optional literal/template; {name}, {actor}, {count}
    char display_name[128]; // optional external name, preferred to the native lookup
    bool muted;
    ActorNoticeOptions options;
} ActorSpawnNotice;

typedef struct {
    char name[64];
    float position[3], rotation[3], scale[3];
    bool relative;  // position is a world-axis offset from Link, resolved when the request is applied
    bool front;     // relative right/up/ahead offsets use the camera's horizontal direction
    int count;
    int param_count;
    ActorSpawnParam params[ACTOR_SPAWN_MAX_PARAMS];
    ActorSpawnNotice notice;
} ActorSpawn;

// Any thread. rotation is in degrees; scale must be positive; count is 1..32.
// NULL: queued for the current world. Otherwise a static error string. Acceptance
// is not a creation result: the native creator can refuse an unavailable actor.
const char *actor_spawn_submit(const ActorSpawn *req);
const char *actor_spawn_submit_card(const ActorSpawn *req);
const char *actor_spawn_submit_action(const ActorLiveCommand *cmd);

// Game-thread helpers, shared with item reward chests. A NULL scale omits @S;
// unit scale also omits @S; a non-NULL drop adds DropActor. Native rotation is in radians.
typedef struct Cpu Cpu;
bool actor_spawn_available(void);
void actor_spawn_frame(void);  // frame loop; observes menus even while Link's tick is suspended
bool actor_spawn_native(Cpu *cpu, const char *name, const float position[3], const float rotation[3],
                        const float scale[3], const char *drop, uint64_t safe_string_vtable);
void actor_spawn_tick(Cpu *cpu, uint64_t safe_string_vtable);

#ifdef __cplusplus
}
#endif
