#include "actor_event.h"
#include "framepace.h"
#include "game_sites.h"
#include "hle.h"
#include <string.h>

static bool event_pending;
RT_ON_RESET(actor_event_reset) { event_pending = false; }

static bool event_range(uint64_t address, size_t size) {
    return address >= GUEST_LO && address < GUEST_HI && size <= GUEST_HI - address;
}

bool actor_event_available(void) {
    return !strcmp(g_game_version, "1.9.0") && g_site.event_mgr && g_site.player_info &&
        g_site.event_info_init && g_site.event_info_destroy && g_site.event_request;
}

bool actor_event_busy(void) {
    if (!event_pending) return false;
    uint64_t manager = actor_event_available() ? LD64(g_site.event_mgr) : 0;
    if (!event_range(manager, 0x1d2c0)) { event_pending = false; return false; }
    // Native request pool: manager + 0xd0, count at pool + 0x10.
    // Keep the FIFO behind an accepted request until it becomes active or
    // the native manager removes the request (including a rejected resource).
    bool active = LD64(manager + 0x1d2b8) != 0;
    if (active || !LD32(manager + 0xe0)) event_pending = false;
    return active || event_pending;
}

static bool event_name(const char *name, size_t limit) {
    if (!name || !*name) return false;
    for (size_t i = 0; ; i++) {
        unsigned c = (unsigned char)name[i];
        if (!c) return i <= limit;
        if (i == limit || !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    }
}

const char *actor_event_validate(const char *flow, const char *entry) {
    if (!event_name(flow, 63) || !strcmp(flow, ".") || !strcmp(flow, ".."))
        return "event flow must be 1..63 ASCII letters, digits, underscores, hyphens or dots";
    if (!event_name(entry, 127))
        return "event entry must be 1..127 ASCII letters, digits, underscores, hyphens or dots";
    return NULL;
}

static uint64_t event_call(Cpu *cpu, uint64_t function, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    Cpu call = *cpu;
    call.x[0] = a; call.x[1] = b; call.x[2] = c; call.x[3] = d;
    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    guest_call(&call, function);
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
    return call.x[0];
}

const char *actor_event_start(Cpu *source, const char *flow, const char *entry) {
    const char *error = actor_event_validate(flow, entry);
    if (error) return error;
    if (!actor_event_available()) return "native EventFlow requests are unavailable for this game library";
    if (!source || (source->sp & 15) || source->sp < GUEST_LO + 0x400 ||
        !event_range(source->sp - 0x400, 0x400)) return "game thread scratch stack is unavailable";
    if (framepace_title_ui() || framepace_loading_ui() || framepace_paused() || framepace_in_event() || actor_event_busy())
        return "no playable world is ready for an event";
    uint64_t manager = LD64(g_site.event_mgr), info = LD64(g_site.player_info);
    if (!event_range(manager, 0x1d2c0) || !event_range(info, 0x68)) return "event manager is unavailable";
    uint64_t player = LD64(info + 0x60);
    if (!event_range(player, 0x80) || LD8(player + 0x64) != 1 || LD64(manager + 0x1d2b8))
        return "no idle live Link is ready for an event";

    Cpu cpu = *source;
    cpu.sp -= 0x400;
    uint64_t object = cpu.sp + 0x80, flow_text = cpu.sp + 0x200;
    uint64_t entry_text = cpu.sp + 0x240, priority_text = cpu.sp + 0x2c0;
    memset((void *)(uintptr_t)object, 0, 0x158);
    strcpy((char *)(uintptr_t)flow_text, flow);
    strcpy((char *)(uintptr_t)entry_text, entry);
    *(char *)(uintptr_t)priority_text = 0;
    // Native 1.9.0 callers 0607504 and 1425c5c construct this owned info,
    // submit through the manager, then immediately destroy it. The request
    // wrapper performs the native copy and actor-lifetime check.
    event_call(&cpu, g_site.event_info_init, object, flow_text, entry_text, priority_text);
    bool accepted = event_call(&cpu, g_site.event_request, manager, object, player, 0) & 1;
    event_call(&cpu, g_site.event_info_destroy, object, 0, 0, 0);
    event_pending = accepted;
    return accepted ? NULL : "native event manager rejected this request";
}
