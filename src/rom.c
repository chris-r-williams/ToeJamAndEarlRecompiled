#include "rom.h"
#include "sha1.h"
#include "generated/tje_decomp_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t tje_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

void tje_path_basename(const char *path, char *out, size_t outlen)
{
    if (!outlen) return;
    if (!path) { out[0] = 0; return; }
    const char *a = strrchr(path, '/');
    const char *b = strrchr(path, '\\');
    const char *p = a > b ? a : b;
    p = p ? p + 1 : path;
    snprintf(out, outlen, "%s", p);
}

void tje_path_dirname(const char *path, char *out, size_t outlen)
{
    if (!outlen) return;
    if (!path) { out[0] = 0; return; }
    snprintf(out, outlen, "%s", path);
    char *a = strrchr(out, '/');
    char *b = strrchr(out, '\\');
    char *p = a > b ? a : b;
    if (!p) {
        snprintf(out, outlen, ".");
        return;
    }
    if (p == out) {
        out[1] = 0;
        return;
    }
    *p = 0;
}

bool tje_rom_read_file(const char *path, uint8_t **out_data, size_t *out_size, char *err, size_t errlen)
{
    *out_data = NULL;
    *out_size = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && errlen) snprintf(err, errlen, "Cannot open ROM file: %s", path);
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        if (err && errlen) snprintf(err, errlen, "Cannot seek ROM file");
        return false;
    }
    long sz = ftell(f);
    if (sz <= 0) {
        fclose(f);
        if (err && errlen) snprintf(err, errlen, "Empty ROM file");
        return false;
    }
    if (sz > 16 * 1024 * 1024) {
        fclose(f);
        if (err && errlen) snprintf(err, errlen, "File is too large to be a Genesis ROM");
        return false;
    }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        if (err && errlen) snprintf(err, errlen, "Out of memory reading ROM");
        return false;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        if (err && errlen) snprintf(err, errlen, "Short read from ROM file");
        return false;
    }
    *out_data = buf;
    *out_size = got;
    return true;
}

bool tje_rom_identify(const char *path, TjeRomInfo *info)
{
    memset(info, 0, sizeof(*info));
    snprintf(info->path, sizeof(info->path), "%s", path ? path : "");
    tje_path_basename(path ? path : "", info->file_name, sizeof(info->file_name));

    uint8_t *data = NULL;
    size_t size = 0;
    if (!tje_rom_read_file(path, &data, &size, info->err, sizeof(info->err)))
        return false;

    TjeSha1Ctx sha;
    uint8_t digest[20];
    tje_sha1_init(&sha);
    tje_sha1_update(&sha, data, size);
    tje_sha1_final(&sha, digest);
    tje_sha1_hex(digest, info->sha1);
    info->crc32 = tje_crc32(data, size);
    info->size = (uint32_t)size;
    free(data);

    for (size_t i = 0; i < TJE_ROM_REVISION_COUNT; ++i) {
        const TjeRomRevision *r = &tje_rom_revisions[i];
        if (!strcmp(info->sha1, r->sha1)) {
            info->valid = true;
            info->rev_index = (int)i;
            info->rev_id = r->id;
            info->rev_label = r->label;
            info->level_maps_addr = r->level_maps_addr;
            info->overlay_maps_addr = r->overlay_maps_addr;
            info->err[0] = 0;
            return true;
        }
    }
    if (size != TJE_ROM_SIZE) {
        snprintf(info->err, sizeof(info->err),
                 "Unrecognized ROM (%zu bytes, SHA-1 %.8s...). Expected a 1 MiB REV 00 or REV 02 dump.",
                 size, info->sha1);
    } else {
        snprintf(info->err, sizeof(info->err),
                 "Not a supported ToeJam & Earl revision (SHA-1 %.12s...). Expected REV 00 or REV 02.",
                 info->sha1);
    }
    return false;
}
