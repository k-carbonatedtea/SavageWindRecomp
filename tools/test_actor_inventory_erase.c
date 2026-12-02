// Synthetic duplicate equipment records and native tail ABI; no game files.
#include <assert.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include "../runtime/hle.h"
static uint64_t host_fpcr = 123, host_fpsr = 456;
static uint64_t test_get_fpcr(void) { return host_fpcr; }
static uint64_t test_get_fpsr(void) { return host_fpsr; }
static void test_set_fpcr(uint64_t value) { host_fpcr = value; }
static void test_set_fpsr(uint64_t value) { host_fpsr = value; }
#define rt_get_fpcr test_get_fpcr
#define rt_get_fpsr test_get_fpsr
#define rt_set_fpcr test_set_fpcr
#define rt_set_fpsr test_set_fpsr
#include "../runtime/actor_inventory_erase.c"

GameSites g_site;
const char *g_game_version = "1.9.0";
static const uint64_t memory = GUEST_LO + 0x7000000;
static uint64_t mgr, selected, records[3], expected_sp, cache_a, cache_b;
static uint64_t live[3], saved[3];
static int calls, saves, pages, heads;
static bool corrupt_count, disable_save;

void guest_call(Cpu *cpu, uint64_t function) {
    assert(cpu->sp == expected_sp && host_fpcr == 123 && host_fpsr == 456);
    if (calls == 0) {
        assert(function == g_site.pouch_remove_record);
        assert(cpu->x[0] == mgr + 0x68 && cpu->x[1] == selected);
        assert(LD64(mgr + 0x44488) == (cache_a == selected ? 0 : cache_a));
        assert(LD64(mgr + 0x444f0) == (cache_b == selected ? 0 : cache_b));
        bool found = false;
        for (int i = 0; i < 3; i++) if (live[i] == selected) live[i] = 0, found = true;
        assert(found);
        if (!corrupt_count) {
            ST32(mgr + 0x78, 2);
            ST32(mgr + 0x90, 418);
        }
        ST32(selected + 0x18, UINT32_MAX);
        ST32(selected + 0x20, 0);
        ST16(selected + 0x24, 0x100); // Native free record initialization.
    } else if (calls == 1) {
        assert(function == g_site.pouch_save_records);
        assert(cpu->x[0] == mgr && cpu->x[1] == mgr + 0x68);
        saves++;
        if (disable_save) ST8(mgr + 0x447d8, 1);
        if (!LD8(mgr + 0x447d8)) memcpy(saved, live, sizeof saved);
    } else if (calls == 2) {
        assert(function == g_site.pouch_rebuild_pages && saves == 1);
        assert(cpu->x[0] == mgr && cpu->x[1] == mgr + 0x68);
        pages++;
    } else {
        assert(calls == 3 && function == g_site.pouch_rebuild_heads && pages == 1);
        assert(cpu->x[0] == mgr);
        heads++;
    }
    calls++;
    memset(cpu, 0x53, sizeof *cpu);
    host_fpcr = host_fpsr = UINT64_MAX;
}

static void fixture(void) {
    memset((void *)(uintptr_t)memory, 0, 0x80000);
    mgr = memory;
    g_site = (GameSites){.pouch_remove_record=1,.pouch_save_records=2,.pouch_rebuild_pages=3,.pouch_rebuild_heads=4};
    ST32(mgr + 0x78, 3); ST32(mgr + 0x90, 417);
    for (int i = 0; i < 3; i++) {
        records[i] = memory + 0x46000 + i * 0x200;
        live[i] = saved[i] = records[i];
        ST32(records[i] + 0x18, 0);
        ST32(records[i] + 0x20, 1000 + i * 100);
        ST8(records[i] + 0x25, 1);
        ST64(records[i] + 0x30, records[i] + 0x60);
        strcpy((char *)(uintptr_t)(records[i] + 0x60), "Weapon_Sword_Duplicate");
        ST32(records[i] + 0x80, 0x100 + i);
        ST32(records[i] + 0x84, 0x200 + i);
    }
    selected = records[1];
    cache_a = cache_b = selected;
    ST64(mgr + 0x44488, cache_a); ST64(mgr + 0x444f0, cache_b);
    calls = saves = pages = heads = 0;
    corrupt_count = disable_save = false;
    host_fpcr = 123; host_fpsr = 456;
}

static void preserved(const Cpu *cpu, const Cpu *before) {
    assert(!memcmp(cpu, before, sizeof *cpu));
    assert(host_fpcr == 123 && host_fpsr == 456);
}

int main(void) {
#ifdef _WIN32
    void *mapped = VirtualAlloc((void *)(uintptr_t)memory, 0x80000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *mapped = mmap((void *)(uintptr_t)memory, 0x80000, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
#endif
    assert(mapped == (void *)(uintptr_t)memory);
    Cpu cpu;
    memset(&cpu, 0x24, sizeof cpu);
    cpu.sp = memory + 0x70000;
    expected_sp = cpu.sp - 0x100;
    Cpu before = cpu;
    fixture();
    assert(actor_inventory_erase_available());
    assert(!actor_inventory_erase_native(&cpu, mgr, selected));
    assert(calls == 4 && saves == 1 && pages == 1 && heads == 1);
    assert(live[0] == records[0] && !live[1] && live[2] == records[2]);
    assert(!memcmp(live, saved, sizeof live));
    assert(LD32(records[0] + 0x20) == 1000 && LD32(records[2] + 0x20) == 1200);
    assert(LD32(records[0] + 0x80) == 0x100 && LD32(records[0] + 0x84) == 0x200);
    assert(LD32(records[2] + 0x80) == 0x102 && LD32(records[2] + 0x84) == 0x202);
    assert(!LD64(mgr + 0x44488) && !LD64(mgr + 0x444f0));
    assert(LD8(selected + 0x25) == 1); // Recycled validity byte is not a failure.
    preserved(&cpu, &before);

    fixture();
    cache_a = records[0]; cache_b = records[2];
    ST64(mgr + 0x44488, cache_a); ST64(mgr + 0x444f0, cache_b);
    assert(!actor_inventory_erase_native(&cpu, mgr, selected));
    assert(LD64(mgr + 0x44488) == records[0] && LD64(mgr + 0x444f0) == records[2]);
    preserved(&cpu, &before);

    for (int matching = 0; matching < 2; matching++) {
        fixture();
        cache_a = matching ? records[0] : selected;
        cache_b = matching ? selected : records[2];
        ST64(mgr + 0x44488, cache_a); ST64(mgr + 0x444f0, cache_b);
        assert(!actor_inventory_erase_native(&cpu, mgr, selected));
        assert(LD64(mgr + 0x44488) == (matching ? records[0] : 0));
        assert(LD64(mgr + 0x444f0) == (matching ? 0 : records[2]));
        preserved(&cpu, &before);
    }

    // A native save-disabled context must reject before caches, list or saved
    // inventory change. Native reconciliation itself does not report disk I/O.
    fixture();
    ST8(mgr + 0x447d8, 1);
    assert(strstr(actor_inventory_erase_native(&cpu, mgr, selected), "retained"));
    assert(!calls && !memcmp(live, saved, sizeof live) && LD32(mgr + 0x78) == 3);
    assert(LD64(mgr + 0x44488) == selected && LD64(mgr + 0x444f0) == selected);
    assert(LD32(selected + 0x20) == 1100 && !LD8(selected + 0x24));
    preserved(&cpu, &before);

    fixture();
    disable_save = true;
    assert(strstr(actor_inventory_erase_native(&cpu, mgr, selected), "removed but"));
    assert(calls == 4 && !live[1] && saved[1] == selected);
    preserved(&cpu, &before);
    fixture();
    corrupt_count = true;
    assert(strstr(actor_inventory_erase_native(&cpu, mgr, selected), "could not be verified"));
    assert(calls == 4);
    preserved(&cpu, &before);

    for (int invalid = 0; invalid < 6; invalid++) {
        fixture();
        if (invalid == 0) ST8(selected + 0x24, 1);
        if (invalid == 1) ST8(selected + 0x25, 0);
        if (invalid == 2) ST32(selected + 0x18, 2);
        if (invalid == 3) ST32(selected + 0x20, 0);
        if (invalid == 4) ST32(mgr + 0x90, 0);
        if (invalid == 5) g_site.pouch_rebuild_heads = 0;
        assert(actor_inventory_erase_native(&cpu, mgr, selected));
        assert(!calls && LD64(mgr + 0x44488) == selected && LD64(mgr + 0x444f0) == selected);
        preserved(&cpu, &before);
    }
    fixture();
    assert(actor_inventory_erase_native(NULL, mgr, selected));
    cpu.sp++;
    assert(actor_inventory_erase_native(&cpu, mgr, selected));
    cpu = before;
    assert(actor_inventory_erase_native(&cpu, GUEST_HI - 0x100, selected));
    assert(actor_inventory_erase_native(&cpu, mgr, GUEST_HI - 4));
    g_game_version = "unsupported";
    assert(!actor_inventory_erase_available() && actor_inventory_erase_native(&cpu, mgr, selected));
    assert(!calls);
    puts("exact inventory erase: later duplicate identity, wear/modifiers, both caches, native remove/save/pages/heads order, save-disabled retention, post-mutation failure reports and CPU/FP preservation passed");
    return 0;
}
