#include "actor_inventory_erase.h"
#include "game_sites.h"
#include "hle.h"
#include <string.h>

static bool erase_range(uint64_t address, size_t size) {
    return address >= GUEST_LO && address < GUEST_HI && size <= GUEST_HI - address;
}

bool actor_inventory_erase_available(void) {
    return !strcmp(g_game_version, "1.9.0") && g_site.pouch_remove_record && g_site.pouch_save_records &&
        g_site.pouch_rebuild_pages && g_site.pouch_rebuild_heads;
}

static void erase_call(Cpu *cpu, uint64_t function, uint64_t object, uint64_t argument) {
    Cpu call = *cpu;
    call.x[0] = object; call.x[1] = argument;
    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    guest_call(&call, function);
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
}

const char *actor_inventory_erase_native(Cpu *source, uint64_t mgr, uint64_t item) {
    if (!actor_inventory_erase_available()) return "exact inventory removal is unavailable for this game library";
    if (!source || (source->sp & 15) || source->sp < GUEST_LO + 0x100 ||
        !erase_range(source->sp - 0x100, 0x100)) return "game thread scratch stack is unavailable";
    if (!erase_range(mgr, 0x44800) || !erase_range(item, 0xa8)) return "native inventory record is unavailable";
    uint32_t used = LD32(mgr + 0x78), available = LD32(mgr + 0x90);
    int type = (int32_t)LD32(item + 0x18);
    if (!used || used > 420 || available != 420 - used) return "native inventory record counts are invalid";
    if ((type != 0 && type != 1 && type != 3) || LD8(item + 0x24) ||
        !LD8(item + 0x25) || (int32_t)LD32(item + 0x20) <= 0)
        return "selected inventory record is not live unequipped equipment";
    // d92954 returns without updating GameData while this native gate is set.
    // Refuse before removing anything; its void return cannot confirm a save.
    if (LD8(mgr + 0x447d8)) return "native inventory saving is disabled; selected item was retained";

    Cpu cpu = *source;
    cpu.sp -= 0x100;
    uint64_t list = mgr + 0x68;
    // Match d93480..d93504 exactly. PouchDelete's logging call in that
    // sequence is an empty function in 1.9.0; it has no inventory side effect.
    if (LD64(mgr + 0x444f0) == item) ST64(mgr + 0x444f0, 0);
    if (LD64(mgr + 0x44488) == item) ST64(mgr + 0x44488, 0);
    erase_call(&cpu, g_site.pouch_remove_record, list, item);
    // Recycled records are initialized again: type=-1 and value=0, while
    // their +0x25 byte becomes 1. That byte alone cannot prove removal.
    bool removed = LD32(mgr + 0x78) == used - 1 && LD32(mgr + 0x90) == available + 1 &&
        (int32_t)LD32(item + 0x18) == -1 && !LD32(item + 0x20);
    erase_call(&cpu, g_site.pouch_save_records, mgr, list);
    erase_call(&cpu, g_site.pouch_rebuild_pages, mgr, list);
    erase_call(&cpu, g_site.pouch_rebuild_heads, mgr, 0);
    if (!removed) return "native exact removal could not be verified; inventory state may have changed";
    if (LD8(mgr + 0x447d8)) return "selected item was removed but native inventory saving became disabled";
    return NULL;
}
