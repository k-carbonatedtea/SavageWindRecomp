// Catalog browsing is separate from giving items: important items, cooked food and armor variants belong here
// even when items.c deliberately leaves them out of the pouch-add list. All data comes from the player's game.
#include "actor_catalog.h"

#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hle.h"
#include "language.h"
#include "platform.h"
#include "services/archive.h"
#include "services/formats.h"
#include "services/game_files.h"

typedef struct { char *actor, *name; } Name;
typedef struct {
    Name *names;
    int count, capacity;
    bool failed;
} Names;

static pthread_mutex_t catalog_lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct {
    ActorCatalogEntry *entries;
    int count;
    unsigned generation;
    char language[8];
    uint64_t tried_ns;
} Catalog;
static Catalog catalogs[2] = {{.generation = 1}, {.generation = 2}};
static unsigned catalog_generation = 2;
static Names chinese_names, traditional_names;
static uint64_t chinese_names_tried;
static bool chinese_names_loaded;

static void names_free(Names *names) {
    for (int i = 0; i < names->count; i++) free(names->names[i].actor), free(names->names[i].name);
    free(names->names);
    *names = (Names){0};
}

static void name_add(void *ctx, const char *label, size_t length, const char *text) {
    Names *names = ctx;
    if (names->failed || length <= 5 || memcmp(label + length - 5, "_Name", 5)) return;
    size_t n = strlen(text);
    while (n && (text[n - 1] == ' ' || (text[n - 1] == 'x' && n > 1 && text[n - 2] == ' '))) n--;
    if (!n) return;
    if (names->count == names->capacity) {
        int capacity = names->capacity ? names->capacity * 2 : 1024;
        Name *next = realloc(names->names, (size_t)capacity * sizeof *next);
        if (!next) { names->failed = true; return; }
        names->names = next;
        names->capacity = capacity;
    }
    char *actor = malloc(length - 4), *name = malloc(n + 1);
    if (!actor || !name) {
        free(actor), free(name);
        names->failed = true;
        return;
    }
    memcpy(actor, label, length - 5), actor[length - 5] = 0;
    memcpy(name, text, n), name[n] = 0;
    names->names[names->count++] = (Name){actor, name};
}

static int name_compare(const void *a, const void *b) {
    return strcmp(((const Name *)a)->actor, ((const Name *)b)->actor);
}

static bool names_read(Names *names, const char *language, bool effective) {
    char path[64], inner[64];
    snprintf(path, sizeof path, "Pack/Bootup_%s.pack", language);
    snprintf(inner, sizeof inner, "Message/Msg_%s.product.ssarc", language);
    size_t pn = 0, mn = 0;
    uint8_t *pack = effective ? fs_effective_game_file(path, &pn, NULL) : fs_game_file(path, &pn), *msg = NULL;
    uint32_t offset, start, end;
    if (pack && sarc_find(pack, pn, inner, &offset, &start, &end) >= 0)
        msg = yaz0_unpack(pack + offset + start, end - start, &mn);
    int nodes = msg ? sarc_count(msg, mn) : -1;
    for (int i = 0; i < nodes && !names->failed; i++) {
        const char *name;
        const uint8_t *data;
        size_t size;
        if (sarc_node(msg, mn, i, &name, &data, &size) && name && !strncmp(name, "ActorType/", 10))
            msbt_each(data, size, name_add, names);
    }
    free(msg), free(pack);
    if (names->failed || !names->count) return false;
    qsort(names->names, (size_t)names->count, sizeof *names->names, name_compare);
    return true;
}

static uint32_t tag(const char *text) {
    uint32_t crc = 0xffffffff;
    for (; *text; text++) {
        crc ^= (uint8_t)*text;
        for (int i = 0; i < 8; i++) crc = crc >> 1 ^ (0xedb88320 & -(crc & 1));
    }
    return ~crc;
}

static bool has_tag(const Byml *b, uint32_t actor, uint32_t tag_value) {
    uint8_t type;
    uint32_t tags, value;
    if (!byml_get(b, actor, "tags", &type, &tags) || type != BYML_DICT) return false;
    for (uint32_t i = 0, n = byml_count(b, tags); i < n; i++)
        if (byml_at(b, tags, i, &type, &value, NULL) && value == tag_value) return true;
    return false;
}

const char *actor_catalog_category(int category) {
    static const char *const names[ACTORCAT_COUNT] = {"sword", "lsword", "spear", "bow", "arrow", "shield", "armor", "item",
                                                   "material", "enemy", "animal", "other"};
    return category >= 0 && category < ACTORCAT_COUNT ? names[category] : NULL;
}

static int category(const Byml *b, uint32_t actor, const char *profile, const char *name) {
    static const struct { const char *profile; int category; } profiles[] = {
        {"WeaponSmallSword", ACTORCAT_SWORD}, {"WeaponLargeSword", ACTORCAT_LSWORD}, {"WeaponSpear", ACTORCAT_SPEAR},
        {"WeaponBow", ACTORCAT_BOW}, {"WeaponShield", ACTORCAT_SHIELD}, {"ArmorHead", ACTORCAT_ARMOR},
        {"ArmorUpper", ACTORCAT_ARMOR}, {"ArmorLower", ACTORCAT_ARMOR}, {"Item", ACTORCAT_ITEM},
    };
    if (!strcmp(profile, "Bullet")) return has_tag(b, actor, tag("Arrow")) ? ACTORCAT_ARROW : -1;
    if (!strcmp(profile, "CapturedActor")) return has_tag(b, actor, tag("CanGetPouch")) ? ACTORCAT_ITEM : -1;
    for (size_t i = 0; i < sizeof profiles / sizeof *profiles; i++) {
        if (strcmp(profile, profiles[i].profile)) continue;
        if (profiles[i].category == ACTORCAT_ITEM && !strncmp(name, "Obj_", 4) && strstr(name, "Arrow")) return ACTORCAT_ARROW;
        return profiles[i].category;
    }
    return -1;
}

static int entry_compare(const void *a, const void *b) {
    const ActorCatalogEntry *x = a, *y = b;
    if (x->category != y->category) return x->category - y->category;
    int c = strcmp(x->name, y->name);
    return c ? c : strcmp(x->actor, y->actor);
}

typedef struct { const char *id; uint32_t node; } ActorRef;
typedef struct { char **items; int count, capacity; } Paths;
typedef struct NativeActor {
    struct NativeActor *next;
    char actor[96];
    int category, equipment_value;
    unsigned tags;
    bool removal_checked, removable;
    int removal_category;
} NativeActor;
static uint8_t *native_data;
static Byml native_byml;
static ActorRef *native_refs;
static int native_count;
static NativeActor *native_actors;
enum { TAG_ARROW = 1, TAG_POUCH = 2, TAG_IMPORTANT = 4, TAG_COOKED = 8, TAG_RUPEE = 16,
       TAG_MATERIAL = 32, TAG_COOK_MATERIAL = 64, TAG_COOK_FISH = 128, TAG_ROAST = 256 };
static const char *const category_tags[] = {
    "Arrow", "CanGetPouch", "Important", "CookResult", "Rupee", "Material", "CookMaterial", "CookFish", "RoastItem"
};

static unsigned actor_tags(const Byml *b, uint32_t node) {
    unsigned bits = 0;
    for (size_t i = 0; i < sizeof category_tags / sizeof *category_tags; i++)
        if (has_tag(b, node, tag(category_tags[i]))) bits |= 1u << i;
    return bits;
}

static int native_category(const char *profile, unsigned tags) {
    static const struct { const char *profile; int category; } profiles[] = {
        {"WeaponSmallSword", ACTORCAT_SWORD}, {"WeaponLargeSword", ACTORCAT_LSWORD}, {"WeaponSpear", ACTORCAT_SPEAR},
        {"WeaponBow", ACTORCAT_BOW}, {"WeaponShield", ACTORCAT_SHIELD}, {"ArmorHead", ACTORCAT_ARMOR},
        {"ArmorUpper", ACTORCAT_ARMOR}, {"ArmorLower", ACTORCAT_ARMOR},
        {"Enemy", ACTORCAT_ENEMY}, {"EnemySwarm", ACTORCAT_ENEMY}, {"GiantEnemy", ACTORCAT_ENEMY},
        {"GelEnemy", ACTORCAT_ENEMY}, {"Guardian", ACTORCAT_ENEMY}, {"SiteBoss", ACTORCAT_ENEMY},
        {"Sandworm", ACTORCAT_ENEMY}, {"LastBoss", ACTORCAT_ENEMY},
        {"Prey", ACTORCAT_ANIMAL}, {"Horse", ACTORCAT_ANIMAL}, {"Swarm", ACTORCAT_ANIMAL},
        {"Dragon", ACTORCAT_ANIMAL}, {"WolfLink", ACTORCAT_ANIMAL}, {"Animal", ACTORCAT_ANIMAL},
        {"PlayerItem", ACTORCAT_ITEM}, {"CookResult", ACTORCAT_ITEM},
    };
    if (!profile) return ACTORCAT_OTHER;
    for (size_t i = 0; i < sizeof profiles / sizeof *profiles; i++)
        if (!strcmp(profile, profiles[i].profile)) return profiles[i].category;
    if (tags & TAG_ARROW) return ACTORCAT_ARROW;
    if (!strcmp(profile, "Item") || !strcmp(profile, "CapturedActor")) {
        if ((tags & TAG_POUCH) && (tags & (TAG_MATERIAL | TAG_COOK_MATERIAL | TAG_COOK_FISH)) &&
            !(tags & (TAG_IMPORTANT | TAG_COOKED | TAG_RUPEE | TAG_ROAST))) return ACTORCAT_MATERIAL;
        return !strcmp(profile, "CapturedActor") ? ACTORCAT_ANIMAL : ACTORCAT_ITEM;
    }
    return ACTORCAT_OTHER;
}

static const char *name_find(const Names *names, const char *id) {
    Name key = {(char *)id, NULL};
    Name *found = bsearch(&key, names->names, (size_t)names->count, sizeof *names->names, name_compare);
    return found ? found->name : NULL;
}

static int ref_compare(const void *a, const void *b) {
    return strcmp(((const ActorRef *)a)->id, ((const ActorRef *)b)->id);
}

static ActorRef *actor_refs(const Byml *b, uint32_t actors, int *count) {
    uint32_t n = byml_count(b, actors);
    if (n > INT_MAX) return NULL;
    ActorRef *refs = calloc(n ? n : 1, sizeof *refs);
    if (!refs) return NULL;
    *count = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t type;
        uint32_t node;
        if (!byml_at(b, actors, i, &type, &node, NULL) || type != BYML_DICT) continue;
        const char *id = byml_get_str(b, node, "name");
        if (id && *id && strlen(id) < sizeof ((ActorCatalogEntry *)0)->actor)
            refs[(*count)++] = (ActorRef){id, node};
    }
    qsort(refs, (size_t)*count, sizeof *refs, ref_compare);
    return refs;
}

static const ActorRef *ref_find(const ActorRef *refs, int count, const char *id) {
    ActorRef key = {id, 0};
    return bsearch(&key, refs, (size_t)count, sizeof *refs, ref_compare);
}

static bool path_add(void *ctx, const char *path) {
    Paths *paths = ctx;
    if (paths->count == paths->capacity) {
        int capacity = paths->capacity ? paths->capacity * 2 : 256;
        char **next = realloc(paths->items, (size_t)capacity * sizeof *next);
        if (!next) return false;
        paths->items = next;
        paths->capacity = capacity;
    }
    char *copy = strdup(path);
    if (!copy) return false;
    paths->items[paths->count++] = copy;
    return true;
}

static uint16_t aamp_u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t aamp_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

// ActorLink's ProfileUser and string-valued Tags are native metadata even for actors absent from ActorInfo.
static void link_list(const uint8_t *data, size_t n, size_t list, int depth, char profile[96], unsigned *tags) {
    if (depth > 8 || list > n || n - list < 12) return;
    size_t objects = list + (size_t)aamp_u16(data + list + 8) * 4;
    uint16_t on = aamp_u16(data + list + 10);
    for (unsigned i = 0; i < on; i++) {
        size_t object = objects + i * 8;
        if (object > n || n - object < 8) return;
        bool tag_object = aamp_u32(data + object) == tag("Tags");
        size_t params = object + (size_t)aamp_u16(data + object + 4) * 4;
        uint16_t pn = aamp_u16(data + object + 6);
        for (unsigned j = 0; j < pn; j++) {
            size_t param = params + j * 8;
            if (param > n || n - param < 8) return;
            uint32_t word = aamp_u32(data + param + 4), type = word >> 24;
            if (type != 7 && type != 8 && type != 15 && type != 20) continue;
            size_t at = param + (size_t)(word & 0xffffff) * 4;
            if (at >= n) continue;
            size_t max = type == 7 ? 32 : type == 8 ? 64 : type == 15 ? 256 : n - at;
            if (max > n - at) max = n - at;
            const char *value = (const char *)data + at;
            const char *end = memchr(value, 0, max);
            if (!end) continue;
            if (aamp_u32(data + param) == tag("ProfileUser") && (size_t)(end - value) < 96)
                snprintf(profile, 96, "%s", value);
            if (tag_object) {
                for (size_t k = 0; k < sizeof category_tags / sizeof *category_tags; k++)
                    if (!strcmp(value, category_tags[k])) *tags |= 1u << k;
            }
        }
    }
    size_t lists = list + (size_t)aamp_u16(data + list + 4) * 4;
    uint16_t ln = aamp_u16(data + list + 6);
    for (unsigned i = 0; i < ln; i++) link_list(data, n, lists + i * 12, depth + 1, profile, tags);
}

static int pack_category(const char *path, const char *id, bool *mod, unsigned *out_tags) {
    size_t zn = 0, n = 0;
    uint8_t *z = fs_effective_game_file(path, &zn, mod), *data = z ? yaz0_unpack(z, zn, &n) : NULL;
    free(z);
    char link[160], profile[96] = {0};
    snprintf(link, sizeof link, "Actor/ActorLink/%s.bxml", id);
    uint32_t off, start, end;
    unsigned tags = 0;
    int result = -1;
    if (data && sarc_find(data, n, link, &off, &start, &end) >= 0) {
        const uint8_t *aamp = data + off + start;
        size_t an = end - start;
        if (an >= 0x30 && !memcmp(aamp, "AAMP", 4) && aamp_u32(aamp + 4) == 2) {
            link_list(aamp, an, 0x30ull + aamp_u32(aamp + 0x14), 0, profile, &tags);
            if (profile[0] || tags) result = native_category(profile, tags);
        }
    }
    free(data);
    if (out_tags) *out_tags = tags;
    return result;
}

static NativeActor *native_actor(const char *actor, bool allow_pack) {
    if (!actor || !*actor || strlen(actor) >= sizeof ((NativeActor *)0)->actor || !fs_game_files_open()) return NULL;
    for (NativeActor *found = native_actors; found; found = found->next)
        if (!strcmp(found->actor, actor)) return found;
    if (!native_data) {
        size_t zn = 0, n = 0;
        uint8_t *z = fs_effective_game_file("Actor/ActorInfo.product.sbyml", &zn, NULL);
        uint8_t *data = z ? yaz0_unpack(z, zn, &n) : NULL;
        free(z);
        Byml b;
        uint8_t type;
        uint32_t actors;
        int count = 0;
        ActorRef *refs = NULL;
        if (byml_open(&b, data, n) && byml_get(&b, b.root, "Actors", &type, &actors) && type == BYML_ARRAY)
            refs = actor_refs(&b, actors, &count);
        if (!refs) { free(data); return NULL; }
        native_data = data, native_byml = b, native_refs = refs, native_count = count;
    }
    const ActorRef *ref = ref_find(native_refs, native_count, actor);
    if (!ref && !allow_pack) return NULL;
    int category, equipment_value = 0;
    unsigned tags = 0;
    bool mod = false;
    if (ref) {
        tags = actor_tags(&native_byml, ref->node);
        category = native_category(byml_get_str(&native_byml, ref->node, "profile"), tags);
        int life = byml_get_int(&native_byml, ref->node, "generalLife", 0);
        bool equipment = category == ACTORCAT_SWORD || category == ACTORCAT_LSWORD ||
            category == ACTORCAT_SPEAR || category == ACTORCAT_BOW || category == ACTORCAT_SHIELD;
        if (equipment && (tags & TAG_POUCH) && !(tags & (TAG_IMPORTANT | TAG_COOKED | TAG_RUPEE)) &&
            strcmp(actor, "Weapon_Sword_070") && strcmp(actor, "Weapon_Sword_502") && life > 0 && life <= INT_MAX / 100)
            equipment_value = life * 100;
    } else {
        char path[160];
        snprintf(path, sizeof path, "Actor/Pack/%s.sbactorpack", actor);
        category = pack_category(path, actor, &mod, &tags);
        if (category < 0) return NULL;
    }
    NativeActor *entry = calloc(1, sizeof *entry);
    if (!entry) return NULL;
    strcpy(entry->actor, actor);
    entry->category = category, entry->equipment_value = equipment_value;
    entry->tags = tags;
    entry->removal_checked = !ref, entry->removal_category = category;
    entry->removable = !ref && mod && !(tags & TAG_IMPORTANT);
    entry->next = native_actors;
    native_actors = entry;
    return entry;
}

int actor_catalog_native_category(const char *actor) {
    pthread_mutex_lock(&catalog_lock);
    const NativeActor *entry = native_actor(actor, true);
    int result = entry ? entry->category : -1;
    pthread_mutex_unlock(&catalog_lock);
    return result;
}

int actor_catalog_equipment_value(const char *actor) {
    pthread_mutex_lock(&catalog_lock);
    const NativeActor *entry = native_actor(actor, false);
    int result = entry ? entry->equipment_value : 0;
    pthread_mutex_unlock(&catalog_lock);
    return result;
}

static bool equipment_type_matches(int category, int type) {
    return type == 0 ? category == ACTORCAT_SWORD || category == ACTORCAT_LSWORD || category == ACTORCAT_SPEAR :
        type == 1 ? category == ACTORCAT_BOW : type == 3 && category == ACTORCAT_SHIELD;
}

bool actor_catalog_mod_equipment_removable(const char *actor, int type) {
    pthread_mutex_lock(&catalog_lock);
    NativeActor *entry = native_actor(actor, true);
    // A failed guest hash lookup must not bypass Important metadata that is
    // still present by name in the effective ActorInfo file.
    bool allowed = entry && !(entry->tags & TAG_IMPORTANT) && equipment_type_matches(entry->category, type);
    if (allowed && !entry->removal_checked) {
        char path[160];
        snprintf(path, sizeof path, "Actor/Pack/%s.sbactorpack", actor);
        bool mod = false;
        unsigned tags = 0;
        entry->removal_category = pack_category(path, actor, &mod, &tags);
        entry->removable = mod && !(tags & TAG_IMPORTANT);
        entry->removal_checked = true;
    }
    allowed = allowed && entry->removable && equipment_type_matches(entry->removal_category, type);
    pthread_mutex_unlock(&catalog_lock);
    return allowed;
}

static void name_copy(char out[256], const char *text) {
    size_t n = strlen(text);
    if (n > 255) {
        n = 255;
        while (n && ((uint8_t)text[n] & 0xc0) == 0x80) n--;
    }
    memcpy(out, text, n), out[n] = 0;
}

static void entry_name(ActorCatalogEntry *entry, const Names *preferred, const Names *base_preferred,
                        const Names *fallback, const Names *base_fallback, const Names *traditional, bool chinese) {
    const char *name = name_find(preferred, entry->actor), *base = name_find(base_preferred, entry->actor);
    const char *zh = chinese ? name : NULL;
    if (chinese && !zh) zh = name_find(traditional, entry->actor);
    if (zh) name_copy(entry->chinese_name, zh);
    if (!name) name = name_find(fallback, entry->actor), base = name_find(base_fallback, entry->actor);
    name_copy(entry->name, name ? name : entry->actor);
    if (base) name_copy(entry->original_name, base);
    entry->name_source = !name ? ACTOR_NAME_ID : !base || strcmp(name, base) ? ACTOR_NAME_MOD : ACTOR_NAME_GAME;
}

static bool same_text(const char *a, const char *b) { return !strcmp(a ? a : "", b ? b : ""); }

static bool catalog_read(Catalog *catalog, const char *language, int version) {
    bool modern = version == 2;
    size_t zn = 0, n = 0, bzn = 0, bn = 0;
    uint8_t *z = modern ? fs_effective_game_file("Actor/ActorInfo.product.sbyml", &zn, NULL)
                        : fs_game_file("Actor/ActorInfo.product.sbyml", &zn);
    uint8_t *data = z ? yaz0_unpack(z, zn, &n) : NULL;
    free(z);
    uint8_t *bz = modern ? fs_game_file("Actor/ActorInfo.product.sbyml", &bzn) : NULL;
    uint8_t *base = bz ? yaz0_unpack(bz, bzn, &bn) : NULL;
    free(bz);
    Byml b, bb;
    uint8_t type;
    uint32_t actors, base_actors;
    Names preferred = {0}, base_preferred = {0}, fallback = {0}, base_fallback = {0}, traditional = {0};
    ActorCatalogEntry *entries = NULL;
    ActorRef *refs = NULL, *base_refs = NULL;
    Paths paths = {0};
    int count = 0, total = 0, base_count = 0;
    bool ok = false;
    if (!byml_open(&b, data, n) || !byml_get(&b, b.root, "Actors", &type, &actors) || type != BYML_ARRAY) goto done;
    refs = actor_refs(&b, actors, &total);
    if (!refs) goto done;
    if (modern && byml_open(&bb, base, bn) && byml_get(&bb, bb.root, "Actors", &type, &base_actors) && type == BYML_ARRAY) {
        base_refs = actor_refs(&bb, base_actors, &base_count);
        if (!base_refs) goto done;
    }
    const char *preferred_language = modern ? "CNzh" : language;
    bool named = names_read(&preferred, preferred_language, modern);
    if (!modern && !named) goto done;
    if (modern) {
        names_read(&traditional, "TWzh", true);
        names_read(&base_preferred, preferred_language, false);
        if (strcmp(language, preferred_language)) {
            names_read(&fallback, language, true);
            names_read(&base_fallback, language, false);
        }
        if (!fs_effective_game_paths("Actor/Pack/", ".sbactorpack", path_add, &paths)) goto done;
    }
    if (preferred.failed || base_preferred.failed || fallback.failed || base_fallback.failed || traditional.failed ||
        paths.count > INT_MAX - total)
        goto done;
    entries = calloc(total + paths.count ? (size_t)(total + paths.count) : 1, sizeof *entries);
    if (!entries) goto done;
    for (int i = 0; i < total; i++) {
        const char *id = refs[i].id, *profile = byml_get_str(&b, refs[i].node, "profile");
        if (i && !strcmp(id, refs[i - 1].id)) continue;
        if (!modern && !profile) continue;
        int cat = modern ? native_category(profile, actor_tags(&b, refs[i].node)) : category(&b, refs[i].node, profile, id);
        if (cat < 0 || (!modern && !name_find(&preferred, id))) continue;
        ActorCatalogEntry *entry = &entries[count++];
        snprintf(entry->actor, sizeof entry->actor, "%s", id);
        entry->category = cat;
        entry_name(entry, &preferred, &base_preferred, &fallback, &base_fallback, &traditional, modern);
        const char *alias = byml_get_str(&b, refs[i].node, "itemUseIconActorName");
        if (alias && strlen(alias) < sizeof entry->icon_actor) strcpy(entry->icon_actor, alias);
        if (modern) {
            const ActorRef *original = ref_find(base_refs, base_count, id);
            entry->mod = !original || !same_text(profile, byml_get_str(&bb, original->node, "profile")) ||
                actor_tags(&b, refs[i].node) != actor_tags(&bb, original->node) ||
                !same_text(alias, byml_get_str(&bb, original->node, "itemUseIconActorName")) || entry->name_source == ACTOR_NAME_MOD;
        }
    }
    for (int i = 0; i < paths.count; i++) {
        const char *path = paths.items[i], *filename = path + strlen("Actor/Pack/");
        size_t length = strlen(filename) - strlen(".sbactorpack");
        if (!length || length >= sizeof entries[0].actor || memchr(filename, '/', length)) continue;
        char id[96];
        memcpy(id, filename, length), id[length] = 0;
        if (ref_find(refs, total, id)) continue;
        ActorCatalogEntry *entry = &entries[count++];
        strcpy(entry->actor, id);
        entry->category = pack_category(path, id, &entry->mod, NULL);
        if (entry->category < 0) entry->category = ACTORCAT_OTHER;
        entry_name(entry, &preferred, &base_preferred, &fallback, &base_fallback, &traditional, true);
    }
    qsort(entries, (size_t)count, sizeof *entries, entry_compare);
    free(catalog->entries);
    catalog->entries = entries;
    catalog->count = count;
    snprintf(catalog->language, sizeof catalog->language, "%s", language);
    catalog->generation = ++catalog_generation;
    if (!catalog_generation) catalog->generation = ++catalog_generation;
    entries = NULL;
    ok = true;
done:
    for (int i = 0; i < paths.count; i++) free(paths.items[i]);
    free(paths.items), free(refs), free(base_refs), free(entries), free(data), free(base);
    names_free(&preferred), names_free(&base_preferred), names_free(&fallback), names_free(&base_fallback);
    names_free(&traditional);
    return ok;
}

static void catalog_clear(Catalog *catalog) {
    free(catalog->entries);
    *catalog = (Catalog){.generation = ++catalog_generation};
    if (!catalog_generation) catalog->generation = ++catalog_generation;
}

RT_ON_RESET(actor_catalog_reset) {
    pthread_mutex_lock(&catalog_lock);
    for (int i = 0; i < 2; i++) catalog_clear(&catalogs[i]);
    names_free(&chinese_names);
    names_free(&traditional_names);
    chinese_names_tried = 0;
    chinese_names_loaded = false;
    while (native_actors) {
        NativeActor *next = native_actors->next;
        free(native_actors);
        native_actors = next;
    }
    free(native_refs), free(native_data);
    native_refs = NULL, native_data = NULL;
    native_count = 0;
    native_byml = (Byml){0};
    pthread_mutex_unlock(&catalog_lock);
}

void actor_catalog_chinese_name(const char *actor, char name[256]) {
    name[0] = 0;
    if (!actor || !*actor) return;
    pthread_mutex_lock(&catalog_lock);
    if (!fs_game_files_open()) {
        names_free(&chinese_names);
        names_free(&traditional_names);
        chinese_names_tried = 0;
        chinese_names_loaded = false;
    } else {
        uint64_t now = plat_now_ns();
        if (!chinese_names_loaded && (!chinese_names_tried || now - chinese_names_tried >= 1000000000ull)) {
            chinese_names_tried = now;
            names_free(&chinese_names);
            names_free(&traditional_names);
            bool simplified = names_read(&chinese_names, "CNzh", true);
            bool traditional = names_read(&traditional_names, "TWzh", true);
            if (!simplified) names_free(&chinese_names);
            if (!traditional) names_free(&traditional_names);
            chinese_names_loaded = simplified || traditional;
        }
        const char *text = chinese_names_loaded ? name_find(&chinese_names, actor) : NULL;
        if (!text && chinese_names_loaded) text = name_find(&traditional_names, actor);
        if (text) name_copy(name, text);
    }
    pthread_mutex_unlock(&catalog_lock);
}

void actor_catalog_icon_alias(const char *actor, char alias[96]) {
    ActorCatalogEntry first;
    ActorCatalogPage page;
    alias[0] = 0;
    if (actor_catalog_page_version(2, 0, 0, 1, &first, &page)) return;
    pthread_mutex_lock(&catalog_lock);
    for (int i = 0; i < catalogs[1].count; i++)
        if (!strcmp(actor, catalogs[1].entries[i].actor)) {
            strcpy(alias, catalogs[1].entries[i].icon_actor);
            break;
        }
    pthread_mutex_unlock(&catalog_lock);
}

const char *actor_catalog_page(unsigned generation, int offset, int limit, ActorCatalogEntry *entries,
                               ActorCatalogPage *page) {
    return actor_catalog_page_version(1, generation, offset, limit, entries, page);
}

const char *actor_catalog_page_version(int version, unsigned generation, int offset, int limit,
                                      ActorCatalogEntry *entries, ActorCatalogPage *page) {
    if (version < 1 || version > 2 || !page || !entries || offset < 0 || limit < 1 || limit > ACTOR_CATALOG_PAGE_MAX)
        return "invalid catalog page";
    *page = (ActorCatalogPage){.next = -1};
    pthread_mutex_lock(&catalog_lock);
    Catalog *catalog = &catalogs[version - 1];
    const char *error = NULL;
    const char *language = language_text_folder();
    if ((catalog->entries && strcmp(catalog->language, language)) || !fs_game_files_open()) catalog_clear(catalog);
    if (!catalog->entries && fs_game_files_open()) {
        uint64_t now = plat_now_ns();
        if (!catalog->tried_ns || now - catalog->tried_ns >= 1000000000ull) {
            catalog->tried_ns = now;
            catalog_read(catalog, language, version);
        }
    }
    page->generation = catalog->generation;
    page->total = catalog->count;
    snprintf(page->language, sizeof page->language, "%s", version == 2 ? "CNzh" : language);
    if (!catalog->entries) error = "catalog unavailable";
    else if (generation && generation != catalog->generation) error = "catalog changed";
    else if (offset > catalog->count) error = "invalid catalog offset";
    else {
        int count = catalog->count - offset;
        if (count > limit) count = limit;
        memcpy(entries, catalog->entries + offset, (size_t)count * sizeof *entries);
        page->count = count;
        if (offset + count < catalog->count) page->next = offset + count;
    }
    pthread_mutex_unlock(&catalog_lock);
    return error;
}
