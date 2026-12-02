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
    {"Synthetic_One", "WeaponSmallSword", "Alpha", TAG_POUCH},
    {"Synthetic_Large", "WeaponLargeSword", "Beta", TAG_POUCH},
    {"Synthetic_Spear", "WeaponSpear", "Gamma", TAG_POUCH},
    {"Synthetic_Bow", "WeaponBow", "Delta", TAG_POUCH},
    {"Synthetic_Shield", "WeaponShield", "Epsilon", TAG_POUCH},
    {"Synthetic_Arrow", "Bullet", "Arrow", 1},
    {"Synthetic_Bullet", "Bullet", "Not an arrow", 0},
    {"Synthetic_Hat", "ArmorHead", "Shared armor", 0},
    {"Synthetic_HatUpgrade", "ArmorHead", "Shared armor", 0},
    {"Synthetic_Shirt", "ArmorUpper", "Shirt", 0},
    {"Synthetic_Trousers", "ArmorLower", "Trousers", 0},
    {"Synthetic_Item", "Item", "Ingredient", TAG_POUCH | TAG_COOK_MATERIAL},
    {"Synthetic_Important", "Item", "Important item", 4},
    {"Synthetic_Cooked", "Item", "Cooked meal", 8},
    {"Synthetic_Rupee", "Item", "Currency", 16},
    {"Synthetic_Critter", "CapturedActor", "Pocket animal", 2},
    {"Synthetic_Wildlife", "CapturedActor", "Other animal", 0},
    {"Obj_SyntheticArrow", "Item", "Arrow bundle x ", 0},
    {"Synthetic_Unknown", "OtherProfile", "Other actor", 0},
    {"Synthetic_Unnamed", "WeaponSmallSword", NULL, TAG_POUCH | TAG_IMPORTANT},
    {"Synthetic_Enemy", "Enemy", "Enemy", 0},
    {"Synthetic_Boss", "GiantEnemy", "Boss", 0},
    {"Synthetic_Prey", "Prey", "Wild animal", 0},
    {"RoastedDelight", "Item", "Roast", TAG_POUCH | TAG_MATERIAL | TAG_ROAST},
    {"PocketFish", "CapturedActor", "Fish", TAG_POUCH | TAG_COOK_FISH},
    {"ArcBlade", "WeaponSmallSword", "Arc blade", TAG_POUCH},
    {"MoonPearl", "Item", NULL, TAG_POUCH | TAG_COOK_MATERIAL},
};
enum { NACTORS = sizeof actors / sizeof actors[0] };
enum { NBASE = NACTORS - 2 };
static const char *language = "USen";
static bool mounted, missing_names, missing_cn, missing_tw = true, mod_active, selective_names;
static int pack_path_reads;
static int pack_file_reads;
static int reads;
static uint64_t now = 1000000000ull;

uint64_t plat_now_ns(void) { return now; }
const char *language_text_folder(void) { return language; }
bool fs_game_files_open(void) { return mounted; }
uint8_t *fs_effective_game_file(const char *path, size_t *size, bool *is_mod) {
    if (is_mod) *is_mod = mod_active;
    if (mod_active && !strncmp(path, "Actor/Pack/", 11)) {
        pack_file_reads++;
        uint8_t *data = calloc(1, 0xe4), *a = data + 4;
        assert(data);
        data[0] = 'K';
        memcpy(a, "AAMP", 4);
        uint32_t version = 2; memcpy(a + 4, &version, 4);
        uint16_t objects = 3, count = 2;
        memcpy(a + 0x38, &objects, 2), memcpy(a + 0x3a, &count, 2);
        uint32_t hash = tag("LinkTarget"); memcpy(a + 0x3c, &hash, 4);
        uint16_t params = 4, one = 1;
        memcpy(a + 0x40, &params, 2), memcpy(a + 0x42, &one, 2);
        hash = tag("ProfileUser"); memcpy(a + 0x4c, &hash, 4);
        uint32_t value = 7u << 24 | (0x80 - 0x4c) / 4; memcpy(a + 0x50, &value, 4);
        const char *profile = strstr(path, "MeadowBerry") ? "Item" : strstr(path, "NobleBoar") ? "Prey" :
            strstr(path, "LinkOnlyBow") ? "WeaponBow" : strstr(path, "LinkOnlyShield") ? "WeaponShield" :
            strstr(path, "LinkOnlyGreatBlade") ? "WeaponLargeSword" : strstr(path, "LinkOnlyPole") ? "WeaponSpear" :
            strstr(path, "LinkOnly") || strstr(path, "Synthetic_Unnamed") || strstr(path, "Synthetic_Bow") ?
            "WeaponSmallSword" : "UnknownProfile";
        strcpy((char *)a + 0x80, profile);
        hash = tag("Tags"); memcpy(a + 0x44, &hash, 4);
        params = 4; count = strstr(path, "MeadowBerry") ? 2 : strstr(path, "LinkOnlyImportant") ? 1 : 0;
        memcpy(a + 0x48, &params, 2), memcpy(a + 0x4a, &count, 2);
        hash = tag("Tag0"); memcpy(a + 0x54, &hash, 4);
        value = 7u << 24 | (0xa0 - 0x54) / 4; memcpy(a + 0x58, &value, 4);
        hash = tag("Tag1"); memcpy(a + 0x5c, &hash, 4);
        value = 7u << 24 | (0xc0 - 0x5c) / 4; memcpy(a + 0x60, &value, 4);
        strcpy((char *)a + 0xa0, strstr(path, "LinkOnlyImportant") ? "Important" : "CanGetPouch");
        strcpy((char *)a + 0xc0, "CookMaterial");
        *size = 0xe4;
        return data;
    }
    uint8_t *data = fs_game_file(path, size);
    if (data) data[2] = mod_active;
    return data;
}
bool fs_effective_game_paths(const char *prefix, const char *suffix,
                             bool (*fn)(void *, const char *), void *ctx) {
    assert(!strcmp(prefix, "Actor/Pack/") && !strcmp(suffix, ".sbactorpack"));
    pack_path_reads++;
    if (!mounted) return false;
    if (!mod_active) return true;
    return fn(ctx, "Actor/Pack/ArcBlade.sbactorpack") && fn(ctx, "Actor/Pack/MeadowBerry.sbactorpack") &&
        fn(ctx, "Actor/Pack/NobleBoar.sbactorpack") && fn(ctx, "Actor/Pack/SilentMechanism.sbactorpack");
}

uint8_t *fs_game_file(const char *path, size_t *size) {
    reads++;
    if (!mounted) return NULL;
    uint8_t kind;
    if (!strcmp(path, "Actor/ActorInfo.product.sbyml")) kind = 'A';
    else if (!strncmp(path, "Pack/Bootup_", 12) && !missing_names && !(missing_cn && strstr(path, "CNzh")) &&
             !(missing_tw && strstr(path, "TWzh"))) kind = 'P';
    else return NULL;
    uint8_t *data = calloc(1, 3);
    assert(data);
    data[0] = kind, data[1] = strstr(path, "CNzh") ? 1 : strstr(path, "TWzh") ? 2 : strstr(path, "JPja") ? 3 : 0;
    *size = 3;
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
    if (data[0] == 'K') { assert(size == 0xe4); *offset = 4; *start = 0; *end = 0xe0; return 0; }
    assert(size == 3 && data[0] == 'P');
    static const char *const messages[] = {"Message/Msg_USen.product.ssarc", "Message/Msg_CNzh.product.ssarc",
        "Message/Msg_TWzh.product.ssarc", "Message/Msg_JPja.product.ssarc"};
    assert(!strcmp(name, messages[data[1]]));
    *offset = *start = 0, *end = 3;
    return 0;
}
int sarc_count(const uint8_t *data, size_t size) { assert(size == 3 && data[0] == 'P'); return 2; }
bool sarc_node(const uint8_t *data, size_t size, int index, const char **name, const uint8_t **out, size_t *out_size) {
    *name = index ? "NonActor/Skipped.msbt" : "ActorType/Synthetic.msbt";
    *out = data, *out_size = size;
    return true;
}
void msbt_each(const uint8_t *data, size_t size,
               void (*fn)(void *, const char *, size_t, const char *), void *context) {
    assert(size == 3);
    for (int i = 0; i < (data[2] ? NACTORS : NBASE); i++) {
        if (!actors[i].name) continue;
        if (selective_names && (data[1] == 1 || data[1] == 2) && i != 0 && i != 1) continue;
        if (selective_names && data[1] == 1 && i == 1) continue;
        char label[128], text[256];
        snprintf(label, sizeof label, "%s_Name", actors[i].actor);
        snprintf(text, sizeof text, "%s%s", data[1] == 1 ? "\xe6\xb5\x8b\xe8\xaf\x95 " : data[1] == 2 ? "繁中 " : "",
                 data[2] && !i ? "Replaced Alpha" : actors[i].name);
        if (selective_names && data[1] == 1 && i == 0) strcpy(text, "ASCII CNzh Label");
        if (selective_names && data[1] == 3 && i == 2) strcpy(text, "日本漢字");
        fn(context, label, strlen(label), text);
    }
}

bool byml_open(Byml *b, const uint8_t *data, size_t size) {
    if (!data || size != 3 || data[0] != 'A') return false;
    *b = (Byml){.root = 0, .d = data};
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
    if (node == 1) return b->d[2] ? NACTORS : NBASE;
    assert(node >= 1100 && node < 1100 + NACTORS);
    return __builtin_popcount(actors[node - 1100].tags);
}
bool byml_at(const Byml *b, uint32_t node, uint32_t index, uint8_t *type, uint32_t *value, const char **key) {
    (void)b, (void)key;
    if (node == 1) {
        assert(index < NACTORS);
        *type = BYML_DICT, *value = 100 + index;
        return true;
    }
    assert(node >= 1100 && node < 1100 + NACTORS);
    unsigned tags = actors[node - 1100].tags;
    for (int i = 0; i < 9; i++) {
        if (!(tags & (1u << i))) continue;
        if (index--) continue;
        *type = BYML_UINT, *value = tag(category_tags[i]);
        return true;
    }
    assert(0);
    return true;
}
const char *byml_get_str(const Byml *b, uint32_t node, const char *key) {
    (void)b;
    assert(node >= 100 && node < 100 + NACTORS);
    return !strcmp(key, "name") ? actors[node - 100].actor : !strcmp(key, "profile") ? actors[node - 100].profile : NULL;
}
int byml_get_int(const Byml *b, uint32_t node, const char *key, int def) {
    (void)b;
    assert(node >= 100 && node < 100 + NACTORS);
    return !strcmp(key, "generalLife") ? 37 : def;
}

static const ActorCatalogEntry *find(const ActorCatalogEntry *entries, int count, const char *actor) {
    for (int i = 0; i < count; i++) if (!strcmp(entries[i].actor, actor)) return &entries[i];
    return NULL;
}

int main(void) {
    ActorCatalogEntry entries[ACTOR_CATALOG_PAGE_MAX], saved;
    ActorCatalogPage page;
    char long_name[272], bounded[256];
    memset(long_name, 'a', 254);
    strcpy(long_name + 254, "\xe4\xb8\xad");
    name_copy(bounded, long_name);
    assert(strlen(bounded) == 254); // keep the Chinese character whole at the fixed-size field boundary
    memset(long_name, 'a', 253);
    strcpy(long_name + 253, "\xf0\x9f\x98\x80");
    name_copy(bounded, long_name);
    assert(strlen(bounded) == 253);
    memset(long_name, 'a', 251);
    strcpy(long_name + 251, "\xf0\x9f\x98\x80");
    name_copy(bounded, long_name);
    assert(strlen(bounded) == 255 && !strcmp(bounded + 251, "\xf0\x9f\x98\x80"));
    Name long_record = {"Synthetic", long_name};
    Names long_names = {.names = &long_record, .count = 1};
    saved = (ActorCatalogEntry){.actor = "Synthetic"};
    entry_name(&saved, &long_names, &long_names, &(Names){0}, &(Names){0}, &(Names){0}, true);
    assert(strlen(saved.name) == 255 && !strcmp(saved.name, saved.original_name));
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
    assert(page.total == 18 && page.count == 4 && page.next == 4 && !strcmp(page.language, "USen"));
    unsigned generation = page.generation;
    saved = entries[0];
    int seen[ACTORCAT_COUNT] = {0}, offset = 0, count = 0;
    do {
        assert(!actor_catalog_page(generation, offset, 3, entries, &page));
        for (int i = 0; i < page.count; i++) { assert(entries[i].category < ACTORCAT_COUNT); seen[entries[i].category]++; }
        offset = page.next;
        count += page.count;
    } while (offset >= 0);
    assert(count == 18);
    for (int i = 0; i <= ACTORCAT_ITEM; i++) assert(seen[i] && actor_catalog_category(i));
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
    assert(!catalogs[0].entries && !catalogs[0].count && !catalogs[0].language[0] && !catalogs[0].tried_ns);
    assert(!strcmp(actor_catalog_page(generation, 0, 4, entries, &page), "catalog changed"));
    assert(!actor_catalog_page(0, 0, 4, entries, &page));
    mounted = false;
    assert(!strcmp(actor_catalog_page(0, 0, 4, entries, &page), "catalog unavailable"));
    assert(!catalogs[0].entries && !page.count && !page.total);

    mounted = mod_active = true;
    language = "USen";
    actor_catalog_reset();
    int metadata_paths = pack_path_reads;
    int metadata_before = reads;
    assert(actor_catalog_native_category("ArcBlade") == ACTORCAT_SWORD);
    assert(actor_catalog_equipment_value("ArcBlade") == 3700);
    int metadata_reads = reads;
    assert(metadata_reads == metadata_before + 1);
    NativeActor *known_actor = native_actors;
    assert(!actor_catalog_equipment_value("AbsentWeapon") && native_actors == known_actor && reads == metadata_reads);
    assert(actor_catalog_native_category("Synthetic_Large") == ACTORCAT_LSWORD);
    assert(actor_catalog_equipment_value("Synthetic_Bow") == 3700);
    assert(!actor_catalog_equipment_value("Synthetic_Unnamed")); // native Important equipment remains protected
    assert(!actor_catalog_equipment_value("Synthetic_Item")); // this card supports equipment only
    assert(reads == metadata_reads && pack_path_reads == metadata_paths);
    assert(actor_catalog_native_category("MeadowBerry") == ACTORCAT_MATERIAL);
    assert(!actor_catalog_equipment_value("MeadowBerry") && pack_path_reads == metadata_paths);
    assert(actor_catalog_mod_equipment_removable("LinkOnlyBlade", 0));
    int checked_packs = pack_file_reads;
    assert(actor_catalog_mod_equipment_removable("LinkOnlyBlade", 0) && checked_packs == pack_file_reads);
    assert(actor_catalog_mod_equipment_removable("LinkOnlyGreatBlade", 0));
    assert(actor_catalog_mod_equipment_removable("LinkOnlyPole", 0));
    assert(actor_catalog_mod_equipment_removable("LinkOnlyBow", 1));
    assert(actor_catalog_mod_equipment_removable("LinkOnlyShield", 3));
    assert(!actor_catalog_mod_equipment_removable("LinkOnlyBow", 0));
    assert(!actor_catalog_mod_equipment_removable("LinkOnlyImportantBlade", 0));
    // Guest lookup failure cannot bypass ActorInfo-only Important or a type
    // mismatch by falling back to an otherwise ordinary sword ActorLink.
    checked_packs = pack_file_reads;
    assert(!actor_catalog_mod_equipment_removable("Synthetic_Unnamed", 0) && checked_packs == pack_file_reads);
    assert(!actor_catalog_mod_equipment_removable("Synthetic_Bow", 0) && checked_packs == pack_file_reads);
    assert(!actor_catalog_mod_equipment_removable("Synthetic_Bow", 1));
    assert(!actor_catalog_mod_equipment_removable("MeadowBerry", 0));
    assert(!actor_catalog_mod_equipment_removable("SilentMechanism", 0));
    assert(!actor_catalog_page_version(2, 0, 0, ACTOR_CATALOG_PAGE_MAX, entries, &page));
    assert(page.total == NACTORS + 3 && !strcmp(page.language, "CNzh"));
    const ActorCatalogEntry *entry = find(entries, page.count, "Synthetic_One");
    assert(entry && entry->name_source == ACTOR_NAME_MOD && entry->mod);
    assert(!strcmp(entry->name, "\xe6\xb5\x8b\xe8\xaf\x95 Replaced Alpha"));
    assert(!strcmp(entry->chinese_name, entry->name));
    assert(!strcmp(entry->original_name, "\xe6\xb5\x8b\xe8\xaf\x95 Alpha"));
    entry = find(entries, page.count, "Synthetic_Large");
    assert(entry && entry->name_source == ACTOR_NAME_GAME && !entry->mod); // an unchanged row in an overridden pack
    assert(find(entries, page.count, "Synthetic_Enemy")->category == ACTORCAT_ENEMY);
    assert(find(entries, page.count, "Synthetic_Boss")->category == ACTORCAT_ENEMY);
    assert(find(entries, page.count, "Synthetic_Prey")->category == ACTORCAT_ANIMAL);
    assert(find(entries, page.count, "Synthetic_Unknown")->category == ACTORCAT_OTHER);
    assert(find(entries, page.count, "Synthetic_Unnamed")->name_source == ACTOR_NAME_ID);
    assert(find(entries, page.count, "RoastedDelight")->category == ACTORCAT_ITEM);
    assert(find(entries, page.count, "PocketFish")->category == ACTORCAT_MATERIAL);
    assert(find(entries, page.count, "Synthetic_Item")->category == ACTORCAT_MATERIAL);
    assert(find(entries, page.count, "ArcBlade")->category == ACTORCAT_SWORD);
    entry = find(entries, page.count, "MoonPearl");
    assert(entry && entry->mod && entry->category == ACTORCAT_MATERIAL && entry->name_source == ACTOR_NAME_ID);
    assert(!strcmp(entry->name, "MoonPearl") && !entry->original_name[0]);
    assert(find(entries, page.count, "MeadowBerry")->category == ACTORCAT_MATERIAL);
    assert(find(entries, page.count, "NobleBoar")->category == ACTORCAT_ANIMAL);
    assert(find(entries, page.count, "SilentMechanism")->category == ACTORCAT_OTHER);
    memset(seen, 0, sizeof seen);
    for (int i = 0; i < page.count; i++) seen[entries[i].category]++;
    for (int i = 0; i < ACTORCAT_COUNT; i++) assert(seen[i] && actor_catalog_category(i));
    generation = page.generation;
    assert(!actor_catalog_page(0, 0, 4, entries, &page));
    assert(!actor_catalog_page_version(2, generation, 0, 4, entries, &page)); // legacy browsing keeps v2 pages valid

    missing_cn = true;
    actor_catalog_reset();
    assert(!actor_catalog_page_version(2, 0, 0, ACTOR_CATALOG_PAGE_MAX, entries, &page));
    entry = find(entries, page.count, "Synthetic_One");
    assert(!strcmp(entry->name, "Replaced Alpha") && !strcmp(entry->original_name, "Alpha"));
    assert(!entry->chinese_name[0]);
    missing_names = true;
    actor_catalog_reset();
    assert(!actor_catalog_page_version(2, 0, 0, ACTOR_CATALOG_PAGE_MAX, entries, &page));
    entry = find(entries, page.count, "Synthetic_One");
    assert(entry->name_source == ACTOR_NAME_ID && !strcmp(entry->name, "Synthetic_One"));

    missing_names = missing_cn = mod_active = false;
    actor_catalog_reset();
    assert(!actor_catalog_mod_equipment_removable("LinkOnlyBlade", 0));
    assert(!actor_catalog_equipment_value("ArcBlade")); // per-boot overlay metadata was discarded
    assert(!actor_catalog_page_version(2, 0, 0, ACTOR_CATALOG_PAGE_MAX, entries, &page));
    assert(page.total == NBASE && !find(entries, page.count, "ArcBlade") && !find(entries, page.count, "MeadowBerry"));
    entry = find(entries, page.count, "Synthetic_One");
    assert(entry->name_source == ACTOR_NAME_GAME && !entry->mod);

    selective_names = true; missing_tw = false; language = "JPja";
    actor_catalog_reset();
    assert(!actor_catalog_page_version(2, 0, 0, ACTOR_CATALOG_PAGE_MAX, entries, &page));
    assert(!strcmp(find(entries, page.count, "Synthetic_One")->chinese_name, "ASCII CNzh Label"));
    assert(!strcmp(find(entries, page.count, "Synthetic_Large")->chinese_name, "繁中 Beta"));
    entry = find(entries, page.count, "Synthetic_Spear");
    assert(!strcmp(entry->name, "日本漢字") && !entry->chinese_name[0]);
    language = "CNzh";
    assert(!actor_catalog_page_version(2, 0, 0, ACTOR_CATALOG_PAGE_MAX, entries, &page));
    assert(!strcmp(find(entries, page.count, "Synthetic_One")->chinese_name, "ASCII CNzh Label"));
    assert(!strcmp(find(entries, page.count, "Synthetic_Large")->chinese_name, "繁中 Beta"));

    actor_catalog_reset();
    int paths_before = pack_path_reads;
    char native_name[256];
    actor_catalog_chinese_name("Synthetic_One", native_name);
    assert(!strcmp(native_name, "ASCII CNzh Label") && !catalogs[1].entries && paths_before == pack_path_reads);
    attempted = reads;
    actor_catalog_chinese_name("Synthetic_Large", native_name);
    assert(!strcmp(native_name, "繁中 Beta") && attempted == reads);
    actor_catalog_chinese_name("Synthetic_Spear", native_name);
    assert(!native_name[0] && attempted == reads); // Japanese kanji never supplies a Chinese notice name.
    missing_cn = true;
    actor_catalog_reset();
    actor_catalog_chinese_name("Synthetic_One", native_name);
    assert(!strcmp(native_name, "繁中 Alpha"));
    missing_tw = true;
    actor_catalog_reset();
    actor_catalog_chinese_name("Synthetic_One", native_name);
    assert(!native_name[0]);
    attempted = reads;
    actor_catalog_chinese_name("Synthetic_One", native_name);
    assert(!native_name[0] && attempted == reads);
    missing_cn = false; now += 1000000000ull;
    actor_catalog_chinese_name("Synthetic_One", native_name);
    assert(!strcmp(native_name, "ASCII CNzh Label"));
    mounted = false;
    actor_catalog_chinese_name("Synthetic_One", native_name);
    assert(!native_name[0] && !chinese_names.names && !traditional_names.names);
    actor_catalog_reset();
    puts("actor catalog: native categories, MOD names, original names, independent locales, ActorLink-only packs, disable, pagination and reboot passed");
    return 0;
}
