// Explicit inventory cards use the game's item-get and guarded discard paths.
#include "actor_inventory.h"
#include "actor_inventory_erase.h"
#include "actor_notice.h"
#include "actor_catalog.h"
#include "actor_id.h"
#include "game_sites.h"
#include "hle.h"
#include "framepace.h"
#include "items.h"
#include "quick_drop_action.h"
#include "ui/menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static struct {
    bool active;
    uint64_t mgr, item, player, old_actor;
    uint64_t frame;
    double remaining;
    int category, type, value;
    char actor[64], display_name[128], notice[512];
    ActorNoticeOptions options;
} pending;

RT_ON_RESET(actor_inventory_reset) { memset(&pending, 0, sizeof pending); }

void actor_inventory_clear(void) {
    if (pending.active) LOG("[inventory-card] pending removal canceled: world changed\n");
    memset(&pending, 0, sizeof pending);
}

int actor_inventory_category(const char *key) {
    static const char *const keys[] = {"weapon", "bow", "shield", "sword", "lsword", "spear", "equipment"};
    for (int i = 0; i < INVENTORY_CATEGORY_COUNT; i++) if (!strcmp(key, keys[i])) return i;
    return -1;
}

bool actor_inventory_busy(void) { return pending.active; }

static bool range(uint64_t p, size_t n) { return p >= GUEST_LO && p < GUEST_HI && n <= GUEST_HI - p; }

static uint64_t call(Cpu *cpu, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2) {
    Cpu scratch = *cpu;
    scratch.x[0] = x0, scratch.x[1] = x1, scratch.x[2] = x2, scratch.x[3] = 0;
    guest_call(&scratch, fn);
    return scratch.x[0];
}

static uint64_t player(Cpu *cpu) {
    uint64_t info = range(g_site.player_info, 8) ? LD64(g_site.player_info) : 0;
    return range(info, 0x68) ? call(cpu, g_site.player_actor, info, 0, 0) : 0;
}

static bool item_name(uint64_t item, char out[64]) {
    if (!range(item, 0x38)) return false;
    uint64_t name = LD64(item + 0x30);
    if (!range(name, 64)) return false;
    for (int i = 0; i < 64; i++) {
        unsigned ch = LD8(name + i);
        if (!ch) { out[i] = 0; return actor_id_valid(out); }
        out[i] = (char)ch;
    }
    return false;
}

static bool category_matches(int category, int type, const char *name) {
    switch (category) {
    case INVENTORY_WEAPON: return type == 0;
    case INVENTORY_BOW: return type == 1;
    case INVENTORY_SHIELD: return type == 3;
    case INVENTORY_SWORD:
    case INVENTORY_LSWORD:
    case INVENTORY_SPEAR: {
        if (type != 0) return false;
        int native = actor_catalog_native_category(name);
        int expected = category == INVENTORY_SWORD ? ACTORCAT_SWORD : category == INVENTORY_LSWORD ? ACTORCAT_LSWORD : ACTORCAT_SPEAR;
        if (native >= 0 && native != ACTORCAT_OTHER) return native == expected;
        return !strncmp(name, category == INVENTORY_SWORD ? "Weapon_Sword_" : category == INVENTORY_LSWORD ? "Weapon_Lsword_" : "Weapon_Spear_",
                        category == INVENTORY_SWORD ? 13 : category == INVENTORY_LSWORD ? 14 : 13);
    }
    case INVENTORY_EQUIPMENT: return type == 0 || type == 1 || type == 3;
    default: return false;
    }
}

// Native remove-by-name walks this manager list and skips equipped records.
// Confirm the first name match is the requested identity before calling it;
// otherwise a same-ID weapon with different wear/modifiers could be removed.
static bool direct_target(uint64_t mgr, uint64_t target, const char *name) {
    unsigned used = LD32(mgr + 0x78), free_slots = LD32(mgr + 0x90), offset = LD32(mgr + 0x7c);
    if (used + free_slots != 420 || used > 420 || offset > 0x100) return false;
    uint64_t sentinel = mgr + 0x68, node = LD64(mgr + 0x70);
    for (unsigned i = 0; i < used && node != sentinel; i++) {
        if (node < offset || !range(node, 16)) return false;
        uint64_t item = node - offset;
        char current[64];
        if (!item_name(item, current)) return false;
        if ((!LD8(item + 0x24) || item == target) && !strcmp(current, name)) return item == target;
        node = LD64(node + 8);
    }
    return false;
}

static bool direct_remove(Cpu *cpu, uint64_t mgr, uint64_t item, const char *name) {
    if (!g_site.pouch_item_remove || !direct_target(mgr, item, name) || LD8(item + 0x24)) return false;
    int before = (int)LD32(mgr + 0x78);
    call(cpu, g_site.pouch_item_remove, mgr, item + 0x28, 0);
    // The native API has already recycled the record and saved the inventory.
    return before > 0 && (int)LD32(mgr + 0x78) == before - 1;
}

static void notice(Cpu *cpu, const char *actor, const char *display_name, int count, const char *pattern,
                   ActorNoticeOptions options) {
    if (!pattern || !*pattern) return;
    char chinese_name[256];
    const char *name = display_name && *display_name ? display_name : NULL;
    if (!name) {
        actor_catalog_chinese_name(actor, chinese_name);
        name = chinese_name[0] ? chinese_name : actor;
    }
    char result[512], number[16];
    snprintf(number, sizeof number, "%d", count);
    size_t used = 0;
    for (const char *p = pattern; *p && used + 1 < sizeof result;) {
        const char *value = NULL;
        size_t step = 1;
        if (!strncmp(p, "{name}", 6)) value = name && *name ? name : actor, step = 6;
        else if (!strncmp(p, "{actor}", 7)) value = actor, step = 7;
        else if (!strncmp(p, "{count}", 7)) value = number, step = 7;
        if (value) {
            size_t n = strlen(value);
            if (n > sizeof result - used - 1) n = sizeof result - used - 1;
            memcpy(result + used, value, n);
            used += n;
        } else result[used++] = *p;
        p += step;
    }
    result[used] = 0;
    actor_notice_message(result, options);
    (void)cpu;
}

void actor_inventory_tick(Cpu *cpu) {
    if (!pending.active) return;
    if (framepace_title_ui() || framepace_loading_ui()) { actor_inventory_clear(); return; }
    uint64_t mgr, vt;
    if (!items_native_context(&mgr, &vt) || mgr != pending.mgr) { actor_inventory_clear(); return; }
    if (framepace_paused() || framepace_in_event() || menu_is_open()) return;
    uint64_t frame = framepace_game_frame();
    if (frame != pending.frame) {
        pending.frame = frame;
        double delta = framepace_game_delta();
        if (isfinite(delta) && delta > 0) pending.remaining -= delta;
    }
    if (cpu->sp < GUEST_LO + 0x100 || !range(cpu->sp - 0x100, 0x100)) {
        if (pending.remaining <= 0) actor_inventory_clear();
        return;
    }
    Cpu scratch = *cpu;
    scratch.sp = (scratch.sp - 0x100) & ~15ull;
    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    if (player(&scratch) != pending.player) actor_inventory_clear();
    else {
        call(&scratch, g_site.pouch_lock, mgr + 0x28, 0, 0);
        int tabs = (int32_t)LD32(mgr + 0x44498);
        bool found = false;
        for (int tab = 0; tab < tabs && tab < 50 && !found; tab++) {
            int n = (int32_t)call(&scratch, g_site.pouch_page_count, mgr, tab, 0);
            if (n < 0 || n > 20) break;
            for (int slot = 0; slot < n; slot++)
                found |= call(&scratch, g_site.pouch_page_item, mgr, tab, slot) == pending.item;
        }
        char name[64];
        bool same = found && item_name(pending.item, name) && !strcmp(name, pending.actor) &&
            (int32_t)LD32(pending.item + 0x18) == pending.type && (int32_t)LD32(pending.item + 0x20) == pending.value;
        uint64_t pending_offset = pending.category == 0 ? 0x13e0 : pending.category == 1 ? 0x1428 : 0x1470;
        bool ready = same && !LD8(pending.item + 0x24) &&
            !LD8(pending.player + 0x1120 + pending.category) && !LD8(pending.player + pending_offset) &&
            call(&scratch, g_site.player_equipment, pending.player, pending.category, 0) != pending.old_actor;
        if (!same || ready || pending.remaining <= 0) {
            const char *error = !same ? "inventory identity changed" : !ready ? "native unequip timed out after 10 playable seconds" :
                actor_inventory_erase_available() ? actor_inventory_erase_native(cpu, mgr, pending.item) :
                direct_remove(&scratch, mgr, pending.item, pending.actor) ? NULL : "native exact inventory removal is unavailable";
            LOG("[inventory-card] equipped direct removal actor=%s result=%s\n", pending.actor, error ? error : "removed");
            if (!error) notice(cpu, pending.actor, pending.display_name, 1, pending.notice, pending.options);
            memset(&pending, 0, sizeof pending);
        }
        call(&scratch, g_site.pouch_unlock, mgr + 0x28, 0, 0);
    }
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
}

const char *actor_inventory_execute(Cpu *original, const ActorInventoryCommand *cmd, const char *pattern,
                                    ActorNoticeOptions options, int *changed, bool *awaiting) {
    *changed = 0, *awaiting = false;
    const char *display_name = cmd->selector == INVENTORY_ACTOR ? cmd->display_name : NULL;
    if (strcmp(g_game_version, "1.9.0")) return "inventory cards require game version 1.9.0";
    if (pending.active || quick_drop_action_busy()) return "equipped inventory removal is still pending";
    if (!cmd->remove) {
        int added = items_native_give(original, cmd->actor, cmd->count);
        if (added < 0) return "only ordinary weapons, bows and shields can be added; item-get context is required";
        *changed = added;
        if (added) notice(original, cmd->actor, display_name, added, pattern, options);
        return added ? NULL : "the native inventory has no room for this equipment";
    }
    if (cmd->count != 1) return "inventory removal selects exactly one live slot";
    uint64_t mgr, vt;
    if (!items_native_context(&mgr, &vt) || !quick_drop_action_init() ||
        (original->sp & 15) || original->sp < GUEST_LO + 0x100 || !range(original->sp - 0x100, 0x100))
        return "native inventory removal is unavailable";
    if (LD8(mgr + 0x447d8)) return "native inventory saving is disabled; selected item was retained";
    Cpu cpu = *original;
    cpu.sp -= 0x100;
    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    call(&cpu, g_site.pouch_lock, mgr + 0x28, 0, 0);
    int tabs = (int32_t)LD32(mgr + 0x44498), matches = 0, selected_tab = -1, selected_slot = -1;
    uint64_t selected = 0;
    char selected_name[64] = {0};
    const char *error = tabs > 0 && tabs <= 50 ? NULL : "unsupported inventory page layout";
    for (int tab = 0; !error && tab < tabs; tab++) {
        int n = (int32_t)call(&cpu, g_site.pouch_page_count, mgr, tab, 0);
        if (n < 0 || n > 20) { error = "unsupported inventory page size"; break; }
        for (int slot = 0; slot < n; slot++) {
            uint64_t item = call(&cpu, g_site.pouch_page_item, mgr, tab, slot);
            char name[64];
            if (!item_name(item, name) || !LD8(item + 0x25)) continue;
            int type = (int32_t)LD32(item + 0x18);
            if (type != 0 && type != 1 && type != 3) continue;
            if (cmd->selector == INVENTORY_ACTOR) {
                if (strcmp(name, cmd->actor)) continue;
            } else if (!category_matches(cmd->category, type, name)) continue;
            if (cmd->selector == INVENTORY_EQUIPPED && !LD8(item + 0x24)) continue;
            if (cmd->selector == INVENTORY_RANDOM) {
                const char *refused = NULL;
                // Live pouch identity and native policy also cover Mod actors
                // absent from the base game's add-item catalog.
                if (!quick_drop_action_inventory_check(original, mgr, item, tab, slot, name, &refused) ||
                    (LD8(item + 0x24) && !g_site.pouch_unequip) ||
                    (!actor_inventory_erase_available() && !direct_target(mgr, item, name))) continue;
            }
            matches++;
            bool choose = cmd->selector == INVENTORY_RANDOM ? rand() % matches == 0 :
                          cmd->selector == INVENTORY_SLOT ? matches == cmd->slot : matches == 1;
            if (choose) {
                selected = item, selected_tab = tab, selected_slot = slot;
                memcpy(selected_name, name, sizeof selected_name);
            }
        }
    }
    if (!error && !selected) error = "no equipment matches the requested live inventory slot";
    if (!error) {
        QuickDropResult result = QUICK_DROP_REJECTED;
        bool direct = actor_inventory_erase_available() || (g_site.pouch_item_remove && direct_target(mgr, selected, selected_name));
        if (!direct) error = "this game library cannot remove that exact inventory slot; rebuild the game library";
        else if (quick_drop_action_inventory_check(original, mgr, selected, selected_tab, selected_slot, selected_name, &error)) {
            if (LD8(selected + 0x24)) {
                int type = (int32_t)LD32(selected + 0x18), category = type == 0 ? 0 : type == 3 ? 1 : 2;
                uint64_t link = player(&cpu);
                uint64_t unequip = call(&cpu, g_site.pouch_default_name, mgr, type, 0);
                uint64_t offset = category == 0 ? 0x13e0 : category == 1 ? 0x1428 : 0x1470;
                if (!g_site.pouch_unequip)
                    error = "native inventory unequip is unavailable; rebuild the game library";
                else if (LD8(mgr + 0x447d8))
                    error = "native inventory saving is disabled; equipped item was retained";
                else if (!range(link, 0x1478) || !range(unequip, 16) || LD8(link + 0x1120 + category) || LD8(link + offset))
                    error = "native equipment change is already pending";
                else {
                    pending.mgr = mgr, pending.item = selected, pending.player = link, pending.category = category;
                    pending.type = type, pending.value = (int32_t)LD32(selected + 0x20);
                    pending.frame = framepace_game_frame(), pending.remaining = 10;
                    pending.old_actor = call(&cpu, g_site.player_equipment, link, category, 0);
                    if (!range(pending.old_actor, 0x18)) error = "equipped actor is unavailable";
                    else {
                        uint64_t actor_name = LD64(pending.old_actor + 0x10);
                        if (!range(actor_name, 64) || strncmp((const char *)(uintptr_t)actor_name, selected_name, 64))
                            error = "equipped actor identity changed";
                        else {
                            uint64_t native_default = call(&cpu, g_site.pouch_unequip, mgr, selected_tab, selected_slot);
                            if (!range(native_default, 16) || LD8(selected + 0x24))
                                error = "native inventory unequip did not accept the selected item";
                            else {
                                call(&cpu, g_site.player_schedule_equip, link, native_default, UINT32_MAX);
                                result = QUICK_DROP_PENDING;
                            }
                        }
                    }
                }
            } else if (actor_inventory_erase_available()) {
                error = actor_inventory_erase_native(original, mgr, selected);
                if (!error) result = QUICK_DROP_COMPLETE;
            } else if (direct_remove(&cpu, mgr, selected, selected_name)) result = QUICK_DROP_COMPLETE;
            else error = "native direct inventory removal did not remove the selected item";
        }
        if (result != QUICK_DROP_REJECTED) {
            error = NULL;
            *awaiting = result == QUICK_DROP_PENDING;
            if (*awaiting) {
                pending.active = true;
                memcpy(pending.actor, selected_name, sizeof pending.actor);
                snprintf(pending.display_name, sizeof pending.display_name, "%s", display_name ? display_name : "");
                snprintf(pending.notice, sizeof pending.notice, "%s", pattern ? pattern : "");
                pending.options = options;
            } else {
                *changed = 1;
                notice(original, selected_name, display_name, 1, pattern, options);
            }
        }
    }
    call(&cpu, g_site.pouch_unlock, mgr + 0x28, 0, 0);
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
    return error;
}
