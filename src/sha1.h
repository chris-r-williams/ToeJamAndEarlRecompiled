#ifndef TJE_SHA1_H
#define TJE_SHA1_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[5];
    uint64_t count;
    uint8_t buffer[64];
} TjeSha1Ctx;

void tje_sha1_init(TjeSha1Ctx *ctx);
void tje_sha1_update(TjeSha1Ctx *ctx, const void *data, size_t len);
void tje_sha1_final(TjeSha1Ctx *ctx, uint8_t digest[20]);
void tje_sha1_hex(const uint8_t digest[20], char out[41]);

#endif
