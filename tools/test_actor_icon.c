#include "actor_icon.h"
#include "actor_catalog.h"
#include "items.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static bool mounted = true;
bool fs_game_files_open(void) { return mounted; }
uint8_t *fs_game_file(const char *path, size_t *size) {
    if (strcmp(path, "UI/PictureBook/Fixture_Chest.jpg")) return NULL;
    *size = 3;
    uint8_t *bytes = malloc(3);
    memcpy(bytes, "a\0b", 3);
    return bytes;
}
unsigned char *items_actor_icon(const char *actor, int *w, int *h) {
    if (strcmp(actor, "Fixture_Icon")) return NULL;
    *w = *h = 1;
    return calloc(4, 1);
}
void actor_catalog_icon_alias(const char *actor, char alias[96]) {
    strcpy(alias, !strcmp(actor, "Fixture_Alias") ? "Fixture_Icon" : "");
}
static void check(const char *actor, const char *header, const char *payload, size_t n) {
    char *reply = NULL;
    size_t size = 0;
    assert(!actor_icon_reply(actor, &reply, &size) && size == strlen(header) + n);
    assert(!memcmp(reply, header, strlen(header)) && !memcmp(reply + strlen(header), payload, n));
    free(reply);
}
int main(void) {
    check("Fixture_Icon", "ICON 1 rgba 1 1 4\n", "\0\0\0\0", 4);
    check("Fixture_Alias", "ICON 1 rgba 1 1 4\n", "\0\0\0\0", 4);
    check("Fixture_Chest", "ICON 1 jpeg 0 0 3\n", "a\0b", 3);
    check("Fixture_Missing", "ICON 1 none 0 0 0\n", "", 0);
    char *reply = NULL;
    size_t n = 0;
    assert(actor_icon_reply("../bad", &reply, &n) && !reply);
    mounted = false;
    assert(actor_icon_reply("Fixture_Icon", &reply, &n) && !reply);
    return 0;
}
