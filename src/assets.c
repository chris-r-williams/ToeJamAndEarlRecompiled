#include "assets.h"
#include "generated/tje_decomp_data.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAK_MAGIC "TJEAPAK1"
#define PAK_VERSION 1u
#define PAK_HEADER_SIZE 64u
#define PAK_RECORD_SIZE 72u
#define PAK_NAME_LEN 56u

typedef struct {
    char name[PAK_NAME_LEN];
    uint32_t address;
    uint32_t size;
    uint32_t offset;
    uint32_t kind;
} PakRecord;

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool pak_is_valid(const char *path, const TjeRomInfo *rom)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    uint8_t hdr[PAK_HEADER_SIZE];
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        fclose(f);
        return false;
    }
    fclose(f);
    if (memcmp(hdr, PAK_MAGIC, 8) != 0)
        return false;
    if (get_u32(hdr + 8) != PAK_VERSION)
        return false;
    if ((int)get_u32(hdr + 12) != rom->rev_index)
        return false;
    if (memcmp(hdr + 16, rom->sha1, 40) != 0)
        return false;
    const TjeRomRevision *rev = &tje_rom_revisions[rom->rev_index];
    if (get_u32(hdr + 56) != rev->unit_count)
        return false;
    return true;
}

bool tje_assets_prepare(const char *rom_path, const TjeRomInfo *rom,
                        const char *cache_root, TjeAssetPack *out,
                        TjeProgressFn progress, void *userdata,
                        char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    out->rev_index = rom->rev_index;
    snprintf(out->sha1, sizeof(out->sha1), "%s", rom->sha1);

    if (progress) progress(0.02f, "Checking asset cache", userdata);

    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/assets", cache_root);
    SDL_CreateDirectory(dir);
    char shortsha[17];
    memcpy(shortsha, rom->sha1, 16);
    shortsha[16] = 0;
    snprintf(out->pak_path, sizeof(out->pak_path), "%s/assets_%s_%s.pak",
             dir, rom->rev_id, shortsha);

    const TjeRomRevision *rev = &tje_rom_revisions[rom->rev_index];
    if (pak_is_valid(out->pak_path, rom)) {
        out->ready = true;
        out->from_cache = true;
        out->unit_count = rev->unit_count;
        out->total_bytes = 0;
        for (uint32_t i = 0; i < rev->unit_count; ++i)
            out->total_bytes += rev->units[i].size;
        if (progress) progress(1.0f, "Assets ready (cached)", userdata);
        return true;
    }

    uint8_t *romdata = NULL;
    size_t romsize = 0;
    if (!tje_rom_read_file(rom_path, &romdata, &romsize, err, errlen))
        return false;
    if (romsize < TJE_ROM_SIZE) {
        free(romdata);
        if (err && errlen) snprintf(err, errlen, "ROM is smaller than 1 MiB");
        return false;
    }

    char tmp_path[1100];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", out->pak_path);
    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        free(romdata);
        if (err && errlen) snprintf(err, errlen, "Cannot create asset cache: %s", tmp_path);
        return false;
    }

    uint8_t hdr[PAK_HEADER_SIZE];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, PAK_MAGIC, 8);
    put_u32(hdr + 8, PAK_VERSION);
    put_u32(hdr + 12, (uint32_t)rom->rev_index);
    memcpy(hdr + 16, rom->sha1, 40);
    put_u32(hdr + 56, rev->unit_count);
    put_u32(hdr + 60, PAK_HEADER_SIZE + rev->unit_count * PAK_RECORD_SIZE);
    if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        fclose(f); free(romdata);
        if (err && errlen) snprintf(err, errlen, "Write error creating asset cache");
        return false;
    }

    uint32_t data_offset = PAK_HEADER_SIZE + rev->unit_count * PAK_RECORD_SIZE;
    uint32_t total = 0;
    for (uint32_t i = 0; i < rev->unit_count; ++i) {
        const TjeAssetUnit *u = &rev->units[i];
        uint8_t rec[PAK_RECORD_SIZE];
        memset(rec, 0, sizeof(rec));
        snprintf((char *)rec, PAK_NAME_LEN, "%s", u->name);
        put_u32(rec + PAK_NAME_LEN, u->address);
        put_u32(rec + PAK_NAME_LEN + 4, u->size);
        put_u32(rec + PAK_NAME_LEN + 8, total);
        put_u32(rec + PAK_NAME_LEN + 12, u->kind);
        if (fwrite(rec, 1, sizeof(rec), f) != sizeof(rec)) {
            fclose(f); free(romdata);
            if (err && errlen) snprintf(err, errlen, "Write error creating asset index");
            return false;
        }
        total += u->size;
    }
    for (uint32_t i = 0; i < rev->unit_count; ++i) {
        const TjeAssetUnit *u = &rev->units[i];
        if ((size_t)u->address + u->size > romsize) {
            fclose(f); free(romdata);
            if (err && errlen) snprintf(err, errlen, "Asset unit out of ROM range: %s", u->name);
            return false;
        }
        if (u->size && fwrite(romdata + u->address, 1, u->size, f) != u->size) {
            fclose(f); free(romdata);
            if (err && errlen) snprintf(err, errlen, "Write error storing asset data");
            return false;
        }
        if (progress && (i % 256u) == 0)
            progress(0.05f + 0.9f * ((float)i / (float)rev->unit_count), "Extracting ROM assets", userdata);
    }
    fclose(f);
    free(romdata);

    remove(out->pak_path);
    if (rename(tmp_path, out->pak_path) != 0) {
        if (err && errlen) snprintf(err, errlen, "Cannot finalize asset cache file");
        return false;
    }
    (void)data_offset;

    /* Human-readable manifest for transparency / debugging. */
    char manifest_path[1100];
    snprintf(manifest_path, sizeof(manifest_path), "%s/assets_%s_%s.manifest.txt",
             dir, rom->rev_id, shortsha);
    FILE *mf = fopen(manifest_path, "wb");
    if (mf) {
        fprintf(mf, "# ToeJam & Earl Recompiled extracted assets\n");
        fprintf(mf, "# revision %s\n# sha1 %s\n# units %u\n# bytes %u\n",
                rom->rev_id, rom->sha1, rev->unit_count, total);
        for (uint32_t i = 0; i < rev->unit_count; ++i) {
            const TjeAssetUnit *u = &rev->units[i];
            fprintf(mf, "%06X %6u %-15s %s\n", u->address, u->size,
                    tje_asset_kind_names[u->kind], u->name);
        }
        fclose(mf);
    }

    out->ready = true;
    out->from_cache = false;
    out->unit_count = rev->unit_count;
    out->total_bytes = total;
    if (progress) progress(1.0f, "Assets extracted", userdata);
    return true;
}
