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
#include "platform.h"

#define NOTICE_INITIAL_CAP 32
#define NOTICE_TEXT_CAP 512
#define MAIN_SCREEN 0x25

typedef struct {
    uint16_t text[NOTICE_TEXT_CAP];
    size_t length;
    ActorNoticeOptions options;
} NoticeText;

// Wait briefly for the next card in a burst. A sustained stream still produces
// a summary every two seconds when the native HUD has a free slot.
#define FOLD_GAP_NS 600000000ull
#define FOLD_MAX_NS 2000000000ull
typedef struct {
    NoticeText line;
    uint64_t first_ns, last_ns;
    unsigned events;
    int actors;
    bool mixed;
    char actor[64];
    ActorSpawnNotice spawn;
} PendingNotice;
static PendingNotice *g_notice_queue;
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
static _Thread_local uint32_t saved_timer_limit;
static uint64_t g_holding_seq;
static uint64_t g_holding_start_ns;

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
    g_holding_seq = 0;
    g_holding_start_ns = 0;
}

static void enqueue_notice(NoticeText line, const char *actor, int count, const ActorSpawnNotice *spawn) {
    if (!line.length) return;
    uint64_t now = line.options.group ? plat_now_ns() : 0;
    if (line.options.group && g_notice_count) {
        PendingNotice *tail = &g_notice_queue[(g_notice_head + g_notice_count - 1) % g_notice_capacity];
        if (tail->line.options.group == line.options.group && tail->line.options.silent == line.options.silent &&
            tail->line.options.duration_ms == line.options.duration_ms &&
            now - tail->last_ns < FOLD_GAP_NS && now - tail->first_ns < FOLD_MAX_NS) {
            tail->last_ns = now;
            tail->events++;
            tail->actors += count;
            if (actor || tail->actor[0]) {
                if (!actor || !spawn || strcmp(actor, tail->actor) || strcmp(spawn->text, tail->spawn.text) ||
                    strcmp(spawn->display_name, tail->spawn.display_name)) tail->mixed = true;
            } else if (tail->line.length != line.length ||
                       memcmp(tail->line.text, line.text, line.length * sizeof *line.text)) tail->mixed = true;
            return;
        }
    }
    // A deck can create actors faster than the native HUD finishes banners.
    // Its backlog must not discard later cards or stall actor creation.
    if (g_notice_count == g_notice_capacity) {
        size_t capacity = g_notice_capacity ? g_notice_capacity * 2 : NOTICE_INITIAL_CAP;
        PendingNotice *queue = capacity <= SIZE_MAX / sizeof *queue ? malloc(capacity * sizeof *queue) : NULL;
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
    PendingNotice *tail = &g_notice_queue[(g_notice_head + g_notice_count++) % g_notice_capacity];
    *tail = (PendingNotice){.line = line, .first_ns = now, .last_ns = now, .events = 1, .actors = count};
    if (actor && line.options.group) {
        snprintf(tail->actor, sizeof tail->actor, "%s", actor);
        if (spawn) tail->spawn = *spawn;
    }
}

void actor_notice_strike(const char *message, int matched, int hit, int killed, ActorNoticeOptions options) {
    if (!notice_available()) return;
    NoticeText line = {.options = options};
    line.length = actor_notice_strike_text(line.text, NOTICE_TEXT_CAP, message, matched, hit, killed);
    enqueue_notice(line, NULL, 0, NULL);
}

void actor_notice_message(const char *message, ActorNoticeOptions options) {
    if (!notice_available()) return;
    NoticeText line = {.options = options};
    line.length = actor_notice_message_text(line.text, NOTICE_TEXT_CAP, message);
    enqueue_notice(line, NULL, 0, NULL);
}

void actor_notice_spawned(Cpu *c, const char *actor, int count) {
    actor_notice_spawned_with(c, actor, count, NULL);
}

void actor_notice_spawned_with(Cpu *c, const char *actor, int count, const ActorSpawnNotice *notice) {
    (void)c;
    if ((notice && notice->muted) || !notice_available() || count < 1) return;
    NoticeText line = {0};
    if (notice) line.options = notice->options;
    line.length = actor_notice_text_with(line.text, NOTICE_TEXT_CAP, actor, count, notice);
    enqueue_notice(line, actor, count, notice);
}

static NoticeText display_line(const PendingNotice *pending) {
    NoticeText line = pending->line;
    if (pending->events < 2) return line;
    unsigned n = pending->events;
    if (pending->mixed) {
        line.length = actor_notice_group_title(line.text, NOTICE_TEXT_CAP);
    } else if (pending->actor[0]) {
        n = (unsigned)pending->actors;
        line.length = actor_notice_text_with(line.text, NOTICE_TEXT_CAP, pending->actor, pending->actors, &pending->spawn);
        if (!pending->spawn.text[0] || strstr(pending->spawn.text, "{count}")) return line;
    }
    // Reserve the multiplier even for long custom text, keeping UTF-16 pairs intact.
    char digits[16];
    size_t len = (size_t)snprintf(digits, sizeof digits, "%u", n);
    size_t room = NOTICE_TEXT_CAP - len - 3;
    if (line.length > room) {
        line.length = room - 1;
        if (line.length && line.text[line.length - 1] >= 0xd800 && line.text[line.length - 1] <= 0xdbff) line.length--;
        line.text[line.length++] = 0x2026;
    }
    line.text[line.length++] = ' ';
    line.text[line.length++] = 0x00d7;
    for (size_t i = 0; i < len; i++) line.text[line.length++] = (uint16_t)digits[i];
    line.text[line.length] = 0;
    return line;
}

static bool owns_banner(uint64_t component) {
    if (!component || component != atomic_load(&g_notice_component) || component != notice_hud_component()) return false;
    uint64_t tag = LD64(component + 0x158);
    return notice_range(tag, sizeof g_notice_memory->tag) &&
           !strncmp((const char *)(uintptr_t)tag, g_notice_memory->tag, sizeof g_notice_memory->tag);
}

// Called at the Information component's native message lookup.
int rt_actor_notice_hud_text(uint64_t component, uint64_t out) {
    if (!notice_range(out, 12) || !owns_banner(component)) return 0;
    ST64(out, (uintptr_t)g_notice_memory->line.text);
    ST32(out + 8, (uint32_t)g_notice_memory->line.length + 1);
    LOG("[actor-notice] native top HUD text (%zu UTF-16 units)\n", g_notice_memory->line.length);
    return 1;
}

enum { BANNER_OWNED = 1, BANNER_SILENT = 2, BANNER_TIMER = 4 };

int actor_notice_update_begin(uint64_t component) {
    if (!owns_banner(component)) return 0;
    const ActorNoticeOptions *options = &g_notice_memory->line.options;
    int flags = BANNER_OWNED | (options->silent ? BANNER_SILENT : 0);
    if (LD32(component + 0x104) != 7) return flags;
    // The 1.9.0 Information update advances a native UI timer (+0x130).
    // Its limit is stored in nominal 30 Hz units; the game applies its own
    // delta. Override only for this call so a following native toast keeps its timer.
    if (g_holding_seq != g_notice_seq) {
        g_holding_seq = g_notice_seq;
        g_holding_start_ns = plat_now_ns();
    }
    if (options->duration_ms) {
        float limit = options->duration_ms * (30.0f / 1000.0f);
        uint32_t bits;
        memcpy(&bits, &limit, sizeof bits);
        if (LD32(component + 0x13c) != bits) {
            saved_timer_limit = LD32(component + 0x13c);
            ST32(component + 0x13c, bits);
            flags |= BANNER_TIMER;
        }
    }
    return flags;
}

void actor_notice_update_end(uint64_t component, int flags) {
    if (flags & BANNER_TIMER) ST32(component + 0x13c, saved_timer_limit);
    if (!(flags & BANNER_OWNED) || LD32(component + 0x104) != 2) return;
    // Native close clears our tag and requests the animated exit (state 2).
    // State 4 selects the same layout's instant exit, which skips its _close
    // sound callback, just as start(false) skips _open. Leave all other UI alone.
    if (flags & BANNER_SILENT) ST32(component + 0x104, 4);
    LOG("[actor-notice] banner finished seq=%llu silent=%d hold_ms=%llu state=%u\n",
        (unsigned long long)g_notice_seq, !!(flags & BANNER_SILENT),
        (unsigned long long)(g_holding_seq == g_notice_seq ? (plat_now_ns() - g_holding_start_ns) / 1000000 : 0),
        LD32(component + 0x104));
}

void actor_notice_tick(Cpu *c) {
    if (!g_notice_count) return;
    const PendingNotice *pending = &g_notice_queue[g_notice_head];
    if (g_notice_count == 1 && pending->line.options.group) {
        uint64_t now = plat_now_ns();
        if (now - pending->last_ns < FOLD_GAP_NS && now - pending->first_ns < FOLD_MAX_NS) return;
    }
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
    g_notice_memory->line = display_line(pending);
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
        call.x[1] = !g_notice_memory->line.options.silent;
        guest_call(&call, g_site.replace_toast_start);
        rt_set_fpcr(fpcr);
        rt_set_fpsr(fpsr);
        LOG("[actor-notice] banner start seq=%llu silent=%d duration_ms=%u state=%u\n",
            (unsigned long long)g_notice_seq, g_notice_memory->line.options.silent,
            (unsigned)g_notice_memory->line.options.duration_ms, LD32(component + 0x104));
        if (pending->line.options.group)
            LOG("[actor-notice] group=%llu events=%u actors=%d duration_ms=%d sound=%d\n",
                (unsigned long long)pending->line.options.group, pending->events, pending->actors,
                pending->line.options.duration_ms, !pending->line.options.silent);
        g_notice_head = (g_notice_head + 1) % g_notice_capacity;
        g_notice_count--;
    }
}
