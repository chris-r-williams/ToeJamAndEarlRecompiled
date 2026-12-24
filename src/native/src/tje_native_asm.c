/* Native C implementations of the 68000 assembly routines. */
#include "tje_native_internal.h"
#include "tje_native_hw.h"
#include "entities.h"
#include "sprites.h"

#include <limits.h>
#include <string.h>

extern uint16_t tje_native_input_pads[2];
extern int tje_irq_enabled;
extern void tje_native_request_reset(void);

extern int tje_irq_enabled;
#define BROAD_PHASE_Y_PADDING 13

/* Pull in RAM/data symbol declarations where their types are useful. */
extern struct object_state *gEntityDrawListHead;
extern char gPlayerInventoryOpen[];
extern char gSpriteTileUploadBuffer[];
extern unsigned long gSpriteTileBufferOffset;
extern unsigned short gSpriteTileUploadRuns[1024];
extern unsigned long gSpriteTileUploadQueueWordCount;
extern char gPlayerInventoryOpen[];

/* ------------------------------------------------------------------------- */
/* Runtime helpers (MCC68K ABS/IDIV/IMUL/UDIV modules)                       */
/* ------------------------------------------------------------------------- */

long abs(long v)
{
    return v < 0 ? -v : v;
}

long ldivt(long dividend, long divisor)
{
    if (divisor == 0) return 0;
    return dividend / divisor;
}

long lmodt(long dividend, long divisor)
{
    if (divisor == 0) return 0;
    return dividend % divisor;
}

long lmult(long a, long b)
{
    return (long)((uint32_t)a * (uint32_t)b);
}

long uldivt(unsigned long dividend, unsigned long divisor)
{
    if (divisor == 0) return 0;
    return (long)(dividend / divisor);
}

long ulmodt(unsigned long dividend, unsigned long divisor)
{
    if (divisor == 0) return 0;
    return (long)(dividend % divisor);
}

/* ------------------------------------------------------------------------- */
/* Interrupt control / VBlank-HBlank wrappers                                */
/* ------------------------------------------------------------------------- */

int tje_irq_enabled = 1;

void DisableAllInterrupts(void) { tje_irq_enabled = 0; }
void EnableAllInterrupts(void) { tje_irq_enabled = 1; }

extern void HandleVBlank(void);
extern void HandleHBlank(void);

void Level6Isr(void) { HandleVBlank(); }
void Level4Isr(void) { HandleHBlank(); }
void RestartFromResetEntry(void) { tje_native_request_reset(); }

/* ------------------------------------------------------------------------- */
/* Controller reads                                                          */
/* ------------------------------------------------------------------------- */

int GetCtrl1Input(void)
{
    return (int)tje_native_input_pads[0];
}

int GetCtrl2Input(void)
{
    return (int)tje_native_input_pads[1];
}

/* ------------------------------------------------------------------------- */
/* VDP helper routines                                                       */
/* ------------------------------------------------------------------------- */

static uint32_t vram_write_cmd(uint32_t addr)
{
    return 0x40000000u | ((addr & 0x3FFFu) << 16) | ((addr & 0xC000u) >> 14);
}

void ClearVideoRAM(void)
{
    tje_hw_vdp_cmd(0x40000000u);
    for (int i = 0; i < 0x8000; ++i) tje_hw_vdp_data(0);
    TjeVdpClearExtensions();
}

void ClearVerticalScrollRam(void)
{
    tje_hw_vdp_cmd(0x40000010u);
    for (int i = 0; i < 40; ++i) tje_hw_vdp_data(0);
}

void ClearColourRAM(void)
{
    tje_hw_vdp_cmd(0xC0000000u);
    for (int i = 0; i < 64; ++i) tje_hw_vdp_data(0);
}

void CopyLongwordRunToVramTile(const void *source, long tile_index, long count)
{
    uint32_t addr = (uint32_t)(((unsigned long)tile_index << 7) & 0xFFFF);
    tje_hw_vdp_cmd(vram_write_cmd(addr));
    int words = (int)((count * 8 + 1) * 2);
    TjeUploadRawWordsToVram(source, words);
}

void FillVdpDataWords(long value, long count)
{
    int n = (int)(count & 0xFFFF);
    if (n == 0) n = 0x10000;
    for (int i = 0; i < n; ++i) tje_hw_vdp_data((unsigned short)value);
}

void FillVdpDataBytes(long value, long count)
{
    int n = (int)(count & 0xFFFF);
    if (n == 0) n = 0x10000;
    for (int i = 0; i < n; ++i) tje_hw_vdp_data_byte((unsigned char)value);
}

void MoveDataToVRAM(const unsigned short *source, long count)
{
    int n = (int)(count & 0xFFFF);
    if (n == 0) n = 0x10000;
    for (int i = 0; i < n; ++i) tje_hw_vdp_data(source[i]);
}

void UploadVramWordRectangle(long vram_addr, const unsigned short *source,
                             short words_per_row, short rows, long row_stride_words)
{
    int stride_bytes = (int)(row_stride_words << 1);
    for (int r = 0; r < rows; ++r) {
        uint32_t addr = (uint32_t)(vram_addr + (long)r * stride_bytes) & 0xFFFFu;
        tje_hw_vdp_cmd(vram_write_cmd(addr));
        int n = (words_per_row - 1) & 0xFFFF;
        if (words_per_row <= 0) continue;
        for (int c = 0; c <= n; ++c) tje_hw_vdp_data(source[r * words_per_row + c]);
    }
}

void CopyPaletteToCRAMSlot(const unsigned short *palette, long slot)
{
    uint32_t addr = (uint32_t)(((slot & 3) << 5) & 0x7E);
    tje_hw_vdp_cmd(0xC0000000u | ((addr & 0x3FFFu) << 16));
    for (int i = 0; i < 16; ++i) tje_hw_vdp_data(palette[i]);
}

void DmaCopyWordsToVram(const void *source, long vram_addr, long word_count)
{
    int n = (int)(word_count & 0xFFFF);
    if (n == 0) n = 0x10000;
    TjeDmaWordsToVram((const unsigned short *)source, (uint32_t)vram_addr, n);
}

/* ------------------------------------------------------------------------- */
/* Sprite RLE unpackers                                                      */
/* ------------------------------------------------------------------------- */

void SpriteUnpackInterleavedRLE(const struct render_piece *piece, int tile_count)
{
    uint8_t *dst0 = (uint8_t *)&gSpriteTileUploadBuffer[gSpriteTileBufferOffset];
    const uint8_t *src = (const uint8_t *)piece->tile_data;
    int remaining_base = (tile_count << 3) & 0xFFFF;
    uint8_t *lane_start = dst0;
    for (int lane = 0; lane < 4; ++lane) {
        uint8_t *out = lane_start;
        int remaining = (int16_t)remaining_base;
        while (remaining > 0) {
            uint8_t utoken = *src++;
            int8_t token = (int8_t)utoken;
            int run;
            if (token < 0) {
                uint8_t fill;
                if (utoken & 0x40) {
                    fill = *src++;
                    run = -(int)(int8_t)utoken; /* 0xC0..0xFF -> 64..1 */
                } else {
                    fill = 0;
                    run = -(int)(int8_t)(uint8_t)(utoken | 0x40); /* 0x80..0xBF -> 64..1 */
                }
                for (int i = 0; i < run; ++i) { *out = fill; out += 4; }
            } else if (token & 0x40) {
                if (token & 0x20) {
                    uint8_t a = *src++;
                    uint8_t b = (uint8_t)((a << 4) | (a >> 4));
                    run = token & 0x1F;
                    int pairs = run >> 1; /* asm: lsr 1 then dbra count-1 => floor(run/2) pairs? */
                    /* The asm computes d6=(run>>1)-1 and loops dbra, i.e. floor(run/2) iterations. */
                    for (int i = 0; i < pairs; ++i) { *out = a; out += 4; *out = b; out += 4; }
                    if (run & 1) { *out = a; out += 4; }
                } else {
                    run = token & 0x1F;
                    for (int i = 0; i < run; ++i) { *out = 0xFF; out += 4; }
                }
            } else {
                run = token;
                for (int i = 0; i < run; ++i) { *out = *src++; out += 4; }
            }
            remaining -= run;
        }
        lane_start += 1;
    }
}

void SpriteUnpackRLE(const struct render_piece *piece, int tile_count)
{
    uint8_t *out = (uint8_t *)&gSpriteTileUploadBuffer[gSpriteTileBufferOffset];
    const uint8_t *src = (const uint8_t *)piece->tile_data;
    int remaining = (tile_count << 5) & 0xFFFF;
    while (remaining > 0) {
        uint8_t utoken = *src++;
        int8_t token = (int8_t)utoken;
        int run;
        if (token < 0) {
            uint8_t fill;
            if (utoken & 0x40) {
                fill = *src++;
                run = -(int)(int8_t)utoken; /* 0xC0..0xFF -> 64..1 */
            } else {
                fill = 0;
                run = -(int)(int8_t)(uint8_t)(utoken | 0x40); /* 0x80..0xBF -> 64..1 */
            }
            for (int i = 0; i < run; ++i) *out++ = fill;
        } else if (token & 0x40) {
            run = token & 0x3F;
            for (int i = 0; i < run; ++i) *out++ = 0xFF;
        } else {
            run = token;
            for (int i = 0; i < run; ++i) *out++ = *src++;
        }
        remaining -= run;
    }
}

void SpriteUnpackRaw(const struct render_piece *piece, int tile_count)
{
    uint8_t *out = (uint8_t *)&gSpriteTileUploadBuffer[gSpriteTileBufferOffset];
    const uint8_t *src = (const uint8_t *)piece->tile_data;
    memcpy(out, src, (size_t)tile_count * 32u);
}

/* ------------------------------------------------------------------------- */
/* Collision queries (word-sized arithmetic preserved)                        */
/* ------------------------------------------------------------------------- */

static inline int16_t w16(int v) { return (int16_t)(uint16_t)v; }
static inline uint16_t u16(int v) { return (uint16_t)v; }

static inline uint16_t magnitude16(int a, int b)
{
    uint16_t d = (uint16_t)((uint16_t)a - (uint16_t)b);
    if (d & 0x8000u) d = (uint16_t)(0u - d);
    return d;
}

static inline int entity_active(const struct object_state *e) { return (e->draw_flags & ENTITY_ACTIVE) != 0; }
static inline int entity_collidable(const struct object_state *e) { return (e->behavior_flags & ENTITY_COLLIDABLE) != 0; }

int EntityFindNarrowCollisionAtPosition(const struct object_state *entity,
                                        short proposed_x, short proposed_y,
                                        short first_index)
{
    for (const struct object_state *t = gEntityDrawListHead; t; t = t->next) {
        int16_t py = w16(entity->y);
        int16_t ty = w16(t->y);
        if (py < w16(ty - BROAD_PHASE_Y_PADDING)) continue;
        if (py > w16(ty + BROAD_PHASE_Y_PADDING)) break;
        if (t == entity) continue;
        if ((signed char)t->entity_index < first_index) continue;
        if (!entity_active(t) || !entity_collidable(t)) continue;
        if (t->level != entity->level) continue;
        uint16_t reach = (uint16_t)(((unsigned char)t->width >> 1) +
                                    ((unsigned char)entity->width >> 1));
        reach = (uint16_t)(reach - 10);
        uint16_t dx = magnitude16(proposed_x, t->x);
        if ((int16_t)reach <= (int16_t)dx) continue;
        uint16_t dy = magnitude16(proposed_y, t->y);
        if ((int16_t)dy >= 8) continue;
        uint16_t dh = magnitude16(entity->height, t->height);
        if ((int16_t)dh > 10) continue;
        return (int)(signed char)t->entity_index + 1;
    }
    return 0;
}

int EntityFindMenuAwareCollisionAtPosition(const struct object_state *entity,
                                           short proposed_x, short proposed_y)
{
    for (const struct object_state *t = gEntityDrawListHead; t; t = t->next) {
        int16_t py = w16(entity->y);
        int16_t ty = w16(t->y);
        if (py < w16(ty - BROAD_PHASE_Y_PADDING)) continue;
        if (py > w16(ty + BROAD_PHASE_Y_PADDING)) break;
        int idx = (int)(signed char)t->entity_index;
        if (idx <= PLAYER_EARL) {
            if (!gPlayerInventoryOpen[(unsigned char)t->entity_index]) continue;
        }
        if (t == entity) continue;
        if (!entity_active(t) || !entity_collidable(t)) continue;
        if (t->level != entity->level) continue;
        uint16_t reach = (uint16_t)(((unsigned char)t->width >> 1) +
                                    ((unsigned char)entity->width >> 1));
        reach = (uint16_t)(reach - 10);
        uint16_t dx = magnitude16(proposed_x, t->x);
        if ((int16_t)reach <= (int16_t)dx) continue;
        uint16_t dy = magnitude16(proposed_y, t->y);
        if ((int16_t)dy >= 8) continue;
        uint16_t dh = magnitude16(entity->height, t->height);
        if ((int16_t)dh > 10) continue;
        return idx + 1;
    }
    return 0;
}

int EntityFindVolumeCollisionAtPosition(const struct object_state *entity,
                                        short proposed_x, short proposed_y,
                                        short proposed_height, short first_index)
{
    for (const struct object_state *t = gEntityDrawListHead; t; t = t->next) {
        int16_t py = w16(entity->y);
        int16_t ty = w16(t->y);
        if (py < w16(ty - BROAD_PHASE_Y_PADDING)) continue;
        if (py > w16(ty + BROAD_PHASE_Y_PADDING)) break;
        if (t == entity) continue;
        if ((signed char)t->entity_index < first_index) continue;
        if (!entity_active(t) || !entity_collidable(t)) continue;
        if (t->level != entity->level) continue;
        uint16_t reach = (uint16_t)(((unsigned char)t->width >> 1) +
                                    ((unsigned char)entity->width >> 1));
        reach = (uint16_t)(reach - 10);
        uint16_t dx = magnitude16(proposed_x, t->x);
        if ((int16_t)reach <= (int16_t)dx) continue;
        uint16_t dy = magnitude16(proposed_y, t->y);
        if (dy >= 8u) continue; /* long compare of zero-extended word */
        int16_t ph = (int16_t)proposed_height;
        int16_t th = (int16_t)t->height;
        if (th > ph) {
            int16_t top = w16(th + (signed char)entity->height_pixels);
            if (th > top) continue;
        } else {
            int16_t top = w16(th + (signed char)t->height_pixels);
            if (ph >= top) continue;
        }
        return (int)(signed char)t->entity_index + 1;
    }
    return 0;
}

int ProjectileFindCollisionExcludingOwner(const struct object_state *projectile,
                                          short owner_index)
{
    for (const struct object_state *t = gEntityDrawListHead; t; t = t->next) {
        int16_t py = w16(projectile->y);
        int16_t ty = w16(t->y);
        if (py < w16(ty - BROAD_PHASE_Y_PADDING)) continue;
        if (py > w16(ty + BROAD_PHASE_Y_PADDING)) break;
        if (!entity_collidable(t)) continue;
        if (t->level != projectile->level) continue;
        if ((signed char)t->entity_index == (signed char)owner_index) continue;
        if (!entity_active(t)) continue;
        uint16_t reach = (uint16_t)(((unsigned char)t->width >> 1) - 1);
        uint16_t dx = magnitude16(projectile->x, t->x);
        if ((int16_t)reach <= (int16_t)dx) continue;
        uint16_t dy = magnitude16(projectile->y, t->y);
        if (dy > 8u) continue;
        if ((int16_t)projectile->height > (int16_t)t->height) {
            uint16_t top = (uint16_t)((uint16_t)t->height + (unsigned char)t->height_pixels + 8u);
            if ((int16_t)projectile->height >= (int16_t)top) continue;
            return (int)(signed char)t->entity_index + 1;
        } else {
            int16_t bh = (int16_t)projectile->height + 7;
            if (bh > (int16_t)t->height) return (int)(signed char)t->entity_index + 1;
        }
    }
    return 0;
}

int EntityFindHorizontalCollisionAtX(const struct object_state *entity,
                                     short proposed_x, short unused_y,
                                     short first_index)
{
    (void)unused_y;
    for (const struct object_state *t = gEntityDrawListHead; t; t = t->next) {
        int16_t py = w16(entity->y);
        int16_t ty = w16(t->y);
        if (py < w16(ty - BROAD_PHASE_Y_PADDING)) continue;
        if (py > w16(ty + BROAD_PHASE_Y_PADDING)) break;
        if (t == entity) continue;
        if (!entity_collidable(t)) continue;
        if (t->level != entity->level) continue;
        if (!entity_active(t)) continue;
        if ((signed char)t->entity_index < first_index) continue;
        uint16_t reach = (uint16_t)(((unsigned char)t->width >> 1) +
                                    ((unsigned char)entity->width >> 1));
        uint16_t dx = magnitude16(proposed_x, t->x);
        if ((int16_t)reach <= (int16_t)dx) continue;
        uint16_t dh = magnitude16(entity->height, t->height);
        if ((int16_t)dh > 10) continue;
        return (int)(signed char)t->entity_index + 1;
    }
    return 0;
}

/* Temporary audio-related ports are completed in tje_native_sound.c. */
