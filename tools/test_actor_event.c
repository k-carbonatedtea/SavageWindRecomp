// Synthetic guest memory and native ABI stubs; no game files or generated code.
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
static uint64_t host_fpcr = 0x12340000, host_fpsr = 0x21;
static uint64_t test_get_fpcr(void) { return host_fpcr; }
static uint64_t test_get_fpsr(void) { return host_fpsr; }
static void test_set_fpcr(uint64_t value) { host_fpcr = value; }
static void test_set_fpsr(uint64_t value) { host_fpsr = value; }
#define rt_get_fpcr test_get_fpcr
#define rt_get_fpsr test_get_fpsr
#define rt_set_fpcr test_set_fpcr
#define rt_set_fpsr test_set_fpsr
#include "../runtime/actor_event.c"

GameSites g_site;
const char *g_game_version = "1.9.0";
static const uint64_t memory = GUEST_LO + 0x5000000;
static uint64_t manager, player, object, expected_sp;
static int calls;
static bool title, loading, paused, event, refused;
bool framepace_title_ui(void) { return title; }
bool framepace_loading_ui(void) { return loading; }
bool framepace_paused(void) { return paused; }
bool framepace_in_event(void) { return event; }

void guest_call(Cpu *cpu, uint64_t function) {
    assert(cpu->sp == expected_sp && !(cpu->sp & 15));
    assert(host_fpcr == 0x12340000 && host_fpsr == 0x21);
    if (calls % 3 == 0) {
        assert(function == g_site.event_info_init);
        object = cpu->x[0];
        assert(object == expected_sp + 0x80);
        assert(!strcmp((char *)(uintptr_t)cpu->x[1], "Synthetic_Event"));
        assert(!strcmp((char *)(uintptr_t)cpu->x[2], "Synthetic_Entry"));
        assert(!*(char *)(uintptr_t)cpu->x[3]);
        ST64(object + 0x148, 0x1234);
    } else if (calls % 3 == 1) {
        assert(function == g_site.event_request && cpu->x[0] == manager && cpu->x[1] == object);
        assert(cpu->x[2] == player && !cpu->x[3] && LD64(object + 0x148) == 0x1234);
        ST32(manager + 0xe0, refused ? 0 : 1);
    } else {
        assert(function == g_site.event_info_destroy && cpu->x[0] == object);
        ST64(object + 0x148, 0);
    }
    bool request = calls++ % 3 == 1;
    memset(cpu, 0x6a, sizeof *cpu);
    cpu->x[0] = request && !refused;
    host_fpcr = host_fpsr = 0;
}

int main(void) {
#ifdef _WIN32
    void *mapped = VirtualAlloc((void *)(uintptr_t)memory, 0x40000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *mapped = mmap((void *)(uintptr_t)memory, 0x40000, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
#endif
    assert(mapped == (void *)(uintptr_t)memory);
    manager = memory + 0x1000;
    player = memory + 0x21000;
    g_site.event_mgr = memory;
    g_site.player_info = memory + 8;
    g_site.event_info_init = memory + 0x100;
    g_site.event_info_destroy = memory + 0x104;
    g_site.event_request = memory + 0x108;
    ST64(g_site.event_mgr, manager);
    ST64(g_site.player_info, memory + 0x20000);
    ST64(memory + 0x20000 + 0x60, player);
    ST8(player + 0x64, 1);
    Cpu cpu;
    memset(&cpu, 0x53, sizeof cpu);
    cpu.sp = memory + 0x30000;
    expected_sp = cpu.sp - 0x400;
    Cpu original = cpu;
    assert(actor_event_available());
    assert(!actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    assert(calls == 3 && !LD64(object + 0x148));
    assert(!memcmp(&cpu, &original, sizeof cpu) && host_fpcr == 0x12340000 && host_fpsr == 0x21);
    assert(actor_event_busy());
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry") && calls == 3);
    ST64(manager + 0x1d2b8, memory);
    assert(actor_event_busy() && !event_pending);
    ST64(manager + 0x1d2b8, 0);
    ST32(manager + 0xe0, 0);
    assert(!actor_event_busy());
    refused = true;
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    assert(calls == 6 && !LD64(object + 0x148));
    title = true;
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    title = false; loading = true;
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    loading = false; paused = true;
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    paused = false; event = true;
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    event = false;
    ST64(manager + 0x1d2b8, memory);
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    ST64(manager + 0x1d2b8, 0);
    ST8(player + 0x64, 3);
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    ST8(player + 0x64, 1);
    assert(actor_event_start(NULL, "Synthetic_Event", "Synthetic_Entry"));
    cpu.sp++;
    assert(actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    cpu = original;
    g_site.event_request = 0;
    assert(!actor_event_available() && actor_event_start(&cpu, "Synthetic_Event", "Synthetic_Entry"));
    assert(calls == 6);
    event_pending = true;
    actor_event_reset();
    assert(!actor_event_busy());
    char max_flow[65], max_entry[129];
    memset(max_flow, 'F', sizeof max_flow); max_flow[63] = 0;
    memset(max_entry, 'E', sizeof max_entry); max_entry[127] = 0;
    assert(!actor_event_validate(max_flow, max_entry));
    max_flow[63] = 'F'; max_flow[64] = 0;
    assert(actor_event_validate(max_flow, "entry"));
    max_entry[127] = 'E'; max_entry[128] = 0;
    assert(actor_event_validate("flow", max_entry));
    assert(actor_event_validate("../flow", "entry"));
    assert(actor_event_validate("flow", "bad entry"));
    assert(actor_event_validate("", "entry"));
    assert(actor_event_validate("flow", ""));
    puts("actor event: native owned request ABI, exact flow and entry, accepted/rejected cleanup, FIFO pending barrier, CPU/FP preservation, lengths, world guards and reset passed");
    return 0;
}
