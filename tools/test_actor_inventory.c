// Synthetic pouch records and native ABI stubs; no game files or save editing.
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
static uint64_t fpcr = 123, fpsr = 456;
static uint64_t test_get_fpcr(void) { return fpcr; }
static uint64_t test_get_fpsr(void) { return fpsr; }
static void test_set_fpcr(uint64_t value) { fpcr = value; }
static void test_set_fpsr(uint64_t value) { fpsr = value; }
#define rt_get_fpcr test_get_fpcr
#define rt_get_fpsr test_get_fpsr
#define rt_set_fpcr test_set_fpcr
#define rt_set_fpsr test_set_fpsr
#include "../runtime/actor_inventory.c"

uint64_t rt_log_bytes;  // (rt.h's LOG: runtime/dispatch.c)
void rt_log_capped(void) {}

GameSites g_site;
const char *g_game_version = "1.9.0";
static const uint64_t memory = GUEST_LO + 0x6000000;
static uint64_t mgr, test_player, equipment, inventory[4], expected_sp;
static int page_counts[5], page_items[5][20];
static int depth, erased, scheduled, notices;
static char last_notice[512];
static ActorNoticeOptions last_options;
static uint64_t last_target;
static bool protected_item;
static uint64_t blocked_target;
static bool exact_available, context_available, paused, loading;
static uint64_t frame;
static float delta;
bool framepace_title_ui(void) { return false; }
bool framepace_loading_ui(void) { return loading; }
bool framepace_paused(void) { return paused; }
bool framepace_in_event(void) { return false; }
bool menu_is_open(void) { return false; }
uint64_t framepace_game_frame(void) { return frame; }
float framepace_game_delta(void) { return delta; }

static void rebuild(void) {
    int n = 0;
    uint64_t previous = mgr + 0x68;
    for (int i = 0; i < 4; i++) if (inventory[i]) {
        ST64(previous + 8, inventory[i]);
        previous = inventory[i];
        n++;
    }
    ST64(previous + 8, mgr + 0x68);
    ST32(mgr + 0x78, n); ST32(mgr + 0x90, 420 - n); ST32(mgr + 0x7c, 0);
}
static void erase(uint64_t target) {
    bool found = false;
    for (int i = 0; i < 4; i++) if (inventory[i] == target) inventory[i] = 0, found = true;
    assert(found);
    last_target = target;
    rebuild();
}
bool items_native_context(uint64_t *manager, uint64_t *vt) { *manager = mgr; *vt = memory + 0x70000; return context_available; }
bool actor_inventory_erase_available(void) { return exact_available; }
const char *actor_inventory_erase_native(Cpu *cpu, uint64_t manager, uint64_t item) {
    assert(depth == 1 && manager == mgr && !LD8(item + 0x24));
    (void)cpu;
    erased++; erase(item);
    return NULL;
}
int items_native_give(Cpu *cpu, const char *actor, int count) {
    assert(!strcmp(actor, "Weapon_Sword_Fixture") && count == 3);
    (void)cpu;
    return 2;
}
static bool no_chinese_name;
void actor_catalog_chinese_name(const char *actor, char name[256]) {
    strcpy(name, no_chinese_name ? "" : !strcmp(actor, "Weapon_Bow_Fixture") ? "原生弓" : "原生剑");
}
int actor_catalog_native_category(const char *actor) {
    if (!strcmp(actor, "Weapon_Sword_Unclassified")) return ACTORCAT_OTHER;
    if (!strcmp(actor, "Weapon_Spear_MetadataUnavailable")) return -1;
    if (!strcmp(actor, "Mod-GreatBlade")) return ACTORCAT_LSWORD;
    if (!strcmp(actor, "CustomPolearm")) return ACTORCAT_SPEAR;
    return ACTORCAT_SWORD;
}
const GameItem *items_by_actor(const char *actor) {
    static GameItem item;
    return !strcmp(actor, "Weapon_Sword_070") || !strcmp(actor, "Weapon_Shield_Mod-Fixture") ? NULL : &item;
}
void actor_notice_message(const char *message, ActorNoticeOptions options) {
    assert(options.group == 44);
    snprintf(last_notice, sizeof last_notice, "%s", message);
    last_options = options;
    notices++;
}
bool quick_drop_action_init(void) { return true; }
bool quick_drop_action_busy(void) { return false; }
QuickDropResult quick_drop_action_result(void) { return QUICK_DROP_COMPLETE; }
bool quick_drop_action_inventory_check(Cpu *cpu, uint64_t manager, uint64_t item, int tab, int slot,
    const char *name, const char **reason) {
    assert(depth == 1 && manager == mgr && tab >= 0 && slot >= 0 && item && name[0]);
    (void)cpu;
    if (protected_item || item == blocked_target || !strcmp(name, "Weapon_Sword_070") || !strcmp(name, "Weapon_Sword_502")) {
        *reason = "protected-name"; return false;
    }
    if ((int32_t)LD32(item + 0x20) <= 0) { *reason = "invalid-item"; return false; }
    return true;
}
void guest_call(Cpu *cpu, uint64_t fn) {
    assert(cpu->sp == expected_sp);
    uint64_t result = 0;
    if (fn == g_site.pouch_lock) { assert(!depth && cpu->x[0] == mgr + 0x28); depth++; }
    else if (fn == g_site.pouch_unlock) { assert(depth == 1); depth--; }
    else if (fn == g_site.pouch_page_count) {
        assert(depth == 1 && cpu->x[1] < 5);
        result = page_counts[cpu->x[1]];
    }
    else if (fn == g_site.pouch_page_item) {
        assert(depth == 1 && cpu->x[1] < 5 && cpu->x[2] < (uint64_t)page_counts[cpu->x[1]]);
        unsigned i = page_items[cpu->x[1]][cpu->x[2]];
        assert(i < 4); result = inventory[i];
    } else if (fn == g_site.pouch_item_remove) {
        assert(depth == 1 && cpu->x[0] == mgr);
        uint64_t target = cpu->x[1] - 0x28;
        assert(!LD8(target + 0x24));
        erased++; erase(target);
    } else if (fn == g_site.player_actor) result = test_player;
    else if (fn == g_site.pouch_default_name) result = memory + 0x70000;
    else if (fn == g_site.pouch_unequip) {
        assert(depth == 1 && !scheduled && cpu->x[0] == mgr && cpu->x[1] == 0 && cpu->x[2] == 0);
        assert(LD8(inventory[0] + 0x24));
        ST8(inventory[0] + 0x24, 0);
        result = memory + 0x70000;
    }
    else if (fn == g_site.player_equipment) result = equipment;
    else if (fn == g_site.player_schedule_equip) {
        assert(cpu->x[0] == test_player && cpu->x[2] == UINT32_MAX);
        scheduled++;
    } else assert(!"unexpected native call");
    cpu->x[0] = result;
    cpu->x[7] = UINT64_MAX; cpu->v[5] = UINT64_MAX; cpu->sp += 0x10;
    fpcr = fpsr = UINT64_MAX;
}
static void fixture(void) {
    memset((void *)(uintptr_t)memory, 0, 0x80000);
    actor_inventory_reset();
    mgr = memory; test_player = memory + 0x50000; equipment = memory + 0x60000;
    g_site = (GameSites){.pouch_lock=1, .pouch_unlock=2, .pouch_page_count=3, .pouch_page_item=4,
        .pouch_item_remove=5, .player_actor=6, .pouch_default_name=7, .player_equipment=8,
        .player_schedule_equip=9, .pouch_unequip=10, .player_info=memory + 0x70010};
    ST64(g_site.player_info, memory + 0x70020);
    ST64(equipment + 0x10, memory + 0x700a0);
    strcpy((char *)(uintptr_t)(memory + 0x700a0), "Weapon_Sword_Fixture");
    ST32(mgr + 0x44498, 3);
    memset(page_counts, 0, sizeof page_counts); memset(page_items, 0, sizeof page_items);
    page_counts[0] = 2; page_counts[1] = page_counts[2] = 1;
    page_items[0][1] = 1; page_items[1][0] = 2; page_items[2][0] = 3;
    for (int i = 0; i < 4; i++) {
        inventory[i] = memory + 0x46000 + i * 0x100;
        ST32(inventory[i] + 0x18, i < 2 ? 0 : i == 2 ? 1 : 3);
        ST32(inventory[i] + 0x20, 1000);
        ST8(inventory[i] + 0x25, 1);
        ST64(inventory[i] + 0x30, inventory[i] + 0x60);
        strcpy((char *)(uintptr_t)(inventory[i] + 0x60), i < 2 ? "Weapon_Sword_Fixture" : i == 2 ? "Weapon_Bow_Fixture" : "Weapon_Shield_Fixture");
    }
    rebuild();
    depth = erased = scheduled = notices = 0;
    protected_item = no_chinese_name = false; fpcr = 123; fpsr = 456;
    blocked_target = 0;
    exact_available = context_available = true; paused = loading = false; frame = 1; delta = 1.0f / 60;
}
static void execute(Cpu *cpu, ActorInventoryCommand cmd, bool awaiting) {
    Cpu before = *cpu;
    int changed = -1; bool pending = false;
    assert(!actor_inventory_execute(cpu, &cmd, "{name}/{actor}/{count}", (ActorNoticeOptions){.group=44}, &changed, &pending));
    assert(pending == awaiting && !memcmp(cpu, &before, sizeof before));
    assert(fpcr == 123 && fpsr == 456 && !depth);
}
int main(void) {
#ifdef _WIN32
    void *mapped = VirtualAlloc((void *)(uintptr_t)memory, 0x80000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *mapped = mmap((void *)(uintptr_t)memory, 0x80000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
#endif
    assert(mapped == (void *)(uintptr_t)memory);
    Cpu cpu = {.sp=memory + 0x7f000}; expected_sp = cpu.sp - 0x100;
    assert(category_matches(INVENTORY_SWORD, 0, "Weapon_Sword_Unclassified"));
    assert(category_matches(INVENTORY_SPEAR, 0, "Weapon_Spear_MetadataUnavailable"));
    assert(!category_matches(INVENTORY_LSWORD, 0, "Weapon_Sword_Unclassified"));
    ActorInventoryCommand cmd = {.remove=true, .selector=INVENTORY_SLOT, .category=INVENTORY_WEAPON, .slot=1, .count=1};
    fixture(); uint64_t first = inventory[0]; execute(&cpu, cmd, false);
    assert(erased == 1 && last_target == first && notices == 1);
    assert(!strcmp(last_notice, "原生剑/Weapon_Sword_Fixture/1"));
    fixture(); no_chinese_name = true; strcpy(cmd.display_name, "Category label");
    execute(&cpu, cmd, false);
    assert(!strcmp(last_notice, "Weapon_Sword_Fixture/Weapon_Sword_Fixture/1"));
    fixture(); cmd.slot = 2; uint64_t second = inventory[1]; execute(&cpu, cmd, false);
    assert(erased == 1 && last_target == second && inventory[0]);
    // Native pages define visible order, including category pages after gaps.
    fixture(); ST32(mgr + 0x44498, 5);
    memset(page_counts, 0, sizeof page_counts);
    page_counts[1] = 2; page_counts[4] = 2;
    page_items[1][0] = 2; page_items[1][1] = 0;
    page_items[4][0] = 3; page_items[4][1] = 1;
    ST32(inventory[2] + 0x18, 0); ST32(inventory[3] + 0x18, 0);
    first = inventory[0]; execute(&cpu, cmd, false);
    assert(last_target == first && inventory[1] && inventory[2] && inventory[3]);
    fixture();
    strcpy((char *)(uintptr_t)(inventory[0] + 0x60), "CustomPolearm");
    strcpy((char *)(uintptr_t)(inventory[1] + 0x60), "Mod-GreatBlade");
    strcpy((char *)(uintptr_t)(inventory[2] + 0x60), "CustomPolearm");
    ST32(inventory[2] + 0x18, 0);
    cmd.category = INVENTORY_SPEAR;
    uint64_t later_polearm = inventory[2]; execute(&cpu, cmd, false);
    assert(last_target == later_polearm && inventory[0] && inventory[1]);
    cmd.category = INVENTORY_WEAPON;
    // Invisible records do not occupy a slot in the visible category list.
    fixture(); cmd.slot = 1;
    ST8(inventory[0] + 0x25, 0);
    second = inventory[1]; execute(&cpu, cmd, false);
    assert(last_target == second && inventory[0]);
    // A visible but invalid/protected slot is rejected at its own position;
    // do not silently delete the next visible item instead.
    fixture(); ST32(inventory[0] + 0x20, 0);
    int invalid_changed; bool invalid_pending;
    const char *invalid_error = actor_inventory_execute(&cpu, &cmd, "", (ActorNoticeOptions){0}, &invalid_changed, &invalid_pending);
    assert(invalid_error && !strcmp(invalid_error, "invalid-item") && !erased && !invalid_changed && !invalid_pending);
    cmd.slot = 2;
    second = inventory[1]; execute(&cpu, cmd, false);
    assert(last_target == second && inventory[0]);
    fixture(); cmd.slot = 1;
    strcpy((char *)(uintptr_t)(inventory[0] + 0x60), "Weapon_Sword_070");
    invalid_error = actor_inventory_execute(&cpu, &cmd, "", (ActorNoticeOptions){0}, &invalid_changed, &invalid_pending);
    assert(invalid_error && !strcmp(invalid_error, "protected-name") && !erased && inventory[1]);
    cmd.slot = 2;
    fixture(); exact_available = false; int unsupported_changed; bool unsupported_pending;
    assert(actor_inventory_execute(&cpu, &cmd, "", (ActorNoticeOptions){0}, &unsupported_changed, &unsupported_pending));
    assert(!erased && inventory[1]);
    fixture(); exact_available = false; cmd.slot = 1; execute(&cpu, cmd, false); assert(erased == 1);
    fixture(); cmd.selector = INVENTORY_EQUIPPED; ST8(inventory[0] + 0x24, 1);
    execute(&cpu, cmd, true); assert(scheduled == 1 && !erased && actor_inventory_busy());
    actor_inventory_tick(&cpu); assert(!erased && actor_inventory_busy());
    ST8(inventory[0] + 0x24, 0); equipment = 0;
    actor_inventory_tick(&cpu); assert(erased == 1 && !actor_inventory_busy() && notices == 1);
    assert(!strcmp(last_notice, "原生剑/Weapon_Sword_Fixture/1"));
    assert(fpcr == 123 && fpsr == 456);
    fixture(); no_chinese_name = true; strcpy(cmd.display_name, "Category label");
    ST8(inventory[0] + 0x24, 1); execute(&cpu, cmd, true);
    assert(!notices);
    equipment = 0; actor_inventory_tick(&cpu);
    assert(!actor_inventory_busy() && notices == 1 &&
        !strcmp(last_notice, "Weapon_Sword_Fixture/Weapon_Sword_Fixture/1"));
    for (int unavailable = 0; unavailable < 2; unavailable++) {
        fixture(); ST8(inventory[0] + 0x24, 1);
        if (unavailable) g_site.pouch_unequip = 0;
        else ST8(mgr + 0x447d8, 1);
        int changed; bool awaiting;
        assert(actor_inventory_execute(&cpu, &cmd, "", (ActorNoticeOptions){0}, &changed, &awaiting));
        assert(!scheduled && !erased && LD8(inventory[0] + 0x24) && !actor_inventory_busy());
    }
    fixture(); cmd.selector = INVENTORY_RANDOM; cmd.category = INVENTORY_BOW;
    strcpy(cmd.display_name, "Wrong selector label");
    uint64_t bow = inventory[2]; execute(&cpu, cmd, false); assert(last_target == bow && erased == 1);
    assert(!strcmp(last_notice, "原生弓/Weapon_Bow_Fixture/1"));
    fixture(); no_chinese_name = true;
    execute(&cpu, cmd, false);
    assert(!strcmp(last_notice, "Weapon_Bow_Fixture/Weapon_Bow_Fixture/1"));
    fixture(); cmd.category = INVENTORY_WEAPON; blocked_target = inventory[0];
    uint64_t eligible = inventory[1]; execute(&cpu, cmd, false);
    assert(last_target == eligible && inventory[0] == blocked_target);
    fixture(); cmd.category = INVENTORY_SHIELD;
    strcpy((char *)(uintptr_t)(inventory[3] + 0x60), "Weapon_Shield_Mod-Fixture");
    assert(!items_by_actor("Weapon_Shield_Mod-Fixture"));
    uint64_t mod_shield = inventory[3]; execute(&cpu, cmd, false);
    assert(last_target == mod_shield && erased == 1);
    fixture(); cmd.selector = INVENTORY_ACTOR;
    strcpy(cmd.actor, "Weapon_Shield_Mod-Fixture");
    strcpy((char *)(uintptr_t)(inventory[3] + 0x60), cmd.actor);
    mod_shield = inventory[3]; execute(&cpu, cmd, false);
    assert(last_target == mod_shield && erased == 1);
    fixture(); cmd.selector = INVENTORY_RANDOM; cmd.category = INVENTORY_LSWORD;
    strcpy((char *)(uintptr_t)(inventory[1] + 0x60), "Mod-GreatBlade");
    eligible = inventory[1]; execute(&cpu, cmd, false);
    assert(last_target == eligible && erased == 1 && inventory[0]);
    fixture(); cmd.selector = INVENTORY_ACTOR; strcpy(cmd.actor, "Weapon_Sword_Fixture");
    cmd.display_name[0] = 0;
    protected_item = true; int changed; bool awaiting;
    assert(actor_inventory_execute(&cpu, &cmd, "", (ActorNoticeOptions){0}, &changed, &awaiting));
    assert(!erased);
    fixture(); cmd.remove = false; cmd.count = 3; execute(&cpu, cmd, false);
    assert(notices == 1 && strstr(last_notice, "/2"));
    assert(!strcmp(last_notice, "原生剑/Weapon_Sword_Fixture/2"));
    fixture(); no_chinese_name = true; execute(&cpu, cmd, false);
    assert(!strcmp(last_notice, "Weapon_Sword_Fixture/Weapon_Sword_Fixture/2"));
    fixture(); strcpy(cmd.display_name, "External ASCII {count} %n"); execute(&cpu, cmd, false);
    assert(!strcmp(last_notice, "External ASCII {count} %n/Weapon_Sword_Fixture/2"));
    notice(&cpu, "Weapon_Sword_Fixture", NULL, 1, "Literal %n {unknown}",
        (ActorNoticeOptions){.group=44,.silent=true,.duration_ms=1500});
    assert(!strcmp(last_notice, "Literal %n {unknown}"));
    assert(last_options.silent && last_options.group == 44 && last_options.duration_ms == 1500);
    int before_empty = notices;
    notice(&cpu, "Weapon_Sword_Fixture", NULL, 1, "", (ActorNoticeOptions){.group=44});
    assert(notices == before_empty);
    for (int fps = 30; fps <= 120; fps += 30) {
        fixture(); delta = 1.0f / fps;
        cmd = (ActorInventoryCommand){.remove=true,.selector=INVENTORY_EQUIPPED,.category=INVENTORY_WEAPON,.count=1};
        ST8(inventory[0] + 0x24, 1); execute(&cpu, cmd, true);
        for (int i = 0; i < fps * 9; i++) { frame++; actor_inventory_tick(&cpu); }
        assert(actor_inventory_busy() && !erased);
        paused = true;
        for (int i = 0; i < fps * 20; i++) { frame++; actor_inventory_tick(&cpu); }
        assert(actor_inventory_busy()); paused = false;
        for (int i = 0; i < fps * 2; i++) { frame++; actor_inventory_tick(&cpu); }
        assert(!actor_inventory_busy() && !erased);
        fixture(); ST8(inventory[0] + 0x24, 1); execute(&cpu, cmd, true);
        context_available = false; actor_inventory_tick(&cpu); assert(!actor_inventory_busy());
        fixture(); ST8(inventory[0] + 0x24, 1); execute(&cpu, cmd, true);
        mgr += 0x1000; actor_inventory_tick(&cpu); assert(!actor_inventory_busy()); mgr -= 0x1000;
        fixture(); ST8(inventory[0] + 0x24, 1); execute(&cpu, cmd, true);
        loading = true; actor_inventory_tick(&cpu); assert(!actor_inventory_busy());
        fixture(); ST8(inventory[0] + 0x24, 1); execute(&cpu, cmd, true);
        test_player += 0x1000; actor_inventory_tick(&cpu); assert(!actor_inventory_busy());
    }
    puts("actor inventory: direct duplicate identity, equipped unequip, random Mod equipment, hyphen IDs, native melee categories, protection, world cancellation and 30/60/90/120 FPS timeout passed");
    return 0;
}
