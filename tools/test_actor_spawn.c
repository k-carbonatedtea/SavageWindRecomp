// Synthetic guest memory and native-call stubs: no game files or generated code.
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
// On x86 the runtime's host FP accessors are no-ops. Model the native FP state
// here so register-clobbering stubs also test its save/restore on every host.
static uint64_t host_fpcr = 0x12340000, host_fpsr = 0x21;
static uint64_t test_get_fpcr(void) { return host_fpcr; }
static uint64_t test_get_fpsr(void) { return host_fpsr; }
static void test_set_fpcr(uint64_t value) { host_fpcr = value; }
static void test_set_fpsr(uint64_t value) { host_fpsr = value; }
#define rt_get_fpcr test_get_fpcr
#define rt_get_fpsr test_get_fpsr
#define rt_set_fpcr test_set_fpcr
#define rt_set_fpsr test_set_fpsr
#include "../runtime/actor_spawn.c"

uint64_t rt_log_bytes;  // (rt.h's LOG: runtime/dispatch.c)
void rt_log_capped(void) {}

void actor_inventory_tick(Cpu *cpu) { (void)cpu; }
bool actor_inventory_busy(void) { return false; }
static bool pending_event;
bool actor_event_busy(void) { return pending_event; }
void actor_live_tick(Cpu *cpu, uint64_t vtable, uint64_t player) { (void)cpu; (void)vtable; (void)player; }
void actor_live_weather_clear(void) {}
void actor_live_weather_frame(void) {}
void actor_live_effect_cancel(bool atmosphere, uint64_t token) { (void)atmosphere; (void)token; }
#undef rt_get_fpcr
#undef rt_get_fpsr
#undef rt_set_fpcr
#undef rt_set_fpsr

GameSites g_site;
static const uint64_t base = GUEST_LO + 0x3000000;
static uint64_t now = 1000000000ull, expected_sp;
static bool title, loading, host_menu, event;
static unsigned pause_state;  // 2: inventory/map, 4: quick equipment selector.
static bool camera_ready = true;
static double camera_yaw;
static int made, refused, raw_count, strings, world_reads, entry_count, pack_used;
static int action_count;
static struct { int spawned; char type; } actions[8];
void actor_live_execute_card(Cpu *cpu, uint64_t player, const ActorLiveCommand *cmd) {
    assert(player && !pause_state && !host_menu && !loading && !title && !event);
    assert(action_count < 8);
    actions[action_count].spawned = made;
    actions[action_count++].type = cmd->event ? 'E' : cmd->strike ? 'S' : cmd->weather ? 'W' : 'A';
    if (cmd->event) pending_event = true;
    // Guest code can re-enter a hook before this action returns.
    actor_spawn_tick(cpu, base + 0x5000);
    actor_mgr_world_tick(cpu);
}
static unsigned refusal_pattern;
static int notice_count;
static int notice_ticks, notice_clears;
static struct { char name[64]; int count; ActorSpawnNotice notice; } notices[64];
static char names[64][64], drop_actor[64];
static float params[3][3], positions[64][3];
static uint64_t pending_names[64], pending_keys[64][ACTOR_SPAWN_MAX_PARAMS + 4];
static int pending_key_count[64];
static struct { uint64_t key; int type, size; unsigned char value[96]; } entries[ACTOR_SPAWN_MAX_PARAMS + 4];
static uint64_t small_alloc_used, equipment_holder;
static int equipment_owner_calls;
static const uint64_t equipment_owner_fn = GUEST_LO + 0x3000080;

uint64_t plat_now_ns(void) { return now; }
uint64_t kernel_heap_size(void) { return 0; }
void *hle_alloc(uint64_t size) {
    if (size == ACTOR_SPAWN_TEXT_CAP * 128) return (void *)(uintptr_t)(base + 0x10000);
    assert(size > 0 && size <= 0x1000);
    uint64_t offset = small_alloc_used;
    small_alloc_used += (size + 15) & ~15ull;
    assert(small_alloc_used <= 0x10000);
    return (void *)(uintptr_t)(base + 0x30000 + offset);
}
bool control_camera_angles(double *yaw, double *pitch) { *yaw = camera_yaw; *pitch = -15; return camera_ready; }
bool framepace_title_ui(void) { world_reads++; return title; }
bool framepace_loading_ui(void) { world_reads++; return loading; }
bool framepace_paused(void) { return pause_state != 0; }
bool framepace_in_event(void) { return event; }
bool menu_is_open(void) { return host_menu; }

void actor_notice_spawned_with(Cpu *c, const char *actor, int count, const ActorSpawnNotice *notice) {
    assert(c->sp == expected_sp + 0x800 && count > 0 && count <= ACTOR_SPAWN_CAP);
    assert(notice_count < 64);
    snprintf(notices[notice_count].name, sizeof notices[notice_count].name, "%s", actor);
    notices[notice_count].notice = *notice;
    notices[notice_count++].count = count;
}

void actor_notice_tick(Cpu *c) {
    assert(c->sp == expected_sp + 0x800 && !title && !loading && !pause_state && !host_menu && !event);
    notice_ticks++;
}

void actor_notice_clear(void) { notice_clears++; }

static const char *safe_text(uint64_t ss) { return (const char *)(uintptr_t)LD64(ss + 8); }

static void record_param(Cpu *c, const void *value, int size, int type) {
    assert(size <= 96 && pack_used + size + 9 <= 0xc0);
    assert(entry_count < ACTOR_SPAWN_MAX_PARAMS + 4);
    uint64_t key = LD64(c->x[2] + 8);
    entries[entry_count].key = key;
    entries[entry_count].size = size;
    entries[entry_count].type = type;
    memcpy(entries[entry_count].value, value, size);
    unsigned char *p = (unsigned char *)(uintptr_t)(expected_sp + 0x14 + pack_used);
    memcpy(p, &key, 8);
    p[8] = type;
    memcpy(p + 9, value, size);
    pack_used += size + 9;
    entry_count++;
    uint16_t header[2] = {(uint16_t)entry_count, (uint16_t)pack_used};
    memcpy((void *)(uintptr_t)(expected_sp + 0x10), header, 4);
}

void guest_call(Cpu *c, uint64_t fn) {
    if (fn == equipment_owner_fn) {
        assert(c->x[0] == base + 0x8000 && !(c->sp & 15));
        equipment_owner_calls++;
        c->x[0] = equipment_holder;
    } else if (fn == g_site.inst_params_init) {
        assert(c->sp == expected_sp);
        assert(c->x[0] == expected_sp + 0x10);
        raw_count = strings = entry_count = pack_used = 0;
        memset((void *)(uintptr_t)c->x[0], 0, 0xc4);
        memset(params, 0, sizeof params);
        drop_actor[0] = 0;
    } else if (fn == g_site.inst_params_add) {
        assert(c->sp == expected_sp);
        assert(c->x[0] == expected_sp + 0x10);
        const char *key = safe_text(c->x[2]);
        int i = !strcmp(key, "@P") ? 0 : !strcmp(key, "@R") ? 1 : !strcmp(key, "@S") ? 2 : -1;
        if (i >= 0) {
            assert(c->x[3] == 12 && c->x[4] == 4);
            if (i == 0) assert(raw_count == 0);
            if (i == 1) assert(raw_count == 1);
            memcpy(params[i], (void *)(uintptr_t)c->x[1], 12);
        }
        raw_count++;
        record_param(c, (void *)(uintptr_t)c->x[1], c->x[3], c->x[4]);
    } else if (fn == g_site.inst_params_add_string) {
        assert(c->sp == expected_sp);
        assert(c->x[0] == expected_sp + 0x10);
        if (!strcmp(safe_text(c->x[2]), "DropActor"))
            snprintf(drop_actor, sizeof drop_actor, "%s", safe_text(c->x[1]));
        record_param(c, safe_text(c->x[1]), strlen(safe_text(c->x[1])) + 1, 5);
        strings++;
    } else if (fn == g_site.actor_create) {
        assert(c->sp == expected_sp);
        assert(c->x[0] == base + 0x2000 && c->x[2] == base + 0x4000);
        assert(c->x[3] == 0 && c->x[4] == expected_sp && c->x[5] == 0 && c->x[6] == 1);
        assert(raw_count >= 1 && !strcmp((char *)(uintptr_t)entries[0].key, "@P"));
        const char *name = (const char *)(uintptr_t)c->x[1];
        snprintf(names[made], sizeof names[made], "%s", name);
        pending_names[made] = c->x[1];
        pending_key_count[made] = entry_count;
        for (int k = 0; k < entry_count; k++) pending_keys[made][k] = entries[k].key;
        memcpy(positions[made], params[0], 12);
        bool ok = strcmp(name, "Missing_Actor") != 0 && !(refusal_pattern & 1);
        refusal_pattern >>= 1;
        made++;
        if (!ok) refused++;
        c->x[0] = ok;
    } else assert(!"unexpected native function");
    // Deliberately clobber registers and SP as a guest call may do. Every later
    // native call must still begin on the same scratch, and the caller stays intact.
    c->sp += 0x30;
    c->x[8] ^= 0x12345678;
    c->v[31] ^= 0x87654321;
    c->pc = 0x1234;
    c->nzcv = 0xf0000000;
    c->fpcr = c->fpsr = c->excl_addr = c->excl_val = UINT64_MAX;
    host_fpcr = 0xdead0000;
    host_fpsr = 0x1f;
}

static void tick(Cpu *cpu) {
    Cpu before = *cpu;
    uint64_t fpcr = host_fpcr, fpsr = host_fpsr;
    actor_spawn_tick(cpu, base + 0x5000);
    assert(!memcmp(cpu, &before, sizeof *cpu));
    assert(host_fpcr == fpcr && host_fpsr == fpsr);
}

static void equipment_scale(Cpu *cpu, const float native[3], const float expected[3]) {
    uint64_t weapon = base + 0x8000;
    memcpy((void *)(uintptr_t)(weapon + 0x418), native, 12);
    Cpu before = *cpu;
    uint64_t fpcr = host_fpcr, fpsr = host_fpsr;
    rt_actor_mgr_equipment_scale(cpu, weapon);
    assert(!memcmp(cpu, &before, sizeof *cpu));
    assert(host_fpcr == fpcr && host_fpsr == fpsr);
    float actual[3];
    memcpy(actual, (void *)(uintptr_t)(weapon + 0x418), sizeof actual);
    for (int i = 0; i < 3; i++) assert(fabsf(actual[i] - expected[i]) < 0.00001f);
}

static void equipment_scale_setup(void) {
    ST64(base + 0x8000, base + 0x9000);
    ST64(base + 0x94a0, equipment_owner_fn);
    equipment_holder = base + 0xa000;
    ST64(equipment_holder + 0x558, base + 0xb000);
    ST64(base + 0xb170, base + 0xc000);
    ST64(base + 0xc018, base + 0xd000);
    ST16(base + 0xc020, 3);
}

static uint64_t test_equipment_scale(Cpu *cpu, uint64_t raw_key) {
    const float native[3] = {1.5f, 2.0f, 0.25f};
    const float factor[3] = {3.0f, 4.0f, 5.0f};
    const float scaled[3] = {4.5f, 8.0f, 1.25f};
    uint64_t marker = rt_actor_mgr_instance_key(raw_key);
    assert(marker != raw_key && guest_ptr_ok(marker, 1));
    assert(rt_actor_mgr_instance_key(raw_key) == marker);
    assert(rt_actor_mgr_instance_key(marker) == marker);
    assert(!strcmp((char *)(uintptr_t)raw_key, "@S"));
    equipment_scale_setup();
    memcpy((void *)(uintptr_t)(base + 0xd000), factor, sizeof factor);

    // Matching text from an ordinary instance is not ActorMgr provenance.
    strcpy((char *)(uintptr_t)(base + 0xd100), "@S");
    assert(rt_actor_mgr_instance_key(base + 0xd100) == base + 0xd100);
    ST64(base + 0xc010, base + 0xd100);
    equipment_scale(cpu, native, native);
    strcpy((char *)(uintptr_t)(base + 0xd040), (char *)(uintptr_t)marker);
    ST64(base + 0xc010, base + 0xd040);
    equipment_scale(cpu, native, native);

    ST64(base + 0xc010, marker);
    equipment_holder = 0;  // Dropped weapons have no current holder.
    equipment_scale(cpu, native, native);
    equipment_holder = base + 0xa000;
    ST64(equipment_holder + 0x558, 0);
    equipment_scale(cpu, native, native);
    ST64(equipment_holder + 0x558, base + 0xb000);
    ST64(base + 0xb170, 0);
    equipment_scale(cpu, native, native);
    ST64(base + 0xb170, base + 0xc000);

    ST16(base + 0xc020, 4);  // The persistent native parameter uses vector type 3.
    equipment_scale(cpu, native, native);
    ST16(base + 0xc020, 3);
    const float unit[3] = {1, 1, 1};
    memcpy((void *)(uintptr_t)(base + 0xd000), unit, sizeof unit);
    equipment_scale(cpu, native, native);
    memcpy((void *)(uintptr_t)(base + 0xd000), factor, sizeof factor);
    equipment_scale(cpu, native, scaled);

    // Each native update first writes fresh equipment scale. Repeated updates
    // must produce the same result rather than accumulate the prior factor.
    equipment_scale(cpu, native, scaled);
    const float changed_native[3] = {2, 5, 0.75f}, changed_scaled[3] = {6, 20, 3.75f};
    equipment_scale(cpu, changed_native, changed_scaled);

    // Find the private marker after an unrelated first parameter.
    ST64(base + 0xc000, base + 0xc040);
    ST64(base + 0xc010, base + 0xd100);
    ST64(base + 0xc050, marker);
    ST64(base + 0xc058, base + 0xd000);
    ST16(base + 0xc060, 3);
    equipment_scale(cpu, native, scaled);
    equipment_holder = base + 0xa800;  // Resolve the current holder on every call.
    equipment_scale(cpu, native, native);
    equipment_holder = base + 0xa000;
    equipment_scale(cpu, native, scaled);
    return marker;
}

static void test_large_parameter_pack(Cpu *cpu) {
    ActorSpawn req = {.name = "Enemy_LargePack", .position = {2, 3, 4}, .scale = {1, 1, 1}, .count = 1,
        .param_count = 11, .params = {
            {.key = "Arrow", .type = ACTOR_PARAM_STRING, .value.string = "FireArrow"},
            {.key = "Bow", .type = ACTOR_PARAM_STRING, .value.string = "Weapon_Bow_035"},
            {.key = "Pipe", .type = ACTOR_PARAM_STRING, .value.string = "BokoblinPipe"},
            {.key = "FlagA", .type = ACTOR_PARAM_BOOL, .value.boolean = true},
            {.key = "FlagB", .type = ACTOR_PARAM_BOOL, .value.boolean = false},
            {.key = "IntegerA", .type = ACTOR_PARAM_INT, .value.integer = -123},
            {.key = "IntegerB", .type = ACTOR_PARAM_INT, .value.integer = 456},
            {.key = "IntegerC", .type = ACTOR_PARAM_INT, .value.integer = INT32_MAX},
            {.key = "NumberA", .type = ACTOR_PARAM_FLOAT, .value.number = 1.25f},
            {.key = "NumberB", .type = ACTOR_PARAM_FLOAT, .value.number = -2.5f},
            {.key = "NumberC", .type = ACTOR_PARAM_FLOAT, .value.number = 3.75f},
        }, .notice = {.text = "{actor}: {count}", .display_name = "LargePack"}};
    int before = made, before_notice = notice_count;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(made == before + 1 && strings == 3 && raw_count == 9 && entry_count == 12 && pack_used == 184);
    assert(!strcmp((char *)(uintptr_t)entries[0].key, "@P"));
    for (int i = 0; i < req.param_count; i++)
        assert(!strcmp((char *)(uintptr_t)entries[i + 1].key, req.params[i].key));
    assert(!strcmp((char *)entries[1].value, "FireArrow"));
    assert(!strcmp((char *)entries[2].value, "Weapon_Bow_035"));
    assert(!strcmp((char *)entries[3].value, "BokoblinPipe"));
    assert(entries[4].type == 3 && entries[4].value[0] == 1 && entries[5].value[0] == 0);
    int32_t integer;
    float number;
    memcpy(&integer, entries[8].value, sizeof integer);
    memcpy(&number, entries[11].value, sizeof number);
    assert(integer == INT32_MAX && number == 3.75f);
    assert(notice_count == before_notice + 1 && !strcmp(notices[before_notice].notice.display_name, "LargePack"));
    req.rotation[2] = 15;
    assert(actor_spawn_submit(&req));
    req.rotation[2] = 0;
    req.scale[0] = req.scale[1] = req.scale[2] = 3;
    assert(actor_spawn_submit(&req));
    // Keep a non-unit transform when it fits, even with @R omitted. Its private
    // scale key still reaches the equipment-instance importer in this layout.
    strcpy(req.params[1].value.string, "B");
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(entry_count == 13 && pack_used == 192 && !strcmp((char *)(uintptr_t)entries[1].key, "@S"));
    assert(entries[1].key == actor_mgr_scale_key());
    assert(params[2][0] == 3 && params[2][1] == 3 && params[2][2] == 3);

    req = (ActorSpawn){.name = "Enemy_ParameterCap", .scale = {1, 1, 1}, .count = 1};
    for (int i = 0; i < ACTOR_SPAWN_MAX_PARAMS; i++) {
        snprintf(req.params[i].key, sizeof req.params[i].key, "Flag%d", i);
        req.params[i].type = ACTOR_PARAM_BOOL;
        req.params[i].value.boolean = (i & 1) != 0;
    }
    req.param_count = 15;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(entry_count == 17 && pack_used == 192);  // Exact fit retains @R.
    req.param_count = ACTOR_SPAWN_MAX_PARAMS;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(entry_count == 17 && pack_used == 181);
    for (int i = 0; i < req.param_count; i++)
        assert(entries[i + 1].type == 3 && entries[i + 1].value[0] == (i & 1));
    req.rotation[1] = 1;
    assert(actor_spawn_submit(&req));
    req.param_count = ACTOR_SPAWN_MAX_PARAMS + 1;
    assert(actor_spawn_submit(&req));
}

static void test_spawn_notices(Cpu *cpu) {
    int before = notice_count;
    int before_ticks = notice_ticks, before_clears = notice_clears;
    ActorSpawn req = {.name = "Enemy_Notice", .scale = {1, 1, 1}, .count = 6,
        .notice = {.text = "{name}: {count} of {actor} %s", .display_name = "External_Name"}};
    refusal_pattern = 0x15;  // Three refusals, including one after the frame boundary.
    assert(!actor_spawn_submit(&req));
    strcpy(req.notice.text, "Changed_After_Submit");
    strcpy(req.notice.display_name, "Changed_Name");
    tick(cpu);
    assert(g_spawn_actors == 2 && g_spawn_succeeded == 2 && notice_count == before);
    tick(cpu);
    assert(!g_spawn_actors && !g_spawn_succeeded && notice_count == before + 1);
    assert(!strcmp(notices[before].name, req.name) && notices[before].count == 3);
    assert(!strcmp(notices[before].notice.text, "{name}: {count} of {actor} %s"));
    assert(!strcmp(notices[before].notice.display_name, "External_Name"));

    req.count = 3;
    refusal_pattern = 7;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(notice_count == before + 1 && !g_spawn_succeeded);  // All refused.

    // Even equal actor names remain separate packets and each emits one summary.
    req.count = 1;
    assert(!actor_spawn_submit(&req));
    req.count = 2;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(notice_count == before + 3);
    assert(notices[before + 1].count == 1 && notices[before + 2].count == 2);

    req.front = req.relative = true;
    req.count = 5;
    camera_ready = true;
    camera_yaw = 0;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(g_spawn_succeeded == 4 && notice_count == before + 3);
    camera_ready = false;
    tick(cpu);  // A final pre-native failure still closes the partial success summary.
    assert(notice_count == before + 4 && notices[before + 3].count == 4 && !g_spawn_succeeded);
    camera_ready = true;
    req.front = req.relative = false;

    req.count = 6;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(g_spawn_succeeded == 4 && notice_count == before + 4);
    ST64(base + 0x1060, base + 0x7100);
    tick(cpu);  // A partial old packet must never report in the new world.
    assert(!g_spawn_actors && !g_spawn_succeeded && notice_count == before + 4);
    req.count = 1;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(notice_count == before + 5 && notices[before + 4].count == 1);

    req.count = 6;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    loading = true;
    tick(cpu);
    loading = false;
    tick(cpu);
    assert(!g_spawn_actors && !g_spawn_succeeded && notice_count == before + 5);

    assert(!actor_spawn_submit(&req));
    tick(cpu);
    ST64(base + 8, base + 0x2100);
    tick(cpu);  // Creator replacement also invalidates a partial packet.
    ST64(base + 8, base + 0x2000);
    tick(cpu);
    assert(!g_spawn_actors && !g_spawn_succeeded && notice_count == before + 5);

    req.count = 6;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(g_spawn_succeeded == 4);
    actor_spawn_reset();
    assert(!g_spawn_succeeded);
    tick(cpu);
    assert(notice_count == before + 5);
    req.count = 1;
    assert(!actor_spawn_submit(&req));
    tick(cpu);
    assert(notice_count == before + 6 && notices[before + 5].count == 1);
    assert(notice_ticks > before_ticks && notice_clears == before_clears + 5);
}

static void test_mixed_deck(Cpu *cpu) {
    actor_spawn_reset();
    made = notice_count = 0;
    title = loading = event = host_menu = false;
    pause_state = 0;
    tick(cpu);
    ActorSpawn spawn = {.name = "Item_Fruit_A", .scale = {1,1,1}, .count = 6};
    ActorLiveCommand weather = {.weather=true}, strike = {.strike=true}, fog = {.atmosphere=true};
    pause_state = 4;
    actor_spawn_frame();
    assert(!actor_spawn_submit_card(&spawn));
    assert(!actor_spawn_submit_action(&weather));
    assert(!actor_spawn_submit_action(&strike));
    spawn.count = 1;
    assert(!actor_spawn_submit_card(&spawn));
    assert(!actor_spawn_submit_action(&fog));
    actor_mgr_world_tick(cpu);
    tick(cpu);
    assert(!action_count && !made);
    pause_state = 0;
    actor_spawn_frame();
    for (int i = 0; i < 8; i++) { actor_mgr_world_tick(cpu); tick(cpu); }
    assert(made == 7 && notice_count == 2 && action_count == 3 && !g_spawn_count);
    assert(actions[0].spawned == 6 && actions[0].type == 'W');
    assert(actions[1].spawned == 6 && actions[1].type == 'S');
    assert(actions[2].spawned == 7 && actions[2].type == 'A');

    // Large decks count requests, not the number of Actors within each card.
    spawn.count = 32;
    for (int i = 0; i < CARD_QUEUE_CAP; i++) assert(!actor_spawn_submit_card(&spawn));
    assert(!strcmp(actor_spawn_submit_action(&fog), "Card queue is full"));
    actor_spawn_reset();
    tick(cpu);
    assert(!actor_spawn_submit_action(&strike));
    loading = true;
    actor_spawn_frame();
    loading = false;
    actor_mgr_world_tick(cpu); // Manager may run before Link validates the new world.
    tick(cpu);
    assert(action_count == 3 && !g_spawn_count);
}

static void test_event_fifo(Cpu *cpu) {
    actor_spawn_reset();
    made = action_count = 0;
    title = loading = event = host_menu = pending_event = false;
    pause_state = 0;
    tick(cpu);
    ActorLiveCommand request = {.event=true}, weather = {.weather=true};
    ActorSpawn spawn = {.name="Item_Fruit_A",.scale={1,1,1},.count=1};
    assert(!actor_spawn_submit_action(&request));
    assert(!actor_spawn_submit_action(&weather));
    assert(!actor_spawn_submit_card(&spawn));
    actor_mgr_world_tick(cpu);
    tick(cpu);
    assert(action_count == 1 && actions[0].type == 'E' && !made && g_spawn_count == 2);
    actor_mgr_world_tick(cpu);
    tick(cpu);
    assert(action_count == 1 && !made && g_spawn_count == 2);
    pending_event = false;
    event = true;
    actor_mgr_world_tick(cpu);
    tick(cpu);
    assert(action_count == 1 && !made && g_spawn_count == 2);
    event = false;
    actor_mgr_world_tick(cpu);
    tick(cpu);
    assert(action_count == 2 && actions[1].type == 'W' && made == 1 && !g_spawn_count);
}

int main(void) {
#ifdef _WIN32
    void *mem = VirtualAlloc((void *)(uintptr_t)base, 0x40000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *mem = mmap((void *)(uintptr_t)base, 0x40000, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
#endif
    assert(mem == (void *)(uintptr_t)base);
    g_site.player_info = base;
    g_site.actor_creator = base + 8;
    g_site.actor_create_heap = base + 16;
    g_site.actor_create = 1;
    g_site.inst_params_vt = base + 0x6000;
    g_site.inst_params_init = 2;
    g_site.inst_params_add = 3;
    g_site.inst_params_add_string = 4;
    ST64(base, base + 0x1000);
    ST64(base + 8, base + 0x2000);
    ST64(base + 16, base + 0x3000);
    ST64(base + 0x3028, base + 0x4000);
    ST64(base + 0x1060, base + 0x7000);
    float link[3] = {100, 200, 300};
    memcpy((void *)(uintptr_t)(base + 0x1088), link, sizeof link);
    Cpu cpu;
    memset(&cpu, 0xa5, sizeof cpu);
    cpu.sp = base + 0xf000;
    expected_sp = cpu.sp - 0x800;
    equipment_scale_setup();
    const float native_scale[3] = {1.5f, 2, 0.25f};
    int before_unregistered = equipment_owner_calls;
    equipment_scale(&cpu, native_scale, native_scale);
    assert(equipment_owner_calls == before_unregistered);
    strcpy((char *)(uintptr_t)(base + 0xd100), "@S");
    assert(rt_actor_mgr_instance_key(base + 0xd100) == base + 0xd100);
    ActorSpawn req = {.name = "Enemy_Test", .position = {1, 2, 3}, .rotation = {90, 180, -90},
                      .scale = {1, 2, 3}, .relative = true, .count = 6};

    assert(actor_spawn_submit(&req));  // no game-thread snapshot yet
    title = true;
    tick(&cpu);
    assert(actor_spawn_submit(&req));
    title = false;
    tick(&cpu);
    int reads = world_reads;
    assert(!actor_spawn_submit(&req));
    assert(world_reads == reads);  // submit never queries guest state
    tick(&cpu);
    assert(made == 4 && g_spawn_actors == 2);
    assert(notice_count == 0);  // One packet spans the four-per-frame budget.
    for (int k = 0; k < 3; k++) assert(positions[0][k] == link[k] + req.position[k]);
    assert(fabsf(params[1][0] - 1.5707963f) < 0.00001f);
    assert(fabsf(params[1][1] - 3.1415927f) < 0.00001f);
    assert(params[2][0] == 1 && params[2][1] == 2 && params[2][2] == 3);
    assert(raw_count == 3 && entry_count == 3 && pack_used == 63);
    uint64_t actor_mgr_scale_key = pending_keys[0][2];
    uint64_t equipment_marker = test_equipment_scale(&cpu, actor_mgr_scale_key);

    ActorSpawn second = req;
    strcpy(second.name, "Mod_Custom_Actor");
    second.relative = false;
    second.count = 1;
    pause_state = 2;
    actor_spawn_frame();
    now += 60000000000ull;
    int before_paused_notice_ticks = notice_ticks;
    // Link's update can be suspended for the entire time in the inventory.
    // A packet sent *during* the pause must queue behind the unfinished one.
    actor_spawn_frame();
    assert(!actor_spawn_submit(&second));
    ST64(base + 0x1060, 0);  // A menu may leave no currently published Link.
    tick(&cpu);
    assert(made == 4 && g_spawn_actors == 3);  // accepted work survives a long pause
    assert(notice_ticks == before_paused_notice_ticks);
    pause_state = 4;
    actor_spawn_frame();
    tick(&cpu);
    assert(made == 4 && g_spawn_actors == 3);
    host_menu = true;
    pause_state = 0;
    actor_spawn_frame();
    tick(&cpu);
    assert(made == 4 && g_spawn_actors == 3);
    host_menu = false;
    ST64(base + 0x1060, base + 0x7000);
    event = true;
    actor_spawn_frame();
    tick(&cpu);
    assert(made == 4 && g_spawn_actors == 3);
    assert(notice_ticks == before_paused_notice_ticks);
    event = false;
    tick(&cpu);
    assert(made == 7 && !strcmp(names[6], second.name));
    assert(notice_count == 2 && notices[0].count == 6 && notices[1].count == 1);
    assert(!strcmp(notices[0].name, req.name) && !strcmp(notices[1].name, second.name));
    assert(positions[6][0] == 1 && positions[6][1] == 2 && positions[6][2] == 3);

    strcpy(second.name, "Missing_Actor");
    int before_refused_text = g_spawn_text_count;
    assert(!actor_spawn_submit(&second));
    tick(&cpu);
    assert(made == 8 && refused == 1 && g_spawn_actors == 0);
    assert(notice_count == 2);  // Admission and native refusal never report success.
    assert(g_spawn_text_count == before_refused_text);
    req.count = 32;
    assert(!actor_spawn_submit(&req));
    assert(actor_spawn_submit(&second));
    ST64(base + 0x1060, base + 0x7100);  // a different Link cancels the old world's work
    tick(&cpu);
    assert(g_spawn_actors == 0 && made == 8);
    assert(notice_count == 2);
    assert(!actor_spawn_submit(&second));
    loading = true;
    tick(&cpu);
    assert(g_spawn_actors == 0 && actor_spawn_submit(&second));
    loading = false;
    tick(&cpu);
    // Loading may start and finish without a single Link update. Even if the
    // game reuses Link's address, the old queue belongs to the previous world.
    for (int i = 0; i < 2; i++) {
        now += 30000000000ull;
        if (i == 0) {
            pause_state = 4;
            actor_spawn_frame();
        } else {
            host_menu = true;  // F1 can stop guest frames altogether.
        }
        assert(!actor_spawn_submit(&second));
        pause_state = 0;
        host_menu = false;
        loading = i == 0;
        title = i == 1;
        actor_spawn_frame();
        assert(actor_spawn_submit(&second));
        title = loading = false;
        actor_spawn_frame();
        assert(actor_spawn_submit(&second));
        tick(&cpu);
        assert(made == 8 && notice_count == 2);
    }
    now += 1000000001ull;
    assert(actor_spawn_submit(&second));  // stale admission snapshot
    tick(&cpu);

    ActorSpawn bad = second;
    memset(bad.name, 'x', sizeof bad.name);
    assert(actor_spawn_submit(&bad));
    bad = second;
    strcpy(bad.name, "../Actor");
    assert(actor_spawn_submit(&bad));
    bad = second;
    bad.position[0] = NAN;
    assert(actor_spawn_submit(&bad));
    bad = second;
    bad.scale[1] = 0;
    assert(actor_spawn_submit(&bad));
    bad = second;
    bad.count = 33;
    assert(actor_spawn_submit(&bad));

    bad = second;
    bad.param_count = ACTOR_SPAWN_MAX_PARAMS + 1;
    assert(actor_spawn_submit(&bad));
    bad.param_count = -1;
    assert(actor_spawn_submit(&bad));
    bad = second;
    bad.param_count = 1;
    strcpy(bad.params[0].key, "@S");
    assert(actor_spawn_submit(&bad));
    strcpy(bad.params[0].key, "Bad.Key");
    assert(actor_spawn_submit(&bad));
    memset(bad.params[0].key, 'x', sizeof bad.params[0].key);
    assert(actor_spawn_submit(&bad));
    strcpy(bad.params[0].key, "EquipItem1");
    bad.params[0].type = ACTOR_PARAM_VEC3 + 1;
    assert(actor_spawn_submit(&bad));
    bad.params[0].type = ACTOR_PARAM_STRING;
    memset(bad.params[0].value.string, 'x', sizeof bad.params[0].value.string);
    assert(actor_spawn_submit(&bad));
    bad.params[0].type = ACTOR_PARAM_FLOAT;
    bad.params[0].value.number = INFINITY;
    assert(actor_spawn_submit(&bad));
    bad.params[0].type = ACTOR_PARAM_VEC3;
    bad.params[0].value.vector[2] = NAN;
    assert(actor_spawn_submit(&bad));
    bad.params[0].type = ACTOR_PARAM_INT;
    bad.param_count = 2;
    bad.params[1] = bad.params[0];
    assert(actor_spawn_submit(&bad));

    ActorSpawn typed = {.name = "Enemy_Typed", .position = {1, 2, 3}, .scale = {1, 1, 1}, .count = 1,
        .param_count = 5, .params = {
            {.key = "EquipItem1", .type = ACTOR_PARAM_STRING, .value.string = "Weapon_Test"},
            {.key = "Signed", .type = ACTOR_PARAM_INT, .value.integer = -123},
            {.key = "Number", .type = ACTOR_PARAM_FLOAT, .value.number = 1.25f},
            {.key = "Flag", .type = ACTOR_PARAM_BOOL, .value.boolean = true},
            {.key = "Vector", .type = ACTOR_PARAM_VEC3, .value.vector = {4, 5, 6}},
        }};
    assert(!actor_spawn_submit(&typed));
    strcpy(typed.params[0].value.string, "Changed_After_Submit");
    tick(&cpu);
    assert(raw_count == 6 && strings == 1 && entry_count == 7 && pack_used == 120);
    assert(!strcmp((char *)entries[2].value, "Weapon_Test") && entries[2].type == 5);
    int32_t integer; float number, vector[3];
    memcpy(&integer, entries[3].value, 4);
    memcpy(&number, entries[4].value, 4);
    memcpy(vector, entries[6].value, 12);
    assert(entries[3].type == 0 && entries[3].size == 4 && integer == -123);
    assert(entries[4].type == 2 && entries[4].size == 4 && number == 1.25f);
    assert(entries[5].type == 3 && entries[5].size == 1 && entries[5].value[0] == 1);
    assert(entries[6].type == 4 && entries[6].size == 12 && vector[2] == 6);
    int typed_index = made - 1;
    uint64_t equip_key = pending_keys[typed_index][2];
    memset((void *)(uintptr_t)expected_sp, 0xcc, 0x700);
    assert(!strcmp((char *)(uintptr_t)pending_names[typed_index], "Enemy_Typed"));
    assert(!strcmp((char *)(uintptr_t)pending_keys[typed_index][0], "@P"));
    assert(!strcmp((char *)(uintptr_t)pending_keys[typed_index][1], "@R"));
    assert(!strcmp((char *)(uintptr_t)equip_key, "EquipItem1"));
    int texts = g_spawn_text_count;
    assert(!actor_spawn_submit(&typed));
    tick(&cpu);
    assert(equip_key == pending_keys[made - 1][2] && g_spawn_text_count == texts);

    // The native adder silently drops a parameter beyond 192 bytes. Reject the
    // whole request before it enters the queue, including transform overhead.
    bad = typed;
    bad.rotation[1] = 1;
    bad.param_count = 2;
    strcpy(bad.params[0].key, "A");
    strcpy(bad.params[1].key, "B");
    bad.params[0].type = bad.params[1].type = ACTOR_PARAM_STRING;
    memset(bad.params[0].value.string, 'a', 95); bad.params[0].value.string[95] = 0;
    memset(bad.params[1].value.string, 'b', 95); bad.params[1].value.string[95] = 0;
    assert(actor_spawn_submit(&bad));
    // Exactly 192 bytes is accepted; one more is refused. An explicit scale
    // adds another 21-byte vector and is counted in that same limit.
    memset(bad.params[1].value.string, 'b', 35); bad.params[1].value.string[35] = 0;
    assert(!actor_spawn_submit(&bad));
    tick(&cpu);
    assert(pack_used == 192);
    bad.params[1].value.string[35] = 'b'; bad.params[1].value.string[36] = 0;
    assert(actor_spawn_submit(&bad));
    bad.params[1].value.string[35] = 0;
    bad.scale[0] = 2;
    assert(actor_spawn_submit(&bad));
    bad.params[1].value.string[14] = 0;
    assert(!actor_spawn_submit(&bad));
    tick(&cpu);
    assert(pack_used == 192 && raw_count == 3 && strings == 2 && entry_count == 5);
    assert(pending_keys[made - 1][2] == actor_mgr_scale_key);

    ActorSpawn front = {.name = "Enemy_Front", .position = {2, 3, 4}, .scale = {1, 1, 1},
                        .relative = true, .front = true, .count = 1};
    camera_yaw = 90;
    assert(!actor_spawn_submit(&front));
    tick(&cpu);
    assert(positions[made - 1][0] == 104 && positions[made - 1][1] == 203 && positions[made - 1][2] == 302);
    assert(raw_count == 2 && entry_count == 2);  // default scale omits @S
    camera_yaw = -90;
    assert(!actor_spawn_submit(&front));
    tick(&cpu);
    assert(positions[made - 1][0] == 96 && positions[made - 1][2] == 298);
    front.relative = false;
    assert(actor_spawn_submit(&front));
    front.relative = true;
    int before_camera = made;
    int before_camera_notice = notice_count;
    camera_ready = false;
    assert(!actor_spawn_submit(&front));
    tick(&cpu);
    camera_ready = true; camera_yaw = NAN;
    assert(!actor_spawn_submit(&front));
    tick(&cpu);
    assert(made == before_camera && !g_spawn_actors);
    assert(notice_count == before_camera_notice && !g_spawn_succeeded);

    memset((void *)(uintptr_t)(base + 0x1088), 0, sizeof link);
    tick(&cpu);
    front.front = false;
    assert(!actor_spawn_submit(&front));  // a live Link can be at the origin
    tick(&cpu);
    assert(positions[made - 1][0] == 2 && positions[made - 1][1] == 3 && positions[made - 1][2] == 4);

    // Reward chest calls retain exactly two vectors and DropActor. The builder
    // does not impose the direct world queue's title/player conditions on them.
    ST64(base + 0x1060, 0);
    title = loading = true;
    Cpu before = cpu;
    int before_native_notice = notice_count;
    float rotation[3] = {0, 0, 0};
    assert(actor_spawn_native(&cpu, "TBox_Field_Iron", link, rotation, NULL, "Item_Test", base + 0x5000));
    assert(raw_count == 2 && strings == 1 && !strcmp(drop_actor, "Item_Test"));
    assert(!memcmp(&cpu, &before, sizeof cpu));
    assert(actor_spawn_native(&cpu, "TBox_Field_Iron", link, rotation, NULL, "Item_Test", base + 0x5000));
    assert(!memcmp(&cpu, &before, sizeof cpu));
    const float ordinary_scale[3] = {3, 3, 3};
    assert(actor_spawn_native(&cpu, "Ordinary_Native_Actor", link, rotation, ordinary_scale, NULL, base + 0x5000));
    assert(notice_count == before_native_notice);  // Reward/native callers keep their own feedback.
    uint64_t ordinary_scale_key = pending_keys[made - 1][2];
    assert(!strcmp((char *)(uintptr_t)ordinary_scale_key, "@S"));
    assert(ordinary_scale_key != actor_mgr_scale_key);
    assert(rt_actor_mgr_instance_key(ordinary_scale_key) == ordinary_scale_key);
    assert(rt_actor_mgr_instance_key(actor_mgr_scale_key) == equipment_marker);
    // Exhaustion fails closed without calling the creator or overwriting a
    // queued job's names/keys. Existing interned text remains usable.
    for (int i = 0; g_spawn_text_count < ACTOR_SPAWN_TEXT_CAP - 1; i++) {
        char text[64]; snprintf(text, sizeof text, "Param_%d", i);
        assert(spawn_text(text));
    }
    ActorSpawnParam overflow_keys[] = {{.key = "NewKeyA", .type = ACTOR_PARAM_BOOL},
                                      {.key = "NewKeyB", .type = ACTOR_PARAM_BOOL}};
    int before_partial = made;
    assert(!actor_spawn_build(&cpu, "TBox_Field_Iron", link, rotation, NULL, NULL, overflow_keys, 2, base + 0x5000));
    assert(made == before_partial && g_spawn_text_count == ACTOR_SPAWN_TEXT_CAP - 1);
    assert(spawn_text("Final_Key"));
    int before_full = made;
    assert(!actor_spawn_native(&cpu, "New_Name_At_Capacity", link, rotation, NULL, NULL, base + 0x5000));
    assert(made == before_full);
    assert(actor_spawn_native(&cpu, "TBox_Field_Iron", link, rotation, NULL, "Item_Test", base + 0x5000));
    assert(!strcmp((char *)(uintptr_t)equip_key, "EquipItem1"));
    actor_spawn_reset();
    assert(!g_spawn_count && !g_spawn_actors && !g_spawn_seen_ns && !g_spawn_link);
    assert(!g_spawn_text && !g_spawn_text_count);
    assert(rt_actor_mgr_instance_key(actor_mgr_scale_key) == actor_mgr_scale_key);
    assert(rt_actor_mgr_instance_key(equipment_marker) == equipment_marker);
    int before_reset_scale = equipment_owner_calls;
    equipment_scale(&cpu, native_scale, native_scale);
    assert(equipment_owner_calls == before_reset_scale);
    title = loading = false;
    ST64(base + 0x1060, base + 0x7000);
    tick(&cpu);
    ActorSpawn reboot = {.name = "Enemy_Reboot", .scale = {1, 1, 1}, .count = 1};
    assert(!actor_spawn_submit(&reboot));
    tick(&cpu);
    assert(raw_count == 2 && entry_count == 2);
    assert(rt_actor_mgr_instance_key(actor_mgr_scale_key) == actor_mgr_scale_key);
    equipment_scale(&cpu, native_scale, native_scale);
    assert(equipment_owner_calls == before_reset_scale);
    reboot.scale[0] = 2; reboot.scale[1] = 3; reboot.scale[2] = 4;
    assert(!actor_spawn_submit(&reboot));
    tick(&cpu);
    uint64_t reboot_key = pending_keys[made - 1][2];
    uint64_t reboot_marker = rt_actor_mgr_instance_key(reboot_key);
    assert(reboot_key != actor_mgr_scale_key && reboot_marker != reboot_key && reboot_marker != equipment_marker);
    assert(rt_actor_mgr_instance_key(actor_mgr_scale_key) == actor_mgr_scale_key);
    equipment_scale(&cpu, native_scale, native_scale);  // Old boot's marker stays unrecognised.
    ST64(base + 0xc050, reboot_marker);
    memcpy((void *)(uintptr_t)(base + 0xd000), reboot.scale, sizeof reboot.scale);
    const float reboot_scaled[3] = {3, 6, 1};
    equipment_scale(&cpu, native_scale, reboot_scaled);
    test_large_parameter_pack(&cpu);
    test_spawn_notices(&cpu);
    test_mixed_deck(&cpu);
    test_event_fifo(&cpu);
    puts("actor spawn: typed native ABI, exact pack limits, persistent keys/names, unit and equipment scale, front placement, FIFO, CPU/SP/FP, pause, scenes, reset, chests and packet success notices passed");
    return 0;
}
