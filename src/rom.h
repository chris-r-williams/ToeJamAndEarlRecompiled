#ifndef TJE_ROM_H
#define TJE_ROM_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct TjeRomInfo {
    bool valid;
    int rev_index;
    const char *rev_id;
    const char *rev_label;
    char sha1[41];
    uint32_t crc32;
    uint32_t size;
    uint32_t level_maps_addr;
    uint32_t overlay_maps_addr;
    char path[1024];
    char file_name[256];
    char err[256];
} TjeRomInfo;

bool tje_rom_identify(const char *path, TjeRomInfo *info);
bool tje_rom_read_file(const char *path, uint8_t **out_data, size_t *out_size, char *err, size_t errlen);
uint32_t tje_crc32(const uint8_t *data, size_t len);
void tje_path_basename(const char *path, char *out, size_t outlen);
void tje_path_dirname(const char *path, char *out, size_t outlen);

#endif
