// ActorMgr uses the Information banner in the game's MainScreen HUD.
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "actor_notice.h"
#include "actor_notice_text.h"
#include "game_sites.h"
#include "hle.h"

#define NOTICE_INITIAL_CAP 32
#define NOTICE_TEXT_CAP 512
#define MAIN_SCREEN 0x25

typedef struct {
    uint16_t text[NOTICE_TEXT_CAP];
    size_t length;
} NoticeText;

static NoticeText *g_notice_queue;
static size_t g_notice_head, g_notice_count, g_notice_capacity;

// The native queue copies the narrow argument into its record. The HUD later
// copies it into the current banner at +0x158 before looking up its message.
typedef struct {
    uint64_t argument[2];
    char tag[48];
    NoticeText line;
} NoticeMemory;

static NoticeMemory *g_notice_memory;
static uint64_t g_notice_seq;
static _Atomic uint64_t g_notice_component;

static bool notice_range(uint64_t address, size_t size) {
    return address >= GUEST_LO && address < GUEST_HI && size <= GUEST_HI - address;
}

static bool notice_available(void) {
    return g_game_version && !strcmp(g_game_version, "1.9.0") && g_site.notice_hud_enqueue &&
           g_site.replace_toast_start && g_site.replace_toast_vtable && g_site.replace_safe_string_vtable_slot;
}

static uint64_t notice_hud_component(void) {
    if (!notice_range(g_site.screen_mgr, 8)) return 0;
    uint64_t mgr = LD64(g_site.screen_mgr);
    if (!notice_range(mgr, 0x38) || LD32(mgr + 0x28) <= MAIN_SCREEN) return 0;
    uint64_t screens = LD64(mgr + 0x30);
    if (!notice_range(screens, (MAIN_SCREEN + 1) * 8)) return 0;
    uint64_t hud = LD64(screens + MAIN_SCREEN * 8);
    if (!notice_range(hud, 0x3668)) return 0;
    uint64_t component = LD64(hud + 0x3660);
    return notice_range(component, 0x390) && LD64(component) == g_site.replace_toast_vtable ? component : 0;
}

void actor_notice_clear(void) {
    free(g_notice_queue);
    g_notice_queue = NULL;
    g_notice_capacity = 0;
    g_notice_head = g_notice_count = 0;
    atomic_store(&g_notice_component, 0);
}

RT_ON_RESET(actor_notice_reset) {
    actor_notice_clear();
    g_notice_memory = NULL;
    g_notice_seq = 0;
}

static void enqueue_notice(NoticeText line) {
    if (!line.length) return;
    // A deck can create actors faster than the native HUD finishes banners.
    // Its backlog must not discard later cards or stall actor creation.
    if (g_notice_count == g_notice_capacity) {
        size_t capacity = g_notice_capacity ? g_notice_capacity * 2 : NOTICE_INITIAL_CAP;
        NoticeText *queue = capacity <= SIZE_MAX / sizeof *queue ? malloc(capacity * sizeof *queue) : NULL;
        if (!queue) {
            LOG("[actor-notice] cannot allocate native HUD message backlog\n");
            return;
        }
        for (size_t i = 0; i < g_notice_count; i++)
            queue[i] = g_notice_queue[(g_notice_head + i) % g_notice_capacity];
        free(g_notice_queue);
        g_notice_queue = queue;
        g_notice_capacity = capacity;
        g_notice_head = 0;
    }
    g_notice_queue[(g_notice_head + g_notice_count++) % g_notice_capacity] = line;
}

void actor_notice_strike(const char *message, int matched, int hit, int killed) {
    if (!notice_available()) return;
    NoticeText line;
    line.length = actor_notice_strike_text(line.text, NOTICE_TEXT_CAP, message, matched, hit, killed);
    enqueue_notice(line);
}

void actor_notice_message(const char *message) {
    if (!notice_available()) return;
    NoticeText line;
    line.length = actor_notice_message_text(line.text, NOTICE_TEXT_CAP, message);
    enqueue_notice(line);
}

void actor_notice_spawned(Cpu *c, const char *actor, int count) {
    actor_notice_spawned_with(c, actor, count, NULL);
}

void actor_notice_spawned_with(Cpu *c, const char *actor, int count, const ActorSpawnNotice *notice) {
    (void)c;
    if ((notice && notice->muted) || !notice_available() || count < 1) return;
    NoticeText line;
    line.length = actor_notice_text_with(line.text, NOTICE_TEXT_CAP, actor, count, notice);
    enqueue_notice(line);
}

// Called at the Information component's native message lookup. The ordinary
// setter, text pane and In/Out animations still run for a custom banner.
int rt_actor_notice_hud_text(uint64_t component, uint64_t out) {
    if (!component || component != atomic_load(&g_notice_component) ||
        !notice_range(out, 12) || component != notice_hud_component()) return 0;
    uint64_t tag = LD64(component + 0x158);
    if (!notice_range(tag, sizeof g_notice_memory->tag) ||
        strcmp((const char *)(uintptr_t)tag, g_notice_memory->tag)) return 0;
    ST64(out, (uintptr_t)g_notice_memory->line.text);
    ST32(out + 8, (uint32_t)g_notice_memory->line.length + 1);
    LOG("[actor-notice] native top HUD text (%zu UTF-16 units)\n", g_notice_memory->line.length);
    return 1;
}

void actor_notice_tick(Cpu *c) {
    if (!g_notice_count) return;
    uint64_t component = notice_hud_component();
    // Let the game finish any current banner and its backlog before posting.
    if (!component || LD32(component + 0x104) || LD32(component + 0x200)) return;

    if (!g_notice_memory) {
        g_notice_memory = hle_alloc(sizeof *g_notice_memory);
        g_notice_memory->argument[0] = LD64(g_site.replace_safe_string_vtable_slot) + 0x10;
        g_notice_memory->argument[1] = (uintptr_t)g_notice_memory->tag;
    }
    atomic_store(&g_notice_component, 0);
    snprintf(g_notice_memory->tag, sizeof g_notice_memory->tag, "ActorMgr#%llu", (unsigned long long)++g_notice_seq);
    g_notice_memory->line = g_notice_queue[g_notice_head];
    atomic_store(&g_notice_component, component);

    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    Cpu call = *c;
    call.x[0] = component;
    call.x[1] = 0; // ordinary single-line Information entry
    call.x[2] = (uintptr_t)g_notice_memory->argument;
    guest_call(&call, g_site.notice_hud_enqueue);
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
    bool queued = LD32(component + 0x200) != 0;
    if (queued) {
        call = *c;
        call.x[0] = component;
        call.x[1] = 1;
        guest_call(&call, g_site.replace_toast_start);
        rt_set_fpcr(fpcr);
        rt_set_fpsr(fpsr);
        g_notice_head = (g_notice_head + 1) % g_notice_capacity;
        g_notice_count--;
    }
}
