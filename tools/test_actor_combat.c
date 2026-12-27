// Synthetic registry, actors and native ABI stubs; no game files or generated code.
#include <assert.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include "../runtime/hle.h"
#undef RT_ON_RESET
#define RT_ON_RESET(fn) static void fn(void)
static uint64_t host_fpcr = 0x120000, host_fpsr = 0x21;
static uint64_t test_get_fpcr(void) { return host_fpcr; }
static uint64_t test_get_fpsr(void) { return host_fpsr; }
static void test_set_fpcr(uint64_t value) { host_fpcr = value; }
static void test_set_fpsr(uint64_t value) { host_fpsr = value; }
#define rt_get_fpcr test_get_fpcr
#define rt_get_fpsr test_get_fpsr
#define rt_set_fpcr test_set_fpcr
#define rt_set_fpsr test_set_fpsr
#include "../runtime/actor_combat.c"

uint64_t rt_log_bytes;  // (rt.h's LOG: runtime/dispatch.c)
void rt_log_capped(void) {}

GameSites g_site;
const char *g_game_version = "1.9.0";
static const uint64_t memory = GUEST_LO + 0x4000000;
static uint64_t actors[12], life_function, kill_function, manager, table, expected_sp;
static uint64_t lost_target, retain_refused, kill_refused;
static int actor_count, locks, retains, links, next_calls, profiles, life_calls, effects, transforms, kills, rows;
static bool title, loading, paused, event, effect_unavailable, actor_worker;
static char row_names[12][128];
static float row_distance[12];
static float effect_positions[12][3];

uint64_t kernel_heap_size(void) { return 0; }
void *hle_alloc(uint64_t size) {
    assert(size == COMBAT_TARGETS * 0x10);
    return (void *)(uintptr_t)(memory + 0x70000);
}
bool framepace_title_ui(void) { return title; }
bool framepace_loading_ui(void) { return loading; }
bool framepace_paused(void) { return paused; }
bool framepace_in_event(void) { return event; }
const char *items_actor_name(const char *actor) {
    return !strcmp(actor, "Test_WorldEnemy") ? "Native enemy name" : NULL;
}

void guest_call(Cpu *c, uint64_t function) {
    assert(c->sp == expected_sp && !(c->sp & 15));
    uint64_t result = 0;
    if (function == g_site.combat_lock) {
        assert(!locks && c->x[0] == manager + 0x30);
        locks++;
    } else if (function == g_site.combat_unlock) {
        assert(locks == 1 && c->x[0] == manager + 0x30 && !LD64(manager + 0x138));
        locks--;
    } else if (function == g_site.combat_process_next) {
        assert(locks && c->x[0] == manager && c->x[1] == manager + 0x30 && c->x[3] == 0x28);
        next_calls++;
        int i = 0;
        if (c->x[2]) {
            while (i < actor_count && actors[i] != c->x[2]) i++;
            assert(i < actor_count);
            i++;
        }
        result = i < actor_count ? actors[i] : 0;
        ST64(manager + 0x138, result);
    } else if (function == g_site.combat_actor_profile) {
        assert(locks && !LD8(c->x[0]));
        profiles++;
        uint64_t actor = LD64(c->x[0] + 8);
        result = actor + 0x1000;
    } else if (function == life_function) {
        life_calls++;
        result = c->x[0] + 0x848;
    } else if (function == g_site.actor_index_assign) {
        assert(locks && c->x[2] == 1 && LD32(c->x[0] + 8) == UINT32_MAX);
        if (c->x[1] != retain_refused) {
            ST64(c->x[0], c->x[1]);
            ST32(c->x[0] + 8, (uint32_t)c->x[1]);
            ST8(c->x[0] + 0xc, 1);
            retains++;
            result = 1;
        }
    } else if (function == g_site.actor_index_resolve) {
        assert(!locks && retains > 0 && c->x[2] == memory + 0x5000);
        uint64_t actor = LD64(c->x[0]);
        if (actor != lost_target && !actor_worker) {
            result = actor;
            ST64(c->x[1] + 8, actor);
            ST8(c->x[1], 1);
            links++;
        }
    } else if (function == g_site.actor_link_release) {
        if (LD8(c->x[0])) { links--; assert(links >= 0); }
        memset((void *)(uintptr_t)c->x[0], 0, 0x18);
    } else if (function == g_site.actor_index_release) {
        if (LD8(c->x[0] + 0xc)) { retains--; assert(retains >= 0); }
        memset((void *)(uintptr_t)c->x[0], 0, 0x10);
    } else if (function == g_site.combat_effect_create) {
        assert(!locks && retains > 0 && links == 1 && c->x[0] == memory + 0x8000);
        assert(c->x[1] == g_site.combat_lightning_name && c->x[2] == 2);
        assert(!LD64(c->x[3]) && !LD64(c->x[3] + 0x10));
        effects++;
        if (!effect_unavailable) ST64(c->x[3], memory + 0xa000);
    } else if (function == g_site.combat_effect_alive) {
        result = LD64(c->x[0]) != 0;
    } else if (function == g_site.combat_effect_matrix) {
        assert(!locks && transforms < 12);
        const float *matrix = (const float *)(uintptr_t)c->x[1];
        assert(matrix[0] == 1 && matrix[5] == 1 && matrix[10] == 1);
        assert(!matrix[1] && !matrix[2] && !matrix[4] && !matrix[6] && !matrix[8] && !matrix[9]);
        for (int i = 0; i < 3; i++) effect_positions[transforms][i] = matrix[3 + 4 * i];
        transforms++;
    } else if (function == kill_function) {
        assert(!locks && retains > 0 && links == 1 && !c->x[1]);
        assert(!LD32(c->x[0] + 0x848));
        kills++;
        if (c->x[0] != kill_refused) ST32(c->x[0] + 0x78, 1);
    } else assert(!"unexpected native call");
    // Every invocation must preserve the suspended game's registers and FP state.
    memset(c->x, 0xa5, sizeof c->x);
    c->sp = 1;
    c->x[0] = result;
    host_fpcr = host_fpsr = 0;
}

static void text(uint64_t safe, uint64_t address, const char *value) {
    ST64(safe + 8, address);
    strcpy((char *)(uintptr_t)address, value);
}

static void actor(const char *name, const char *profile, int hp, float x, float y, float z) {
    uint64_t a = memory + 0x10000 + (uint64_t)actor_count * 0x2000;
    actors[actor_count++] = a;
    ST64(a, table);
    ST8(a + 0x64, 1);
    ST32(a + 0x848, (uint32_t)hp);
    text(a + 8, a + 0xa00, name);
    text(a + 0x1000, a + 0x1100, profile);
    float position[] = {x, y, z};
    for (int i = 0; i < 3; i++) {
        uint32_t bits;
        memcpy(&bits, &position[i], 4);
        ST32(a + 0x3a4 + i * 0x10, bits);
    }
}

static void visit(const char *actor, const char *name, float distance, void *user) {
    assert(user == (void *)0x1234 && locks && rows < 12);
    snprintf(row_names[rows], sizeof row_names[rows], "%s", actor);
    if (!strcmp(actor, "Test_WorldEnemy")) assert(name && !strcmp(name, "Native enemy name"));
    else assert(!name);
    row_distance[rows++] = distance;
}

static void fixture(void) {
    assert(!locks && !retains && !links);
    memset((void *)(uintptr_t)memory, 0, 0x80000);
    actor_combat_reset();
    actor_count = next_calls = profiles = life_calls = effects = transforms = kills = rows = 0;
    lost_target = retain_refused = kill_refused = 0;
    title = loading = paused = event = effect_unavailable = actor_worker = false;
    g_game_version = "1.9.0";
    memset(&g_site, 0, sizeof g_site);
    uint64_t function = memory + 0x100;
#define SITE(name) g_site.name = function += 4
    SITE(combat_process_next); SITE(combat_actor_profile); SITE(combat_lock); SITE(combat_unlock);
    SITE(combat_effect_create); SITE(combat_effect_alive); SITE(combat_effect_matrix);
    SITE(actor_index_assign); SITE(actor_index_resolve); SITE(actor_index_release); SITE(actor_link_release);
#undef SITE
    g_site.combat_process_mgr = memory + 0x1000;
    g_site.player_info = memory + 0x1008;
    g_site.combat_effect_mgr = memory + 0x1010;
    g_site.combat_lightning_name = memory + 0x1018;
    manager = memory + 0x2000;
    table = memory + 0x3000;
    life_function = function + 4;
    kill_function = function + 8;
    ST64(table + 0x2b8, life_function);
    ST64(table + 0x1b0, kill_function);
    ST64(g_site.combat_process_mgr, manager);
    ST64(g_site.player_info, memory + 0x4000);
    ST64(memory + 0x4060, memory + 0x5000);
    ST8(memory + 0x5064, 1);
    ST64(g_site.combat_effect_mgr, memory + 0x6000);
    ST64(memory + 0x6038, memory + 0x8000);
    actor("Test_WorldEnemy", "Enemy", 100, 3, 4, 0);
    actor("Test_SpawnedEnemy", "Guardian", 300, 8, 0, 0);
    actor("Enemy_Projectile", "Bullet", 999, 1, 0, 0);
    actor("Test_Npc", "NPC", 100, 1, 0, 0);
    actor("Test_Dead", "Enemy", 0, 1, 0, 0);
    actor("Test_Dragon", "Dragon", 100, 1, 0, 0);
    actor("Enemy_WeakPoint", "Enemy", 100, 1, 0, 0);
    actor("Test_Far", "Enemy", 100, 40, 0, 0);
    actor("Test_Unloading", "Enemy", 100, 1, 0, 0);
    ST32(actors[8] + 0x78, 1);
}

int main(void) {
#ifdef _WIN32
    void *mapped = VirtualAlloc((void *)(uintptr_t)memory, 0x80000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(mapped == (void *)(uintptr_t)memory);
#else
    void *mapped = mmap((void *)(uintptr_t)memory, 0x80000, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(mapped == (void *)(uintptr_t)memory);
#endif
    Cpu cpu;
    memset(&cpu, 0x53, sizeof cpu);
    cpu.sp = memory + 0x60000;
    expected_sp = cpu.sp - 0x200;
    Cpu original = cpu;
    fixture();
    assert(actor_combat_available());
    assert(!actor_combat_scan(&cpu, 8, visit, (void *)0x1234));
    assert(rows == 2 && !strcmp(row_names[0], "Test_WorldEnemy") && row_distance[0] == 5 && row_distance[1] == 8);
    assert(next_calls == actor_count + 1 && !locks && !retains && !links && !effects && !combat_indices);
    assert(!actor_combat_scan(&cpu, 4.99f, NULL, NULL));
    assert(actor_combat_scan(&cpu, NAN, NULL, NULL));
    assert(actor_combat_scan(&cpu, 0, NULL, NULL));
    assert(actor_combat_scan(&cpu, -1, NULL, NULL));
    assert(!actor_combat_scan(&cpu, 100000, NULL, NULL));

    // A full read snapshot may bypass the current actor worker's restricted
    // view. Mutation still uses the native resolver and waits for a permitted
    // execution context (the runtime's main-frame driver).
    actor_worker = true;
    ActorCombatResult worker_result;
    assert(!actor_combat_strike(&cpu, 0, 8, 100, true, &worker_result));
    assert(worker_result.matched == 2 && !worker_result.hit && !worker_result.killed && !effects);
    assert(LD32(actors[0] + 0x848) == 100 && !retains && !links && !locks);
    actor_worker = false;

    ActorCombatResult result;
    assert(!actor_combat_strike(&cpu, 0, 8, 60, false, &result));
    assert(result.matched == 2 && result.hit == 2 && result.killed == 0);
    assert(LD32(actors[0] + 0x848) == 40 && LD32(actors[1] + 0x848) == 240);
    assert(LD32(actors[2] + 0x848) == 999 && LD32(actors[3] + 0x848) == 100);
    assert(effects == 2 && transforms == 2 && !kills && !locks && !retains && !links);
    assert(effect_positions[0][0] == 3 && effect_positions[0][1] == 4 && effect_positions[1][0] == 8);
    assert(!memcmp(&cpu, &original, sizeof cpu) && host_fpcr == 0x120000 && host_fpsr == 0x21);
    assert(!actor_combat_strike(&cpu, 0, 8, 80, false, &result));
    assert(result.matched == 2 && result.hit == 2 && result.killed == 1 && kills == 1);
    assert(!actor_combat_strike(&cpu, 0, 8, 0, true, &result));
    assert(result.matched == 1 && result.hit == 1 && result.killed == 1 && kills == 2);
    assert(effects == 5 && transforms == 5); // One-hit defeat still shows lightning.
    assert(!actor_combat_strike(&cpu, 0, 8, 1, false, &result));
    assert(!result.matched && !result.hit && !result.killed && effects == 5);

    fixture();
    lost_target = actors[0];
    assert(!actor_combat_strike(&cpu, 0, 8, 1, true, &result));
    assert(result.matched == 2 && result.hit == 1 && result.killed == 1 && effects == 1);
    assert(LD32(actors[0] + 0x848) == 100 && !retains && !links && !locks);
    fixture();
    retain_refused = actors[0];
    assert(!actor_combat_strike(&cpu, 0, 8, 1, true, &result));
    assert(result.matched == 2 && result.hit == 1 && result.killed == 1 && effects == 1);
    assert(!retains && !links && !locks);
    fixture();
    kill_refused = actors[1];
    assert(!actor_combat_strike(&cpu, 0, 8, 1, true, &result));
    assert(result.matched == 2 && result.hit == 2 && result.killed == 1 && kills == 2);
    assert(!retains && !links && !locks);
    fixture();
    effect_unavailable = true;
    assert(!actor_combat_strike(&cpu, 0, 8, INT32_MAX, false, &result));
    assert(result.matched == 2 && result.hit == 2 && result.killed == 2 && effects == 2 && !transforms);
    assert(!retains && !links && !locks);

    fixture();
    for (int i = 0; i < 4; i++) {
        title = i == 0; loading = i == 1; paused = i == 2; event = i == 3;
        assert(actor_combat_scan(&cpu, 8, NULL, NULL));
        assert(actor_combat_strike(&cpu, 0, 8, 1, true, &result));
        assert(!result.matched && !result.hit && !result.killed && !effects && !next_calls);
    }
    title = loading = paused = event = false;
    g_game_version = "other";
    assert(!actor_combat_available() && actor_combat_scan(&cpu, 8, NULL, NULL));
    g_game_version = "1.9.0";
    g_site.combat_process_next = 0;
    assert(!actor_combat_available());
    actor_combat_reset();
    assert(!combat_indices && !retains && !links && !locks);
    assert(!memcmp(&cpu, &original, sizeof cpu));
    puts("actor combat: full native registry, exact enemy profiles, 3D radius boundaries, retained targets, partial counts, effect-only lightning, death requests, CPU/FP preservation, world guards and reset passed");
    return 0;
}
