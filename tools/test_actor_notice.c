// Native HUD-call contracts in synthetic guest memory; no game files are needed.
#include <assert.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include "../runtime/hle.h"
#undef RT_ON_RESET
#define RT_ON_RESET(fn) static void fn(void); static ResetFn test_boot_reset = fn; static void fn(void)
static uint64_t fpcr = 0x100, fpsr = 0x20;
static uint64_t test_fpcr(void) { return fpcr; }
static uint64_t test_fpsr(void) { return fpsr; }
static void set_fpcr(uint64_t value) { fpcr = value; }
static void set_fpsr(uint64_t value) { fpsr = value; }
#define rt_get_fpcr test_fpcr
#define rt_get_fpsr test_fpsr
#define rt_set_fpcr set_fpcr
#define rt_set_fpsr set_fpsr
#include "../runtime/actor_notice.c"

uint64_t rt_log_bytes;  // (rt.h's LOG: runtime/dispatch.c)
void rt_log_capped(void) {}

GameSites g_site;
const char *g_game_version = "1.9.0";
static const uint64_t base = GUEST_LO + 0x5000000;
enum { TEST_MEMORY_SIZE = 0x20000, HUD_ID = 0x25 };
static uint64_t now = 1000000000ull, frame = 1;
static const uint64_t manager = GUEST_LO + 0x5001000;
static const uint64_t screens = GUEST_LO + 0x5002000;
static const uint64_t hud = GUEST_LO + 0x5003000;
static const uint64_t component = GUEST_LO + 0x5008000;
static const uint64_t other_component = GUEST_LO + 0x5009000;
static const uint64_t native_tag = GUEST_LO + 0x500a000;
static const uint64_t other_tag = GUEST_LO + 0x500a100;
static const uint64_t output = GUEST_LO + 0x500b000;
static uint64_t allocation_cursor;
static unsigned enqueues, starts, allocations;
static unsigned delivered_actor[256], delivered_count[256];

uint64_t plat_now_ns(void) { return now; }
uint64_t framepace_game_frame(void) { return frame; }
bool framepace_dialogue_ui(void) { return false; }

void *hle_alloc(uint64_t size) {
    assert(size && size < 0x4000 && allocation_cursor + size <= base + 0x1e000);
    uint64_t result = allocation_cursor;
    allocation_cursor = (allocation_cursor + size + 15) & ~15ull;
    allocations++;
    return (void *)(uintptr_t)result;
}

size_t actor_notice_text_with(uint16_t *out, size_t capacity, const char *actor, int count,
                            const ActorSpawnNotice *notice) {
    assert(capacity >= 3 && count > 0 && actor && actor[0]);
    out[0] = (uint16_t)(notice && notice->text[0] ? notice->text[0] : actor[0]);
    out[1] = (uint16_t)count;
    out[2] = 0;
    return 2;
}

size_t actor_notice_strike_text(uint16_t *out, size_t capacity, const char *text, int matched, int hit, int killed) {
    (void)matched; (void)hit;
    return actor_notice_text_with(out, capacity, text, killed, NULL);
}

size_t actor_notice_group_title(uint16_t *out, size_t capacity) {
    assert(capacity >= 2);
    out[0] = 'G'; out[1] = 0;
    return 1;
}

size_t actor_notice_message_text(uint16_t *out, size_t capacity, const char *text) {
    return actor_notice_text_with(out, capacity, text, 1, NULL);
}

static void rejects_text(uint64_t target) {
    ST64(output, 0x12345678);
    ST32(output + 8, 0x87654321);
    assert(!rt_actor_notice_hud_text(target, output));
    assert(LD64(output) == 0x12345678 && LD32(output + 8) == 0x87654321);
}

static void check_text(unsigned actor, unsigned count) {
    assert(rt_actor_notice_hud_text(component, output));
    uint64_t text = LD64(output);
    assert(text && LD32(output + 8) == 3);
    assert(LD16(text) == actor && LD16(text + 2) == count && !LD16(text + 4));
}

void guest_call(Cpu *c, uint64_t fn) {
    assert(c->x[0] == component && !(c->sp & 15));
    // Restore FP state between the enqueue and start calls as well as on return.
    assert(fpcr == 0x100 && fpsr == 0x20);
    if (fn == g_site.notice_hud_enqueue) {
        assert(c->x[1] == 0); // Native Information type 0.
        assert(!LD32(component + 0x104) && !LD32(component + 0x200));
        uint64_t string = c->x[2];
        assert(LD64(string) == LD64(g_site.replace_safe_string_vtable_slot) + 0x10);
        const char *tag = (const char *)(uintptr_t)LD64(string + 8);
        assert(tag && tag[0] && strlen(tag) < 128);
        // Native dequeue copies the parameter into this component-owned string.
        strcpy((char *)(uintptr_t)native_tag, tag);
        ST64(component + 0x150, LD64(string));
        ST64(component + 0x158, native_tag);
        ST32(component + 0x200, 1);
        enqueues++;
    } else if (fn == g_site.replace_toast_start) {
        assert(c->x[1] == !g_notice_memory->line.options.silent && enqueues == starts + 1 && LD32(component + 0x200) == 1);
        ST32(component + 0x200, 0);
        ST32(component + 0x104, c->x[1] ? 1 : 3);
        assert(rt_actor_notice_hud_text(component, output));
        uint64_t text = LD64(output);
        assert(text && LD32(output + 8) == 3 && !LD16(text + 4));
        assert(starts < sizeof delivered_actor / sizeof *delivered_actor);
        delivered_actor[starts] = LD16(text);
        delivered_count[starts] = LD16(text + 2);
        starts++;
    } else assert(!"unexpected native HUD call");
    memset(c, 0x5a, sizeof *c);
    c->x[0] = 1;
    fpcr = fpsr = UINT64_MAX;
}

static void tick(Cpu *c, unsigned fps) {
    now += 1000000000ull / fps;
    frame++;
    Cpu keep = *c;
    actor_notice_tick(c);
    assert(!memcmp(c, &keep, sizeof *c) && fpcr == 0x100 && fpsr == 0x20);
}

static void spawn(Cpu *c, const char *actor, int count) {
    Cpu keep = *c;
    actor_notice_spawned(c, actor, count);
    assert(!memcmp(c, &keep, sizeof *c) && fpcr == 0x100 && fpsr == 0x20);
}

static void native_finished(void) {
    ST32(component + 0x104, 0);
    ST32(component + 0x200, 0);
    strcpy((char *)(uintptr_t)native_tag, "NativeGameplayMessage");
}

static void setup(void) {
    test_boot_reset();
    memset((void *)(uintptr_t)base, 0, TEST_MEMORY_SIZE);
    g_site = (GameSites){.screen_mgr = base,
        .notice_hud_enqueue = base + 0x100, .replace_toast_start = base + 0x200,
        .replace_toast_vtable = base + 0x300, .replace_safe_string_vtable_slot = base + 8};
    ST64(base, manager);
    ST64(base + 8, base + 0x1800);
    ST32(manager + 0x28, 100);
    ST64(manager + 0x30, screens);
    ST64(screens + HUD_ID * 8, hud);
    ST64(hud + 0x3660, component);
    ST64(component, g_site.replace_toast_vtable);
    ST64(component + 0x158, native_tag);
    ST64(other_component, g_site.replace_toast_vtable);
    ST64(other_component + 0x158, other_tag);
    allocation_cursor = base + 0x10000;
    enqueues = starts = allocations = 0;
    memset(delivered_actor, 0, sizeof delivered_actor);
    memset(delivered_count, 0, sizeof delivered_count);
    fpcr = 0x100; fpsr = 0x20;
    g_game_version = "1.9.0";
}

static void test_banner_style(Cpu *cpu, bool silent, int milliseconds) {
    setup();
    actor_notice_message("Weather", (ActorNoticeOptions){.silent=silent, .duration_ms=milliseconds});
    tick(cpu, 60);
    assert(starts == 1 && LD32(component + 0x104) == (silent ? 3 : 1));
    ST32(component + 0x104, 7);  // end of In, native hold timer starts
    const float original = 90.0f;
    float target;
    memcpy((void *)(uintptr_t)(component + 0x13c), &original, sizeof original);
    for (int i = 0; i < 2; i++) {
        int flags = actor_notice_update_begin(component);
        memcpy(&target, (void *)(uintptr_t)(component + 0x13c), sizeof target);
        assert(target == (milliseconds ? milliseconds * 30.0f / 1000 : original));
        if (i) ST32(component + 0x104, 2); // native hold ended, close pending
        actor_notice_update_end(component, flags);
        memcpy(&target, (void *)(uintptr_t)(component + 0x13c), sizeof target);
        assert(target == original);
    }
    assert(LD32(component + 0x104) == (silent ? 4 : 2));
    strcpy((char *)(uintptr_t)native_tag, "OrdinaryGameplayMessage");
    assert(!actor_notice_update_begin(component));
    assert(!actor_notice_update_begin(other_component));
}

static void test_deck_folding(Cpu *cpu) {
    setup();
    ActorSpawnNotice notice = {.options = {.group = 31}};
    actor_notice_spawned_with(cpu, "Alpha", 2, &notice);
    for (int i = 0; i < 10; i++) tick(cpu, 30);
    assert(!starts);
    actor_notice_spawned_with(cpu, "Alpha", 3, &notice);
    for (int i = 0; i < 12; i++) tick(cpu, 30);
    assert(!starts && g_notice_count == 1);
    for (int i = 0; i < 7; i++) tick(cpu, 30);
    assert(starts == 1 && delivered_count[0] == 5);

    strcpy(notice.text, "Custom");
    actor_notice_spawned_with(cpu, "Alpha", 1, &notice);
    actor_notice_spawned_with(cpu, "Alpha", 2, &notice);
    PendingNotice *pending = &g_notice_queue[g_notice_head];
    NoticeText display = display_line(pending);
    assert(display.text[2] == ' ' && display.text[3] == 0xd7 && display.text[4] == '3');
    actor_notice_message("Weather", notice.options);
    assert(g_notice_count == 1 && pending->mixed && pending->events == 3);
    display = display_line(pending);
    assert(display.text[0] == 'G' && display.text[2] == 0xd7 && display.text[3] == '3');
    notice.options.group++;
    actor_notice_message("Weather", notice.options);
    notice.options.group--;
    actor_notice_message("Weather", notice.options);
    now += FOLD_GAP_NS;
    actor_notice_message("Weather", notice.options);
    assert(g_notice_count == 4); // A second deck and a quiet interval each end a burst.
    notice.options.silent = true;
    actor_notice_message("Weather", notice.options);
    assert(g_notice_count == 5);
    actor_notice_clear();
    for (int i = 0; i < 12; i++) {
        actor_notice_message("Weather", notice.options);
        now += FOLD_MAX_NS / 10;
    }
    assert(g_notice_count == 2); // Continuous generation still produces visible summaries.
    actor_notice_clear();
}

int main(void) {
#ifdef _WIN32
    assert(VirtualAlloc((void *)(uintptr_t)base, TEST_MEMORY_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) ==
           (void *)(uintptr_t)base);
#else
    assert(mmap((void *)(uintptr_t)base, TEST_MEMORY_SIZE, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)(uintptr_t)base);
#endif
    Cpu cpu;
    memset(&cpu, 0xa5, sizeof cpu);
    cpu.sp = base + 0x1f000;
    test_banner_style(&cpu, false, 0);
    test_banner_style(&cpu, false, 750);
    test_banner_style(&cpu, true, 250);
    test_banner_style(&cpu, true, 10000);
    test_deck_folding(&cpu);
    unsigned rates[] = {30, 60, 90, 120};
    for (unsigned r = 0; r < sizeof rates / sizeof *rates; r++) {
        setup();
        unsigned fps = rates[r];
        rejects_text(component);
        spawn(&cpu, "Alpha", 3);
        spawn(&cpu, "Beta", 7);
        tick(&cpu, fps);
        assert(enqueues == 1 && starts == 1);
        assert(delivered_actor[0] == 'A' && delivered_count[0] == 3);
        check_text('A', 3);
        // Sharing a tag/vtable never authorizes another UI component.
        strcpy((char *)(uintptr_t)other_tag, (char *)(uintptr_t)native_tag);
        rejects_text(other_component);
        ST64(hud + 0x3660, other_component);
        rejects_text(component);
        rejects_text(other_component);
        ST64(hud + 0x3660, component);
        char saved_tag[128];
        strcpy(saved_tag, (char *)(uintptr_t)native_tag);
        strcpy((char *)(uintptr_t)native_tag, "NativeGameplayMessage");
        rejects_text(component);
        strcpy((char *)(uintptr_t)native_tag, saved_tag);
        check_text('A', 3);
        // Native timing owns the active toast, at every presentation rate.
        for (unsigned i = 0; i < fps * 5; i++) tick(&cpu, fps);
        assert(enqueues == 1 && starts == 1);
        native_finished();
        tick(&cpu, fps);
        assert(enqueues == 2 && starts == 2);
        assert(delivered_actor[1] == 'B' && delivered_count[1] == 7);
        check_text('B', 7);
        native_finished();
        for (unsigned i = 0; i < 3; i++) tick(&cpu, fps);
        assert(enqueues == 2 && starts == 2);
        rejects_text(component);
    }

    setup();
    ST32(component + 0x104, 2);
    strcpy((char *)(uintptr_t)native_tag, "ExistingNativeNotice");
    spawn(&cpu, "Alpha", 3);
    tick(&cpu, 60);
    assert(!enqueues && !starts && LD32(component + 0x104) == 2);
    rejects_text(component);
    ST32(component + 0x104, 0);
    ST32(component + 0x200, 1);
    tick(&cpu, 60);
    assert(!enqueues && !starts && LD32(component + 0x200) == 1);
    native_finished();
    tick(&cpu, 60);
    assert(enqueues == 1 && starts == 1);
    check_text('A', 3);

    // Missing/replaced HUD components defer our request without touching UI.
    setup();
    spawn(&cpu, "Alpha", 3);
    ST64(hud + 0x3660, 0);
    tick(&cpu, 60);
    assert(!enqueues && !starts);
    ST64(hud + 0x3660, component);
    ST64(component, 0);
    tick(&cpu, 60);
    assert(!enqueues && !starts);
    ST64(component, g_site.replace_toast_vtable);
    tick(&cpu, 60);
    assert(enqueues == 1 && starts == 1);

    setup();
    ST32(component + 0x104, 2);
    spawn(&cpu, "Alpha", 3);
    actor_notice_clear();
    native_finished();
    tick(&cpu, 60);
    assert(!enqueues && !starts);
    rejects_text(component);
    spawn(&cpu, "Alpha", 3);
    spawn(&cpu, "Beta", 7);
    tick(&cpu, 60);
    assert(starts == 1);
    actor_notice_clear();
    native_finished();
    tick(&cpu, 60);
    assert(starts == 1);

    setup();
    spawn(&cpu, "Alpha", 3);
    spawn(&cpu, "Beta", 7);
    tick(&cpu, 60);
    assert(starts == 1);
    test_boot_reset();
    rejects_text(component); // A previous boot's matching tag cannot replace text.
    native_finished();
    tick(&cpu, 60);
    assert(starts == 1);
    spawn(&cpu, "Gamma", 9);
    tick(&cpu, 60);
    assert(starts == 2 && delivered_actor[1] == 'G' && delivered_count[1] == 9);

    setup();
    for (unsigned i = 0; i < 30; i++) spawn(&cpu, "Queue", (int)(i % 32) + 1);
    for (unsigned i = 0; i < 20; i++) {
        tick(&cpu, 60);
        native_finished();
    }
    for (unsigned i = 30; i < 120; i++) spawn(&cpu, "Queue", (int)(i % 32) + 1);
    assert(g_notice_count == 100 && g_notice_capacity >= 100);
    for (unsigned i = 20; i < 120; i++) {
        tick(&cpu, 60);
        native_finished();
    }
    assert(starts == 120 && !g_notice_count);
    for (unsigned i = 0; i < 120; i++)
        assert(delivered_actor[i] == 'Q' && delivered_count[i] == i % 32 + 1);
    actor_notice_clear();
    assert(!g_notice_queue && !g_notice_capacity);

    setup();
    ActorSpawnNotice custom = {.text = "Custom {count}", .display_name = "External"};
    actor_notice_spawned_with(&cpu, "Alpha", 2, &custom);
    custom.text[0] = 'X';
    custom.muted = true;
    actor_notice_spawned_with(&cpu, "Beta", 7, &custom);
    tick(&cpu, 60);
    assert(starts == 1 && delivered_actor[0] == 'C' && delivered_count[0] == 2);
    native_finished();
    tick(&cpu, 60);
    assert(starts == 1); // Muted cards never enter the native banner queue.

    setup();
    char message[] = "Weather %n {count}";
    actor_notice_message(message, (ActorNoticeOptions){0});
    message[0] = 'X';
    tick(&cpu, 60);
    assert(starts == 1 && delivered_actor[0] == 'W' && delivered_count[0] == 1);

    setup();
    g_game_version = "unknown";
    actor_notice_message("Weather", (ActorNoticeOptions){0});
    spawn(&cpu, "Alpha", 3);
    tick(&cpu, 60);
    assert(!enqueues && !starts);
    rejects_text(component);
    puts("ok: actor notice top HUD ABI, ownership, native busy state, FIFO, raw messages, CPU/FP, clear/reset and 30/60/90/120 FPS");
    return 0;
}
