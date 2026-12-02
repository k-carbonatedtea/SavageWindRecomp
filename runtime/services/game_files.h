// Host reads of the mounted game. Original reads deliberately ignore mods (e.g. the pouch-add allowlist).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool fs_game_files_open(void);
uint8_t *fs_game_file(const char *path, size_t *out_n);

// The same virtual RomFS bytes and file list the guest sees, including the boot's active overlay layers.
// Returned bytes are malloc'd. is_mod reports a host-file replacement/addition, when non-NULL.
uint8_t *fs_effective_game_file(const char *path, size_t *out_n, bool *is_mod);
// Callback paths are borrowed and valid only during the call. Do not perform another game-file read in fn.
bool fs_effective_game_paths(const char *prefix, const char *suffix,
                             bool (*fn)(void *ctx, const char *path), void *ctx);
