#ifndef TJE_ASSETS_H
#define TJE_ASSETS_H

#include "rom.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef void (*TjeProgressFn)(float fraction, const char *stage, void *userdata);

typedef struct TjeAssetPack {
    bool ready;
    bool from_cache;
    int rev_index;
    char sha1[41];
    char pak_path[1024];
    uint32_t unit_count;
    uint32_t total_bytes;
} TjeAssetPack;

bool tje_assets_prepare(const char *rom_path, const TjeRomInfo *rom,
                        const char *cache_root, TjeAssetPack *out,
                        TjeProgressFn progress, void *userdata,
                        char *err, size_t errlen);

#endif
