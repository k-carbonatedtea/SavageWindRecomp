#include "actor_icon.h"
#include "actor_catalog.h"
#include "actor_id.h"
#include "items.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t *fs_game_file(const char *path, size_t *out_n);
bool fs_game_files_open(void);

const char *actor_icon_reply(const char *actor, char **out, size_t *length) {
    if (!actor_id_valid(actor)) return "invalid icon Actor ID";
    if (!fs_game_files_open()) return "game files unavailable";
    int w = 0, h = 0;
    const char *format = "rgba";
    size_t size = 0;
    char alias[96];
    actor_catalog_icon_alias(actor, alias);
    unsigned char *pixels = actor_id_valid(alias) && strcmp(alias, actor) && strcmp(alias, "Dummy")
        ? items_actor_icon(alias, &w, &h) : NULL;
    if (!pixels) pixels = items_actor_icon(actor, &w, &h);
    if (pixels) size = (size_t)w * h * 4;
    else {
        char path[128];
        snprintf(path, sizeof path, "UI/PictureBook/%s.jpg", actor);
        pixels = fs_game_file(path, &size);
        format = pixels ? "jpeg" : "none";
    }
    if (size > 2 * 1024 * 1024) { free(pixels); return "icon exceeds 2 MiB"; }
    char header[96];
    int n = snprintf(header, sizeof header, "ICON 1 %s %d %d %zu\n", format, w, h, size);
    char *reply = malloc((size_t)n + size);
    if (!reply) { free(pixels); return "out of memory"; }
    memcpy(reply, header, (size_t)n);
    if (size) memcpy(reply + n, pixels, size);
    free(pixels);
    *out = reply;
    *length = (size_t)n + size;
    return NULL;
}
