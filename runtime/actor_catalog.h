// Browsable actor metadata from the player's game. Version 2 includes the mounted MOD layers.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { ACTORCAT_SWORD, ACTORCAT_LSWORD, ACTORCAT_SPEAR, ACTORCAT_BOW, ACTORCAT_ARROW, ACTORCAT_SHIELD,
       ACTORCAT_ARMOR, ACTORCAT_ITEM, ACTORCAT_MATERIAL, ACTORCAT_ENEMY, ACTORCAT_ANIMAL, ACTORCAT_OTHER, ACTORCAT_COUNT };
enum { ACTOR_CATALOG_PAGE_MAX = 64 };
enum { ACTOR_NAME_ID, ACTOR_NAME_GAME, ACTOR_NAME_MOD };

typedef struct {
    char actor[96], name[256];
    int category;
    char icon_actor[96];
    char original_name[256];
    char chinese_name[256]; // effective CNzh, then TWzh label; empty when neither supplies a name
    int name_source;
    bool mod;
} ActorCatalogEntry;

typedef struct {
    unsigned generation;
    int total, count, next;  // next is -1 after the last page
    char language[8];       // v1: current game language; v2: CNzh preferred, then current game language per actor
} ActorCatalogPage;

// Copies a page into caller-owned entries (space for limit rows). NULL: success; otherwise a short error.
// Start with generation 0, then send the returned generation on later pages. "catalog changed" asks the caller
// to start over. Safe from any host thread; no guest pointers or game text are kept outside the runtime.
const char *actor_catalog_page(unsigned generation, int offset, int limit, ActorCatalogEntry *entries,
                               ActorCatalogPage *page);
// v1 preserves the original eight inventory categories and original game text. v2 browses all effective actors.
const char *actor_catalog_page_version(int version, unsigned generation, int offset, int limit,
                                      ActorCatalogEntry *entries, ActorCatalogPage *page);
const char *actor_catalog_category(int category);
void actor_catalog_icon_alias(const char *actor, char alias[96]);
// Caller-owned CNzh, then TWzh name, or empty. Reads only the host's text archives and caches them for this boot.
void actor_catalog_chinese_name(const char *actor, char name[256]);
// Cached effective ActorInfo/ActorLink metadata, independent of localized browsing.
int actor_catalog_native_category(const char *actor); // -1 when the mounted metadata is unavailable
int actor_catalog_equipment_value(const char *actor); // durability * 100; 0 when native add is unsupported
// Guest ActorInfo-missing deletion fallback: matching MOD ActorLink; effective ActorInfo/ActorLink protections remain.
bool actor_catalog_mod_equipment_removable(const char *actor, int type);

#ifdef __cplusplus
}
#endif
