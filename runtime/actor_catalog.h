// The running game's inventory actor names, read from its own RomFS and current text language.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum { ACTORCAT_SWORD, ACTORCAT_LSWORD, ACTORCAT_SPEAR, ACTORCAT_BOW, ACTORCAT_ARROW, ACTORCAT_SHIELD,
       ACTORCAT_ARMOR, ACTORCAT_ITEM, ACTORCAT_COUNT };
enum { ACTOR_CATALOG_PAGE_MAX = 64 };

typedef struct {
    char actor[96], name[256];
    int category;
} ActorCatalogEntry;

typedef struct {
    unsigned generation;
    int total, count, next;  // next is -1 after the last page
    char language[8];       // the game's language folder, e.g. USen or CNzh
} ActorCatalogPage;

// Copies a page into caller-owned entries (space for limit rows). NULL: success; otherwise a short error.
// Start with generation 0, then send the returned generation on later pages. "catalog changed" asks the caller
// to start over. Safe from any host thread; no guest pointers or game text are kept outside the runtime.
const char *actor_catalog_page(unsigned generation, int offset, int limit, ActorCatalogEntry *entries,
                               ActorCatalogPage *page);
const char *actor_catalog_category(int category);

#ifdef __cplusplus
}
#endif
