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

uint8_t *fs_game_file(const char *path, size_t *out_n);
bool fs_game_files_open(void);

typedef struct { char *actor, *name; } Name;
typedef struct {
    Name *names;
    int count, capacity;
    bool failed;
} Names;

static pthread_mutex_t catalog_lock = PTHREAD_MUTEX_INITIALIZER;
static ActorCatalogEntry *catalog;
static int catalog_count;
static unsigned catalog_generation = 1;
static char catalog_language[8];
static uint64_t tried_ns;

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

static bool names_read(Names *names, const char *language) {
    char path[64], inner[64];
    snprintf(path, sizeof path, "Pack/Bootup_%s.pack", language);
    snprintf(inner, sizeof inner, "Message/Msg_%s.product.ssarc", language);
    size_t pn = 0, mn = 0;
    uint8_t *pack = fs_game_file(path, &pn), *msg = NULL;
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
    static const char *const names[ACTORCAT_COUNT] = {"sword", "lsword", "spear", "bow", "arrow", "shield", "armor", "item"};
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

static bool catalog_read(const char *language) {
    size_t zn = 0, n = 0;
    uint8_t *z = fs_game_file("Actor/ActorInfo.product.sbyml", &zn), *data = z ? yaz0_unpack(z, zn, &n) : NULL;
    free(z);
    Byml b;
    uint8_t type;
    uint32_t actors;
    Names names = {0};
    ActorCatalogEntry *entries = NULL;
    int count = 0;
    bool ok = false;
    if (!byml_open(&b, data, n) || !byml_get(&b, b.root, "Actors", &type, &actors) || type != BYML_ARRAY) goto done;
    uint32_t total = byml_count(&b, actors);
    if (total > INT_MAX || !names_read(&names, language)) goto done;
    entries = calloc(total ? (size_t)total : 1, sizeof *entries);
    if (!entries) goto done;
    for (uint32_t i = 0; i < total; i++) {
        uint32_t actor;
        if (!byml_at(&b, actors, i, &type, &actor, NULL) || type != BYML_DICT) continue;
        const char *id = byml_get_str(&b, actor, "name"), *profile = byml_get_str(&b, actor, "profile");
        if (!id || !profile || strlen(id) >= sizeof entries[0].actor) continue;
        int cat = category(&b, actor, profile, id);
        if (cat < 0) continue;
        Name key = {(char *)id, NULL};
        Name *name = bsearch(&key, names.names, (size_t)names.count, sizeof *names.names, name_compare);
        if (!name) continue;
        ActorCatalogEntry *entry = &entries[count++];
        snprintf(entry->actor, sizeof entry->actor, "%s", id);
        snprintf(entry->name, sizeof entry->name, "%s", name->name);
        entry->category = cat;
    }
    qsort(entries, (size_t)count, sizeof *entries, entry_compare);
    free(catalog);
    catalog = entries;
    catalog_count = count;
    snprintf(catalog_language, sizeof catalog_language, "%s", language);
    catalog_generation++;
    if (!catalog_generation) catalog_generation++;
    entries = NULL;
    ok = true;
done:
    free(entries), free(data);
    names_free(&names);
    return ok;
}

static void catalog_clear(void) {
    free(catalog);
    catalog = NULL;
    catalog_count = 0;
    catalog_language[0] = 0;
    tried_ns = 0;
    catalog_generation++;
    if (!catalog_generation) catalog_generation++;
}

RT_ON_RESET(actor_catalog_reset) {
    pthread_mutex_lock(&catalog_lock);
    catalog_clear();
    pthread_mutex_unlock(&catalog_lock);
}

const char *actor_catalog_page(unsigned generation, int offset, int limit, ActorCatalogEntry *entries,
                               ActorCatalogPage *page) {
    if (!page || !entries || offset < 0 || limit < 1 || limit > ACTOR_CATALOG_PAGE_MAX) return "invalid catalog page";
    *page = (ActorCatalogPage){.next = -1};
    pthread_mutex_lock(&catalog_lock);
    const char *error = NULL;
    const char *language = language_text_folder();
    if ((catalog && strcmp(catalog_language, language)) || !fs_game_files_open()) catalog_clear();
    if (!catalog && fs_game_files_open()) {
        uint64_t now = plat_now_ns();
        if (!tried_ns || now - tried_ns >= 1000000000ull) {
            tried_ns = now;
            catalog_read(language);
        }
    }
    page->generation = catalog_generation;
    page->total = catalog_count;
    snprintf(page->language, sizeof page->language, "%s", catalog ? catalog_language : language);
    if (!catalog) error = "catalog unavailable";
    else if (generation && generation != catalog_generation) error = "catalog changed";
    else if (offset > catalog_count) error = "invalid catalog offset";
    else {
        int count = catalog_count - offset;
        if (count > limit) count = limit;
        memcpy(entries, catalog + offset, (size_t)count * sizeof *entries);
        page->count = count;
        if (offset + count < catalog_count) page->next = offset + count;
    }
    pthread_mutex_unlock(&catalog_lock);
    return error;
}
