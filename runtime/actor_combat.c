// ActorMgr combat uses the game's complete loaded-process registry. Native
// links retain targets while the registry mutex is released before combat.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "actor_combat.h"
#include "framepace.h"
#include "game_sites.h"
#include "hle.h"
#include "items.h"

enum { COMBAT_TARGETS = 1024, COMBAT_PROCESSES = 65536 };
static uint64_t combat_indices;

RT_ON_RESET(actor_combat_reset) { combat_indices = 0; }

static bool combat_range(uint64_t address, size_t size) {
    return address >= GUEST_LO && address < GUEST_HI && size <= GUEST_HI - address;
}

static uint64_t combat_call(Cpu *source, uint64_t function, uint64_t a, uint64_t b, uint64_t d, uint64_t e) {
    Cpu call = *source;
    call.x[0] = a;
    call.x[1] = b;
    call.x[2] = d;
    call.x[3] = e;
    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    guest_call(&call, function);
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
    return call.x[0];
}

static uint64_t combat_method(uint64_t actor, unsigned offset) {
    if (!combat_range(actor, 8)) return 0;
    uint64_t table = LD64(actor);
    if (!combat_range(table, offset + 8)) return 0;
    uint64_t function = LD64(table + offset);
    return combat_range(function, 4) ? function : 0;
}

static bool combat_string(uint64_t string, char *text, size_t capacity) {
    if (!combat_range(string, 16)) return false;
    uint64_t address = LD64(string + 8);
    if (!combat_range(address, capacity)) return false;
    for (size_t i = 0; i < capacity; i++) {
        unsigned c = LD8(address + i);
        if (!c) { text[i] = 0; return i != 0; }
        if (c < 32 || c > 126) return false;
        text[i] = (char)c;
    }
    return false;
}

bool actor_combat_available(void) {
    return !strcmp(g_game_version, "1.9.0") && g_site.combat_process_mgr && g_site.combat_process_next &&
        g_site.combat_actor_profile && g_site.combat_lock && g_site.combat_unlock &&
        g_site.actor_index_assign && g_site.actor_index_resolve && g_site.actor_index_release &&
        g_site.actor_link_release && g_site.player_info && g_site.combat_effect_mgr &&
        g_site.combat_effect_create && g_site.combat_effect_alive && g_site.combat_effect_matrix &&
        g_site.combat_lightning_name;
}

typedef struct {
    Cpu cpu;
    uint64_t manager, player;
    float link[3];
} Combat;

static const char *combat_world(Cpu *source, float radius, Combat *world) {
    if (!isfinite(radius) || radius <= 0) return "Radius must be finite and greater than 0 metres";
    if (!actor_combat_available()) return "Loaded enemy combat is unavailable for this game library";
    if (!source || (source->sp & 15) || source->sp < GUEST_LO + 0x200 ||
        !combat_range(source->sp - 0x200, 0x200)) return "Game thread scratch stack is unavailable";
    if (framepace_title_ui() || framepace_loading_ui() || framepace_paused() || framepace_in_event())
        return "No active world is ready for enemy combat";
    uint64_t info = LD64(g_site.player_info), manager = LD64(g_site.combat_process_mgr);
    if (!combat_range(info, 0x94) || !combat_range(manager, 0x140)) return "No loaded actor registry is ready";
    world->player = LD64(info + 0x60);
    if (!combat_range(world->player, 0x80) || LD8(world->player + 0x64) != 1)
        return "No live Link is ready for enemy combat";
    memcpy(world->link, (const void *)(uintptr_t)(info + 0x88), sizeof world->link);
    for (int i = 0; i < 3; i++) if (!isfinite(world->link[i])) return "Link's position is unavailable";
    world->cpu = *source;
    world->cpu.sp -= 0x200;
    world->manager = manager;
    return NULL;
}

static bool combat_profile(const char *profile) {
    // ActorInfo's combat profiles, not an Enemy_ name prefix: that prefix also
    // names projectiles, weak points and equipment. Dragons are non-hostile.
    static const char *const profiles[] = {
        "Enemy", "GelEnemy", "GiantEnemy", "Guardian", "SiteBoss", "EnemySwarm", "Sandworm", "LastBoss"
    };
    for (size_t i = 0; i < sizeof profiles / sizeof *profiles; i++)
        if (!strcmp(profile, profiles[i])) return true;
    return false;
}

static uint64_t combat_life(Combat *world, uint64_t actor) {
    // Native Actor's virtual life accessor. Both the ordinary damage update
    // (1.9.0 5d3804) and Enemy/Guardian bodies use its returned int32 life.
    uint64_t getter = combat_method(actor, 0x2b8);
    uint64_t life = getter ? combat_call(&world->cpu, getter, actor, 0, 0, 0) : 0;
    return combat_range(life, 4) ? life : 0;
}

static bool combat_position(uint64_t actor, float position[3]) {
    if (!combat_range(actor, 0x3c8)) return false;
    // The translation column of Actor's native world matrix. Its setter is
    // 1.9.0 15223f0; the three components are not adjacent in the matrix.
    const unsigned offsets[] = {0x3a4, 0x3b4, 0x3c4};
    for (int i = 0; i < 3; i++) {
        uint32_t bits = LD32(actor + offsets[i]);
        memcpy(&position[i], &bits, 4);
        if (!isfinite(position[i])) return false;
    }
    return true;
}

typedef struct { uint64_t actor, index; float position[3]; } Target;

static void combat_release(Combat *world, Target *targets, int count) {
    for (int i = 0; i < count; i++)
        if (targets[i].index) combat_call(&world->cpu, g_site.actor_index_release, targets[i].index, 0, 0, 0);
}

static const char *combat_collect(Combat *world, float radius, ActorCombatVisitor visitor, void *user,
                                  Target *targets, int *count) {
    *count = 0;
    uint64_t mutex = world->manager + 0x30, previous = 0;
    const char *error = NULL;
    const char *trace_value = getenv("SAVAGEWIND_ACTOR_COMBAT_TRACE");
    bool trace = trace_value && *trace_value && strcmp(trace_value, "0");
    unsigned rows = 0, live = 0, valid_profile = 0, enemies = 0, names = 0, health = 0, positions = 0, nearby = 0;
    combat_call(&world->cpu, g_site.combat_lock, mutex, 0, 0, 0);
    for (int processed = 0; ; processed++) {
        // The iterator's cursor is owned by the recursive ProcessMgr mutex.
        // Native callers which inspect other actors use bit 3 (e.g. 1.9.0
        // 5d4008: flags 0xd). Without it, Link's worker job sees only processes
        // that its current calculation phase may access. The registry mutex
        // and retained indices protect this read-only snapshot's lifetime.
        uint64_t actor = combat_call(&world->cpu, g_site.combat_process_next, world->manager, mutex, previous, 0x28);
        if (!actor) break;
        if (processed == COMBAT_PROCESSES || actor == previous || !combat_range(actor, 0x80)) {
            error = "Loaded actor registry iteration failed";
            break;
        }
        previous = actor;
        rows++;
        if (actor == world->player || LD8(actor + 0x64) != 1 || (LD32(actor + 0x78) & 1)) continue;
        live++;
        uint64_t link = world->cpu.sp + 0x10;
        memset((void *)(uintptr_t)link, 0, 0x20);
        ST64(link + 8, actor);
        // The native profile query validates Actor RTTI before dereferencing
        // Actor-specific fields. ProcessMgr also contains non-Actor processes.
        uint64_t profile = combat_call(&world->cpu, g_site.combat_actor_profile, link, 0, 0, 0);
        char kind[64] = {0}, name[128] = {0};
        bool profile_valid = combat_string(profile, kind, sizeof kind);
        bool enemy = profile_valid && combat_profile(kind);
        bool name_valid = combat_string(actor + 8, name, sizeof name);
        valid_profile += profile_valid;
        enemies += enemy;
        names += enemy && name_valid;
        if (trace && (rows <= 8 || (name_valid && !strncmp(name, "Enemy_", 6))))
            LOG("[actor-combat] trace actor=%llx state=%u flags=%x/%x name=%s profile=%s profile_ptr=%llx\n",
                (unsigned long long)actor, LD8(actor + 0x64), LD32(actor + 0x74), LD32(actor + 0x78),
                name_valid ? name : "?", profile_valid ? kind : "?", (unsigned long long)profile);
        if (!enemy || !name_valid || strstr(name, "_WeakPoint")) continue;
        uint64_t life = combat_life(world, actor);
        if (trace) LOG("[actor-combat] trace enemy=%s life_ptr=%llx life=%d\n", name,
            (unsigned long long)life, life ? (int32_t)LD32(life) : -1);
        if (!life || (int32_t)LD32(life) <= 0) continue;
        health++;
        float position[3];
        if (!combat_position(actor, position)) continue;
        positions++;
        double distance2 = 0;
        for (int i = 0; i < 3; i++) {
            double delta = (double)position[i] - world->link[i];
            distance2 += delta * delta;
        }
        if (trace) LOG("[actor-combat] trace enemy=%s position=%.2f,%.2f,%.2f distance=%.2f\n",
            name, position[0], position[1], position[2], sqrt(distance2));
        if (distance2 > (double)radius * radius) continue;
        nearby++;
        if (targets) {
            if (*count == COMBAT_TARGETS) { error = "More than 1024 enemies are in the requested radius"; break; }
            uint64_t index = combat_indices + (uint64_t)*count * 0x10;
            memset((void *)(uintptr_t)index, 0, 0x10);
            ST32(index + 8, UINT32_MAX);
            bool retained = (combat_call(&world->cpu, g_site.actor_index_assign, index, actor, 1, 0) & 1) && LD8(index + 0xc);
            if (!retained) {
                combat_call(&world->cpu, g_site.actor_index_release, index, 0, 0, 0);
                index = 0;
            }
            targets[*count] = (Target){.actor = actor, .index = index};
            memcpy(targets[*count].position, position, sizeof position);
        }
        (*count)++;
        if (visitor) visitor(name, items_actor_name(name), (float)sqrt(distance2), user);
    }
    ST64(world->manager + 0x138, 0);
    combat_call(&world->cpu, g_site.combat_unlock, mutex, 0, 0, 0);
    if (trace) LOG("[actor-combat] trace radius=%.1f link=%.2f,%.2f,%.2f rows=%u live=%u profile=%u enemy=%u name=%u health=%u position=%u near=%u matched=%d\n",
        radius, world->link[0], world->link[1], world->link[2], rows, live, valid_profile, enemies, names, health, positions, nearby, *count);
    return error;
}

const char *actor_combat_scan(Cpu *cpu, float radius, ActorCombatVisitor visitor, void *user) {
    Combat world;
    const char *error = combat_world(cpu, radius, &world);
    int count;
    return error ? error : combat_collect(&world, radius, visitor, user, NULL, &count);
}

static void combat_lightning(Combat *world, const float position[3]) {
    uint64_t manager = LD64(g_site.combat_effect_mgr);
    if (!combat_range(manager, 0x40)) return;
    uint64_t emitter = LD64(manager + 0x38);
    if (!combat_range(emitter, 0x570)) return;
    uint64_t handle = world->cpu.sp + 0x40, matrix = world->cpu.sp + 0x80;
    memset((void *)(uintptr_t)handle, 0, 0x20);
    combat_call(&world->cpu, g_site.combat_effect_create, emitter, g_site.combat_lightning_name, 2, handle);
    if (!(combat_call(&world->cpu, g_site.combat_effect_alive, handle, 0, 0, 0) & 1)) return;
    const float transform[12] = {1, 0, 0, position[0], 0, 1, 0, position[1], 0, 0, 1, position[2]};
    memcpy((void *)(uintptr_t)matrix, transform, sizeof transform);
    combat_call(&world->cpu, g_site.combat_effect_matrix, handle, matrix, 0, 0);
}

const char *actor_combat_strike(Cpu *cpu, uint64_t sstr_vt, float radius, int damage,
                                bool defeat, ActorCombatResult *result) {
    (void)sstr_vt;
    if (!result) return "Combat result is required";
    *result = (ActorCombatResult){0};
    if (!defeat && damage < 1) return "Damage must be positive";
    Combat world;
    const char *error = combat_world(cpu, radius, &world);
    if (error) return error;
    if (!combat_indices) combat_indices = (uint64_t)(uintptr_t)hle_alloc(COMBAT_TARGETS * 0x10);
    if (!combat_range(combat_indices, COMBAT_TARGETS * 0x10)) return "Enemy target storage is unavailable";
    Target targets[COMBAT_TARGETS];
    int count;
    error = combat_collect(&world, radius, NULL, NULL, targets, &count);
    if (error) { combat_release(&world, targets, count); return error; }
    result->matched = count;
    for (int i = 0; i < count; i++) {
        uint64_t link = world.cpu.sp + 0x10;
        memset((void *)(uintptr_t)link, 0, 0x20);
        uint64_t actor = targets[i].index ?
            combat_call(&world.cpu, g_site.actor_index_resolve, targets[i].index, link, world.player, 0) : 0;
        if (actor == targets[i].actor && combat_range(actor, 0x80) && LD8(actor + 0x64) == 1 &&
            !(LD32(actor + 0x78) & 1)) {
            uint64_t life = combat_life(&world, actor), kill = combat_method(actor, 0x1b0);
            int32_t before = life ? (int32_t)LD32(life) : 0;
            if (before > 0 && kill) {
                int32_t after = defeat || damage >= before ? 0 : before - damage;
                ST32(life, (uint32_t)after);
                if ((int32_t)LD32(life) < before) {
                    result->hit++;
                    combat_lightning(&world, targets[i].position);
                    // Native Enemy's kill override emits KillEnemy and performs
                    // its own cleanup before the base deferred deletion request.
                    if (!after) {
                        combat_call(&world.cpu, kill, actor, 0, 0, 0);
                        if ((int32_t)LD32(life) <= 0 &&
                            (LD8(actor + 0x64) != 1 || (LD32(actor + 0x78) & 1))) result->killed++;
                    }
                }
            }
        }
        combat_call(&world.cpu, g_site.actor_link_release, link, 0, 0, 0);
    }
    combat_release(&world, targets, count);
    LOG("[actor-combat] %s radius=%.1f damage=%d matched=%d hit=%d killed=%d\n",
        defeat ? "defeat" : "lightning", radius, damage, result->matched, result->hit, result->killed);
    return NULL;
}
