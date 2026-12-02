// Catalog lifecycle and pagination with synthetic actors and localized text. No game data is needed.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../runtime/hle.h"
#undef RT_ON_RESET
#define RT_ON_RESET(fn) static void fn(void)
#include "../runtime/actor_catalog.c"

typedef struct { const char *actor, *profile, *name; unsigned tags; } SyntheticActor;
static const SyntheticActor actors[] = {
    {"Synthetic_One", "WeaponSmallSword", "Alpha", 0},
    {"Synthetic_Large", "WeaponLargeSword", "Beta", 0},
    {"Synthetic_Spear", "WeaponSpear", "Gamma", 0},
    {"Synthetic_Bow", "WeaponBow", "Delta", 0},
    {"Synthetic_Shield", "WeaponShield", "Epsilon", 0},
    {"Synthetic_Arrow", "Bullet", "Arrow", 1},
    {"Synthetic_Bullet", "Bullet", "Not an arrow", 0},
    {"Synthetic_Hat", "ArmorHead", "Shared armor", 0},
    {"Synthetic_HatUpgrade", "ArmorHead", "Shared armor", 0},
    {"Synthetic_Shirt", "ArmorUpper", "Shirt", 0},
    {"Synthetic_Trousers", "ArmorLower", "Trousers", 0},
    {"Synthetic_Item", "Item", "Ingredient", 0},
    {"Synthetic_Important", "Item", "Important item", 4},
    {"Synthetic_Cooked", "Item", "Cooked meal", 8},
    {"Synthetic_Rupee", "Item", "Currency", 16},
    {"Synthetic_Critter", "CapturedActor", "Pocket animal", 2},
    {"Synthetic_Wildlife", "CapturedActor", "Other animal", 0},
    {"Obj_SyntheticArrow", "Item", "Arrow bundle x ", 0},
    {"Synthetic_Unknown", "OtherProfile", "Other actor", 0},
    {"Synthetic_Unnamed", "WeaponSmallSword", NULL, 0},
};
enum { NACTORS = sizeof actors / sizeof actors[0] };
static const char *language = "USen";
static bool mounted, missing_names;
static int reads;
static uint64_t now = 1000000000ull;

uint64_t plat_now_ns(void) { return now; }
const char *language_text_folder(void) { return language; }
bool fs_game_files_open(void) { return mounted; }

uint8_t *fs_game_file(const char *path, size_t *size) {
    reads++;
    if (!mounted) return NULL;
    uint8_t kind;
    if (!strcmp(path, "Actor/ActorInfo.product.sbyml")) kind = 'A';
    else if (!strncmp(path, "Pack/Bootup_", 12) && !missing_names) kind = 'P';
    else return NULL;
    uint8_t *data = malloc(2);
    assert(data);
    data[0] = kind, data[1] = !strcmp(language, "CNzh");
    *size = 2;
    return data;
}

uint8_t *yaz0_unpack(const uint8_t *data, size_t size, size_t *out_size) {
    uint8_t *out = malloc(size);
    assert(out);
    memcpy(out, data, size);
    *out_size = size;
    return out;
}

int sarc_find(const uint8_t *data, size_t size, const char *name, uint32_t *offset, uint32_t *start, uint32_t *end) {
    assert(size == 2 && data[0] == 'P');
    assert(!strcmp(name, data[1] ? "Message/Msg_CNzh.product.ssarc" : "Message/Msg_USen.product.ssarc"));
    *offset = *start = 0, *end = 2;
    return 0;
}
int sarc_count(const uint8_t *data, size_t size) { assert(size == 2 && data[0] == 'P'); return 2; }
bool sarc_node(const uint8_t *data, size_t size, int index, const char **name, const uint8_t **out, size_t *out_size) {
    *name = index ? "NonActor/Skipped.msbt" : "ActorType/Synthetic.msbt";
    *out = data, *out_size = size;
    return true;
}
void msbt_each(const uint8_t *data, size_t size,
               void (*fn)(void *, const char *, size_t, const char *), void *context) {
    assert(size == 2);
    for (int i = 0; i < NACTORS; i++) {
        if (!actors[i].name) continue;
        char label[128], text[256];
        snprintf(label, sizeof label, "%s_Name", actors[i].actor);
        snprintf(text, sizeof text, "%s%s", data[1] ? "\xe6\xb5\x8b\xe8\xaf\x95 " : "", actors[i].name);
        fn(context, label, strlen(label), text);
    }
}

bool byml_open(Byml *b, const uint8_t *data, size_t size) {
    if (!data || size != 2 || data[0] != 'A') return false;
    *b = (Byml){.root = 0};
    return true;
}
bool byml_get(const Byml *b, uint32_t node, const char *key, uint8_t *type, uint32_t *value) {
    (void)b;
    if (!node && !strcmp(key, "Actors")) { *type = BYML_ARRAY, *value = 1; return true; }
    if (node >= 100 && node < 100 + NACTORS && !strcmp(key, "tags")) {
        *type = BYML_DICT, *value = node + 1000;
        return true;
    }
    return false;
}
uint32_t byml_count(const Byml *b, uint32_t node) {
    (void)b;
    if (node == 1) return NACTORS;
    assert(node >= 1100 && node < 1100 + NACTORS);
    return actors[node - 1100].tags ? 1 : 0;
}
bool byml_at(const Byml *b, uint32_t node, uint32_t index, uint8_t *type, uint32_t *value, const char **key) {
    (void)b, (void)key;
    if (node == 1) {
        assert(index < NACTORS);
        *type = BYML_DICT, *value = 100 + index;
        return true;
    }
    assert(node >= 1100 && node < 1100 + NACTORS && !index);
    unsigned tags = actors[node - 1100].tags;
    const char *name = tags == 1 ? "Arrow" : tags == 2 ? "CanGetPouch" : tags == 4 ? "Important" : tags == 8 ? "CookResult" : "Rupee";
    *type = BYML_UINT, *value = tag(name);
    return true;
}
const char *byml_get_str(const Byml *b, uint32_t node, const char *key) {
    (void)b;
    assert(node >= 100 && node < 100 + NACTORS);
    return !strcmp(key, "name") ? actors[node - 100].actor : !strcmp(key, "profile") ? actors[node - 100].profile : NULL;
}

static const ActorCatalogEntry *find(const ActorCatalogEntry *entries, int count, const char *actor) {
    for (int i = 0; i < count; i++) if (!strcmp(entries[i].actor, actor)) return &entries[i];
    return NULL;
}

int main(void) {
    ActorCatalogEntry entries[ACTOR_CATALOG_PAGE_MAX], saved;
    ActorCatalogPage page;
    assert(!strcmp(actor_catalog_page(0, 0, 4, entries, &page), "catalog unavailable"));
    assert(!reads && !page.count && !strcmp(page.language, "USen"));
    mounted = true;
    missing_names = true;
    assert(!strcmp(actor_catalog_page(0, 0, 4, entries, &page), "catalog unavailable"));
    int attempted = reads;
    assert(!strcmp(actor_catalog_page(0, 0, 4, entries, &page), "catalog unavailable"));
    assert(reads == attempted);  // retrying a pre-mount/partial mount does not reread files every request
    missing_names = false;
    now += 1000000000ull;
    assert(!actor_catalog_page(0, 0, 4, entries, &page));
    assert(page.total == 16 && page.count == 4 && page.next == 4 && !strcmp(page.language, "USen"));
    unsigned generation = page.generation;
    saved = entries[0];
    int seen[ACTORCAT_COUNT] = {0}, offset = 0, count = 0;
    do {
        assert(!actor_catalog_page(generation, offset, 3, entries, &page));
        for (int i = 0; i < page.count; i++) { assert(entries[i].category < ACTORCAT_COUNT); seen[entries[i].category]++; }
        offset = page.next;
        count += page.count;
    } while (offset >= 0);
    assert(count == 16);
    for (int i = 0; i < ACTORCAT_COUNT; i++) assert(seen[i] && actor_catalog_category(i));
    assert(!actor_catalog_category(-1) && !actor_catalog_category(ACTORCAT_COUNT));
    assert(!actor_catalog_page(generation, 0, ACTOR_CATALOG_PAGE_MAX, entries, &page));
    assert(find(entries, page.count, "Synthetic_Hat") && find(entries, page.count, "Synthetic_HatUpgrade"));
    assert(!strcmp(find(entries, page.count, "Obj_SyntheticArrow")->name, "Arrow bundle"));
    assert(find(entries, page.count, "Synthetic_Important") && find(entries, page.count, "Synthetic_Cooked") &&
           find(entries, page.count, "Synthetic_Rupee"));
    assert(!find(entries, page.count, "Synthetic_Bullet") && !find(entries, page.count, "Synthetic_Wildlife") &&
           !find(entries, page.count, "Synthetic_Unknown") && !find(entries, page.count, "Synthetic_Unnamed"));
    assert(!actor_catalog_page(generation, page.total, 4, entries, &page) && !page.count && page.next == -1);
    assert(!strcmp(actor_catalog_page(generation, page.total + 1, 4, entries, &page), "invalid catalog offset"));
    assert(!strcmp(actor_catalog_page(generation, -1, 4, entries, &page), "invalid catalog page"));
    assert(!strcmp(actor_catalog_page(generation, 0, ACTOR_CATALOG_PAGE_MAX + 1, entries, &page), "invalid catalog page"));
    assert(!strcmp(actor_catalog_page(generation, 0, 0, entries, &page), "invalid catalog page"));
    language = "CNzh";
    assert(!strcmp(actor_catalog_page(generation, 0, 4, entries, &page), "catalog changed"));
    assert(page.generation != generation && !page.count && !strcmp(page.language, "CNzh"));
    assert(!actor_catalog_page(0, 0, 4, entries, &page));
    assert(strstr(entries[0].name, "\xe6\xb5\x8b\xe8\xaf\x95 ") == entries[0].name);
    assert(!strcmp(saved.name, "Alpha"));  // output remains caller-owned after replacing the catalog
    generation = page.generation;
    actor_catalog_reset();
    assert(!catalog && !catalog_count && !catalog_language[0] && !tried_ns);
    assert(!strcmp(actor_catalog_page(generation, 0, 4, entries, &page), "catalog changed"));
    assert(!actor_catalog_page(0, 0, 4, entries, &page));
    mounted = false;
    assert(!strcmp(actor_catalog_page(0, 0, 4, entries, &page), "catalog unavailable"));
    assert(!catalog && !page.count && !page.total);
    actor_catalog_reset();
    puts("actor catalog: synthetic profiles, names, pagination, locale and reboot passed");
    return 0;
}
