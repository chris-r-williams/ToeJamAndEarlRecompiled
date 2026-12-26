/* Native Mode 5 VDP state, renderer and widescreen terrain extension. */
#include "tje_native_internal.h"
#include "tje_native_hw.h"
#include "ram_player.h"
#include "ram_ui.h"
#include <string.h>

TjeVdp tje_vdp;
static int g_scene_widescreen;
static int g_display_widescreen;
static int g_display_side_by_side;
static int g_side_wipe_inset;
static int g_netplay_solo_view;
static int g_netplay_view_player;

/* Side-by-side inventory overlays: mark inventory display sprites so the two
 * world views skip them while the window overlay draws only them. */
static uint8_t g_inv_sprite_skip[TJE_SAT_RECORDS];
static uint8_t g_inv_overlay_sprite[2][TJE_SAT_RECORDS];
static int g_inv_overlay_active;

/* Reserved high bytes of the otherwise-unused native Z80 RAM mirror keep the
 * netplay modal depth and previous HUD layout in the serialized VDP state so
 * rollback snapshots restore them along with the rest of the frame state. */
#define TJE_NETPLAY_MODAL_Z80_OFF 0x1FF0u
#define TJE_NETPLAY_HUDMODE_Z80_OFF 0x1FF1u

/* Game globals used by the widescreen name-table filler. */
extern short gCamera1CommittedX, gCamera1CommittedY;
extern short gCamera2CommittedX, gCamera2CommittedY;
extern char gSplitScreenEnabled;
extern char gPlayerInventoryOpen[];
extern char gVBlankGraphicsEnabled;
extern char gInventoryRedrawPhase;
extern char gHudRedrawPending;
extern char gPlayerLives[];
extern short gLifeRequestPending;
extern unsigned char gPrimaryViewportUploadedLink;
extern unsigned char gSecondaryViewportUploadedLink;
extern unsigned short gCameraTileAttributes;
extern char gPlayer1MapLevel, gPlayer2MapLevel;
extern unsigned short gPlayer1LevelMap[26][19];
extern unsigned short gPlayer2LevelMap[26][19];
extern unsigned short LevelMetatileMaps[122][8][16];
extern unsigned short OverlayMetatileMaps[15][8][16];

extern void HandleHBlank(void);
extern int tje_irq_enabled;
extern void (*gVBlankFunc)(void);
extern void ElevatorRideVBlank(void);

static int netplay_solo_elevator_shared(void)
{
    return g_netplay_solo_view && gVBlankFunc == ElevatorRideVBlank;
}

static uint8_t lut_bg[65536];
static uint8_t lut_bg_ste[65536];
static uint8_t lut_obj[65536];
static uint8_t lut_bgobj[65536];
static uint8_t lut_bgobj_ste[65536];
static uint8_t atex_table[8] = { 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70 };
static uint16_t pixel_lut[3][512];
static uint16_t pixel_out[256];
static uint8_t line_bg[TJE_WIDE_W + 8];
static uint8_t line_spr[TJE_WIDE_W + 8];
static uint8_t line_hud[TJE_WIDE_W + 8];
static uint8_t pattern_cache[0x800 * 64]; /* optional direct cache unused */

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint16_t make_rgb565(uint32_t r, uint32_t g, uint32_t b)
{
    return (uint16_t)(((r << 12) | ((r >> 3) << 11) |
                       (g << 7) | ((g >> 2) << 5) |
                       (b << 1) | (b >> 3)) & 0xFFFF);
}

/* Exact Mode 5 priority/merge helpers (same truth tables as the reference VDP). */
static uint8_t make_lut_bg(uint32_t bx, uint32_t ax)
{
    uint32_t bf = bx & 0x7F, bp = bx & 0x40, b = bx & 0x0F;
    uint32_t af = ax & 0x7F, ap = ax & 0x40, a = ax & 0x0F;
    uint32_t c = (ap ? (a ? af : bf) : (bp ? (b ? bf : af) : (a ? af : bf)));
    if ((c & 0x0F) == 0) c &= 0x80;
    return (uint8_t)c;
}

static uint8_t make_lut_bg_ste(uint32_t bx, uint32_t ax)
{
    uint32_t bf = bx & 0x7F, bp = bx & 0x40, b = bx & 0x0F;
    uint32_t af = ax & 0x7F, ap = ax & 0x40, a = ax & 0x0F;
    uint32_t c = (ap ? (a ? af : bf) : (bp ? (b ? bf : af) : (a ? af : bf)));
    c |= ((ap | bp) << 1);
    if ((c & 0x0F) == 0) c &= 0x80;
    return (uint8_t)c;
}

static uint8_t make_lut_obj(uint32_t bx, uint32_t sx)
{
    uint32_t bf = bx & 0x7F, bs = bx & 0x80, sf = sx & 0x7F;
    if ((sx & 0x0F) == 0) return (uint8_t)bx;
    uint32_t c = (bs ? bf : sf);
    if ((c & 0x0F) == 0) c &= 0xC0;
    return (uint8_t)(c | 0x80);
}

static uint8_t make_lut_bgobj(uint32_t bx, uint32_t sx)
{
    uint32_t bf = bx & 0x3F, bs = bx & 0x80, bp = bx & 0x40, b = bx & 0x0F;
    uint32_t sf = sx & 0x3F, sp = sx & 0x40, s = sx & 0x0F;
    if (s == 0) return (uint8_t)bx;
    if (bs) return (uint8_t)bx;
    uint32_t c = (sp ? sf : (bp ? (b ? bf : sf) : sf));
    if ((c & 0x0F) == 0) c &= 0x80;
    return (uint8_t)(c | 0x80);
}

static uint8_t make_lut_bgobj_ste(uint32_t bx, uint32_t sx)
{
    uint32_t bf = bx & 0x3F, bp = bx & 0x40, b = bx & 0x0F, bi = (bx & 0x80) >> 1;
    uint32_t sf = sx & 0x3F, sp = sx & 0x40, s = sx & 0x0F, si = sp | bi;
    uint32_t c;
    if (sp) {
        if (s) {
            if ((sf & 0x3E) == 0x3E) {
                if (sf & 1) c = bf | 0x00;
                else c = (bx & 0x80) ? (bf | 0x80) : (bf | 0x40);
            } else if (sf == 0x0E || sf == 0x1E || sf == 0x2E) {
                c = sf | 0x40;
            } else c = sf | si;
        } else c = bf | bi;
    } else if (bp) {
        if (b) c = bf | bi;
        else if (s) {
            if ((sf & 0x3E) == 0x3E) {
                if (sf & 1) c = bf | 0x00;
                else c = (bx & 0x80) ? (bf | 0x80) : (bf | 0x40);
            } else if (sf == 0x0E || sf == 0x1E || sf == 0x2E) {
                c = sf | 0x40;
            } else c = sf | si;
        } else c = bf | bi;
    } else {
        if (s) {
            if ((sf & 0x3E) == 0x3E) {
                if (sf & 1) c = bf | 0x00;
                else c = (bx & 0x80) ? (bf | 0x80) : (bf | 0x40);
            } else if (sf == 0x0E || sf == 0x1E || sf == 0x2E) {
                c = sf | 0x40;
            } else c = sf | si;
        } else c = bf | bi;
    }
    if ((c & 0x0F) == 0) c &= 0xC0;
    return (uint8_t)c;
}

static void build_luts(void)
{
    for (uint32_t bx = 0; bx < 256; ++bx) {
        for (uint32_t ax = 0; ax < 256; ++ax) {
            uint32_t i = (bx << 8) | ax;
            lut_bg[i] = make_lut_bg(bx, ax);
            lut_bg_ste[i] = make_lut_bg_ste(bx, ax);
            lut_obj[i] = make_lut_obj(bx, ax);
            lut_bgobj[i] = make_lut_bgobj(bx, ax);
            lut_bgobj_ste[i] = make_lut_bgobj_ste(bx, ax);
        }
    }
    for (uint32_t i = 0; i < 512; ++i) {
        uint32_t r = i & 7, g = (i >> 3) & 7, b = (i >> 6) & 7;
        pixel_lut[0][i] = make_rgb565(r, g, b);
        pixel_lut[1][i] = make_rgb565(r << 1, g << 1, b << 1);
        pixel_lut[2][i] = make_rgb565(r + 7, g + 7, b + 7);
    }
}

void tje_vdp_init(void)
{
    memset(&tje_vdp, 0, sizeof(tje_vdp));
    g_scene_widescreen = 0;
    g_display_widescreen = 0;
    tje_vdp.frame_w = TJE_SCREEN_W;
    tje_vdp.frame_h = TJE_SCREEN_H;
    build_luts();
}

int tje_vdp_window_fullscreen(void)
{
    return (tje_vdp.regs[17] == 0x1e && tje_vdp.regs[18] == 0x1c) ? 1 : 0;
}

static void vdp_reg_write(uint8_t r, uint8_t v)
{
    if (r < 0x20) tje_vdp.regs[r] = v;
}

static void vdp_ctrl_word(uint16_t data)
{
    if (!tje_vdp.pending) {
        if ((data & 0xC000) == 0x8000) {
            vdp_reg_write((uint8_t)((data >> 8) & 0x1F), (uint8_t)(data & 0xFF));
            return;
        }
        tje_vdp.addr = (uint16_t)(tje_vdp.addr_latch | (data & 0x3FFF));
        tje_vdp.code = (uint8_t)((tje_vdp.code & 0x3C) | ((data >> 14) & 0x03));
        if (tje_vdp.regs[1] & 0x04)
            tje_vdp.pending = 1;
    } else {
        tje_vdp.pending = 0;
        tje_vdp.addr_latch = (uint16_t)((data & 3) << 14);
        tje_vdp.addr = (uint16_t)(tje_vdp.addr_latch | (tje_vdp.addr & 0x3FFF));
        tje_vdp.code = (uint8_t)((tje_vdp.code & 0x03) | ((data >> 2) & 0x3C));
        /* 68k->VDP DMA is not used by the ported 68000 helpers; they call the
         * native upload functions directly. */
    }
}

void tje_hw_vdp_ctrl_word(unsigned short word)
{
    vdp_ctrl_word(word);
}

void tje_hw_vdp_cmd(unsigned long cmd)
{
    vdp_ctrl_word((uint16_t)((cmd >> 16) & 0xFFFF));
    vdp_ctrl_word((uint16_t)(cmd & 0xFFFF));
}

static void vdp_advance(void)
{
    tje_vdp.addr = (uint16_t)(tje_vdp.addr + tje_vdp.regs[15]);
}

void tje_hw_vdp_data(unsigned short word)
{
    uint32_t a = tje_vdp.addr;
    switch (tje_vdp.code & 0x0F) {
    case 0x01: { /* VRAM */
        uint32_t index = a & 0xFFFE;
        if (a & 1) word = (uint16_t)((word >> 8) | (word << 8));
        wr16(&tje_vdp.vram[index], word);
        /* Mirror direct writes to the legacy VRAM SAT area into the native
         * SAT shadow used by the expanded sprite renderer. */
        if (index >= 0xF800u && index < 0xFA80u) {
            tje_vdp.sat_shadow[index - 0xF800u] = tje_vdp.vram[index];
            tje_vdp.sat_shadow[index - 0xF800u + 1u] = tje_vdp.vram[index + 1u];
        }
        break;
    }
    case 0x03: { /* CRAM */
        uint32_t index = a & 0x7E;
        wr16(&tje_vdp.cram[index], word);
        break;
    }
    case 0x05: { /* VSRAM */
        uint32_t index = a & 0x7E;
        wr16(&tje_vdp.vsram[index], word);
        break;
    }
    default:
        break;
    }
    vdp_advance();
}

void tje_hw_vdp_data_byte(unsigned char byte)
{
    uint32_t a = tje_vdp.addr;
    if ((tje_vdp.code & 0x0F) == 0x01) {
        uint32_t addr = a & 0xFFFF;
        tje_vdp.vram[addr] = byte;
        if (addr >= 0xF800u && addr < 0xFA80u)
            tje_vdp.sat_shadow[addr - 0xF800u] = byte;
    }
    vdp_advance();
}

unsigned short tje_hw_vdp_data_read(void)
{
    uint16_t v = 0;
    uint32_t a = tje_vdp.addr;
    switch (tje_vdp.code & 0x0F) {
    case 0x00: /* VRAM read */
    case 0x01:
        v = rd16(&tje_vdp.vram[a & 0xFFFE]);
        break;
    case 0x08: /* CRAM read */
    case 0x03:
        v = rd16(&tje_vdp.cram[a & 0x7E]);
        break;
    case 0x04: /* VSRAM read */
    case 0x05:
        v = rd16(&tje_vdp.vsram[a & 0x7E]);
        break;
    default:
        break;
    }
    vdp_advance();
    return v;
}

static uint8_t z80_dummy[0x2000];
void *tje_hw_z80_ram_ptr(void);
char *tje_hw_z80_ram(void) { return (char *)tje_vdp.z80_ram; }
void tje_hw_z80_reset(short value) { (void)value; }
void tje_hw_z80_bus(short value) { (void)value; }

void tje_hw_ctrl_dir(int port, unsigned char value)
{
    if (port >= 1 && port <= 2) tje_vdp.ctrl_dir[port - 1] = value;
}

void tje_hw_ctrl_data_write(int port, char value)
{
    if (port >= 1 && port <= 2) tje_vdp.ctrl_latch[port - 1] = value;
}

char tje_hw_ctrl_data_read(int port)
{
    if (port < 1 || port > 2) return 0;
    /* Inactive ports read as 0x7F pattern; actual controller bytes are handled
     * by the native GetCtrl1Input/2Input assembly replacements. */
    return (char)0x00;
}

/* ------------------------------------------------------------------------- */
/* Native upload helpers                                                      */
/* ------------------------------------------------------------------------- */

void TjeUploadRawWordsToVram(const void *bytes, int word_count)
{
    const uint8_t *p = (const uint8_t *)bytes;
    for (int i = 0; i < word_count; ++i)
        tje_hw_vdp_data((unsigned short)(((uint16_t)p[i * 2] << 8) | p[i * 2 + 1]));
}

void TjeUploadWordsToVram(const unsigned short *words, int word_count)
{
    for (int i = 0; i < word_count; ++i) tje_hw_vdp_data(words[i]);
}

static void dma_begin(uint32_t vram_addr)
{
    /* Enter VRAM write mode at the requested byte address, like a VDP DMA. */
    uint32_t cmd = 0x40000000u |
                   ((vram_addr & 0x3FFFu) << 16) |
                   ((vram_addr & 0xC000u) >> 14);
    tje_vdp.pending = 0;
    tje_vdp.addr_latch = 0;
    tje_vdp.addr = (uint16_t)(vram_addr & 0xFFFF);
    tje_vdp.code = 1;
    (void)cmd;
}

void TjeDmaRawToVram(const void *bytes, unsigned int vram_addr, int word_count)
{
    const uint8_t *p = (const uint8_t *)bytes;
    dma_begin(vram_addr);
    for (int i = 0; i < word_count; ++i) {
        uint32_t a = (vram_addr + (uint32_t)i * 2) & 0xFFFF;
        wr16(&tje_vdp.vram[a], (uint16_t)(((uint16_t)p[i * 2] << 8) | p[i * 2 + 1]));
    }
    tje_vdp.addr = (uint16_t)(vram_addr + (uint32_t)word_count * 2);
}

void TjeDmaHardwareSpritesToVram(const void *sprites, unsigned int vram_addr, int word_count)
{
    /* Each 8-byte hardware_sprite maps to four 16-bit VDP words, but the
     * size/link pair is two distinct bytes (not a host-endian word).
     * The native SAT shadow holds all expanded records; the original VRAM
     * SAT window is only populated for the first 80 records so expanded
     * entries cannot overwrite the HUD sprite tiles packed after it. */
    const uint8_t *p = (const uint8_t *)sprites;
    int words = word_count;
    int records = words / 4;
    int start_rec = -1;
    if (vram_addr >= 0xF800u && vram_addr < 0x10000u &&
        ((vram_addr - 0xF800u) & 7u) == 0u)
        start_rec = (int)((vram_addr - 0xF800u) / 8u);
    int vram_records = records;
    if (vram_addr >= 0xFA80u)
        vram_records = 0;
    else if (vram_addr + (uint32_t)records * 8u > 0xFA80u)
        vram_records = (int)((0xFA80u - vram_addr) / 8u);
    dma_begin(vram_addr);
    uint32_t a = vram_addr;
    for (int i = 0; i < records; ++i) {
        uint16_t y = (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
        uint16_t tile = (uint16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8));
        uint16_t x = (uint16_t)((uint16_t)p[6] | ((uint16_t)p[7] << 8));
        uint8_t w[8];
        w[0] = (uint8_t)(y >> 8); w[1] = (uint8_t)y;
        w[2] = p[2]; w[3] = p[3];
        w[4] = (uint8_t)(tile >> 8); w[5] = (uint8_t)tile;
        w[6] = (uint8_t)(x >> 8); w[7] = (uint8_t)x;
        if (i < vram_records) {
            for (int k = 0; k < 8; ++k)
                tje_vdp.vram[(a + (uint32_t)k) & 0xFFFF] = w[k];
            a += 8;
        }
        if (start_rec >= 0 && start_rec + i < TJE_SAT_RECORDS)
            memcpy(&tje_vdp.sat_shadow[(size_t)(start_rec + i) * 8u], w, 8);
        p += 8;
    }
    tje_vdp.addr = (uint16_t)a;
}

void TjeDmaWordsToVram(const unsigned short *words, unsigned int vram_addr, int word_count)
{
    dma_begin(vram_addr);
    for (int i = 0; i < word_count; ++i) {
        uint32_t a = (vram_addr + (uint32_t)i * 2) & 0xFFFF;
        wr16(&tje_vdp.vram[a], words[i]);
    }
    tje_vdp.addr = (uint16_t)(vram_addr + (uint32_t)word_count * 2);
}

void TjeDmaSpriteTilesToVram(const void *bytes, unsigned int vram_addr, int word_count)
{
    const unsigned int ext_base = (unsigned int)TJE_SPRITE_EXT_TILE_BASE * 32u;
    const unsigned int ext_size = (unsigned int)TJE_SPRITE_EXT_TILE_COUNT * 32u;
    if (vram_addr >= ext_base && vram_addr < ext_base + ext_size) {
        unsigned int off = vram_addr - ext_base;
        int nbytes = word_count * 2;
        if (nbytes < 0) return;
        if ((unsigned int)nbytes > ext_size - off)
            nbytes = (int)(ext_size - off);
        if (nbytes > 0)
            memcpy(&tje_vdp.ext_sprite_tiles[off], bytes, (size_t)nbytes);
        tje_vdp.pending = 0;
        tje_vdp.addr_latch = 0;
        tje_vdp.code = 1;
        tje_vdp.addr = (uint16_t)(vram_addr + (unsigned int)word_count * 2u);
        return;
    }
    TjeDmaRawToVram(bytes, vram_addr, word_count);
}

void TjeUploadSpriteRawWordsToTile(const void *bytes, unsigned int tile, int word_count)
{
    TjeDmaSpriteTilesToVram(bytes, (tile * 32u) & 0xFFFFu, word_count);
}

void TjeSetShadowSpriteY(int sprite_number, short y)
{
    if (sprite_number >= 0 && sprite_number < TJE_SAT_RECORDS)
        wr16(&tje_vdp.sat_shadow[(size_t)sprite_number * 8u], (uint16_t)y);
}

void TjeVdpClearExtensions(void)
{
    memset(tje_vdp.sat_shadow, 0, sizeof(tje_vdp.sat_shadow));
    memset(tje_vdp.ext_sprite_tiles, 0, sizeof(tje_vdp.ext_sprite_tiles));
}

void TjeSetSplitTransition(int phase)
{
    tje_vdp.split_transition = phase;
    if (phase == 1)
        g_side_wipe_inset = 0;
}

void TjeSetSideSplitWipeInset(int inset)
{
    g_side_wipe_inset = inset > 0 ? inset : 0;
}

int tje_hw_side_by_side_split(void)
{
    return g_display_side_by_side;
}

int tje_hw_split_view_width(void)
{
    return tje_vdp.wide_active ? (TJE_WIDE_W / 2) : (TJE_SCREEN_W / 2);
}

int tje_hw_split_transition_center_x(int player)
{
    int wide = tje_vdp.wide_active;
    int frame_w = wide ? TJE_WIDE_W : TJE_SCREEN_W;
    int x_min = wide ? -TJE_WIDE_EXTRA : 0;
    int center = player ? (frame_w - frame_w / 4) : (frame_w / 4);
    return center + x_min;
}

/* ------------------------------------------------------------------------- */
/* Mode 5 scanline renderer                                                   */
/* ------------------------------------------------------------------------- */

static void build_pixel_out(void)
{
    int ste = (tje_vdp.regs[12] & 0x08) != 0;
    for (int p = 0; p < 4; ++p) {
        for (int c = 0; c < 16; ++c) {
            int idx = (p << 4) | c;
            uint16_t raw = rd16(&tje_vdp.cram[idx * 2]);
            uint32_t data9 = ((raw & 0xE00) >> 3) | ((raw & 0xE0) >> 2) | ((raw & 0x0E) >> 1);
            if (ste) {
                pixel_out[0x00 | idx] = pixel_lut[0][data9];
                pixel_out[0x40 | idx] = pixel_lut[1][data9];
                pixel_out[0x80 | idx] = pixel_lut[2][data9];
                pixel_out[0xC0 | idx] = pixel_lut[1][data9];
            } else {
                uint16_t v = pixel_lut[1][data9];
                pixel_out[0x00 | idx] = v;
                pixel_out[0x40 | idx] = v;
                pixel_out[0x80 | idx] = v;
                pixel_out[0xC0 | idx] = v;
            }
        }
    }
    /* CRAM colour 0 of every palette is the transparent/backdrop entry; map
     * transparent pixel bytes 0x00/0x40/0x80 to that shared backdrop colour. */
    uint16_t raw0 = rd16(&tje_vdp.cram[0]);
    uint32_t d0 = ((raw0 & 0xE00) >> 3) | ((raw0 & 0xE0) >> 2) | ((raw0 & 0x0E) >> 1);
    uint16_t back0 = (ste ? pixel_lut[0][d0] : pixel_lut[1][d0]);
    uint16_t back_n = pixel_lut[1][d0];
    uint16_t back_h = pixel_lut[2][d0];
    if (ste) {
        pixel_out[0x00] = back0;
        pixel_out[0x40] = back_n;
        pixel_out[0x80] = back_h;
        pixel_out[0xC0] = back_n;
    } else {
        pixel_out[0x00] = pixel_out[0x40] = pixel_out[0x80] = pixel_out[0xC0] = back_n;
    }
}

static void ws_ram_data_ready(void) {}

/* Sample one background plane pixel at screen coordinate x (which may extend
 * into the widescreen margins) on scanline line. */
static inline uint8_t sample_plane(int plane, int line, int x, int hscroll,
                                   int plane_base, uint32_t pf_col_mask,
                                   uint32_t pf_row_mask, uint32_t pf_shift, int vscroll)
{
    uint32_t double_cols = pf_col_mask + 1;
    uint32_t plane_w = double_cols * 16;
    uint32_t px = (uint32_t)(x - hscroll) & (plane_w - 1);
    uint32_t py = (uint32_t)(line + vscroll) & pf_row_mask;
    uint32_t row = py >> 3;
    uint32_t col = px >> 3; /* 8-pixel cell */
    uint32_t row_bytes = 1u << (pf_shift + 1); /* pf_shift bits=128-byte rows => *2? see below */
    /* In the reference layout pf_shift is log2(row-bytes/2)?  For reg16=1,
     * pf_shift=7 and a 64-cell row is 128 bytes. */
    row_bytes = 1u << pf_shift;
    uint32_t off = ((uint32_t)plane_base + row * row_bytes + col * 2) & 0xFFFF;
    uint16_t attr = rd16(&tje_vdp.vram[off]);
    uint32_t priority = (attr & 0x8000) ? 0x40 : 0;
    uint32_t palette = (attr >> 13) & 3;
    uint32_t vflip = (attr >> 12) & 1;
    uint32_t hflip = (attr >> 11) & 1;
    uint32_t tile = attr & 0x07FF;
    uint32_t tx = px & 7, ty = py & 7;
    if (hflip) tx = 7 - tx;
    if (vflip) ty = 7 - ty;
    uint32_t pat = ((tile << 5) + (ty << 2) + (tx >> 1)) & 0xFFFF;
    uint8_t b = tje_vdp.vram[pat];
    uint32_t color = (tx & 1) ? (b & 0x0F) : (b >> 4);
    (void)plane;
    return (uint8_t)(priority | (palette << 4) | color);
}

static void compute_window_clip(int line, int *win_full, int *win_x0, int *win_x1)
{
    int sw = 16 + ((tje_vdp.regs[12] & 1) ? 4 : 0); /* H40:20, H32:16 double cells */
    int hp = tje_vdp.regs[17] & 0x1F;
    int hf = (tje_vdp.regs[17] >> 7) & 1;
    int w_cells = sw;
    int a_left = 0, a_right = w_cells;
    int w_left = 0, w_right = 0, w_en = 0;
    if (hp) {
        if (hp > w_cells) {
            w_left = 0; w_right = w_cells; w_en = 1;
            a_right = 0;
        } else {
            w_en = 1;
            if (hf == 0) {
                w_left = 0; w_right = hp;
                a_left = hp; a_right = w_cells;
            } else {
                w_left = hp; w_right = w_cells;
                a_left = 0; a_right = hp;
            }
        }
    } else {
        w_en = 0;
        a_left = 0; a_right = w_cells;
    }
    int win_line = (tje_vdp.regs[18] & 0x1F) << 3;
    int win_inv = (tje_vdp.regs[18] >> 7) & 1;
    int full = (win_inv == (line >= win_line));
    *win_full = full;
    *win_x0 = w_left * 16;
    *win_x1 = w_right * 16;
    (void)w_en;
    (void)a_left;
    (void)a_right;
}

static inline int window_covers(int line, int x, int win_full, int win_x0, int win_x1)
{
    (void)line;
    if (win_full) return 1;
    return (x >= win_x0 && x < win_x1);
}

static inline uint8_t sprite_pattern_byte(uint32_t tile, uint32_t offset)
{
    if (tile >= (uint32_t)TJE_SPRITE_EXT_TILE_BASE &&
        tile < (uint32_t)(TJE_SPRITE_EXT_TILE_BASE + TJE_SPRITE_EXT_TILE_COUNT) &&
        !(tile >= (uint32_t)TJE_SPRITE_RESERVED_TILE_BASE &&
          tile < (uint32_t)(TJE_SPRITE_RESERVED_TILE_BASE + TJE_SPRITE_RESERVED_TILE_COUNT))) {
        uint32_t base = (tile - (uint32_t)TJE_SPRITE_EXT_TILE_BASE) * 32u;
        return tje_vdp.ext_sprite_tiles[(base + offset) & 0xFFFFu];
    }
    uint32_t pat = ((tile << 5) + offset) & 0xFFFFu;
    return tje_vdp.vram[pat];
}

static int side_hud_slot_owner(int idx)
{
    if (idx == 11 || idx == 12 || idx == 15 || idx == 16 || idx == 19 || idx == 21)
        return 1;
    if (idx == 13 || idx == 14 || idx == 17 || idx == 18 || idx == 20 || idx == 22)
        return 2;
    return 0;
}

static void build_inventory_sprite_filters(void)
{
    int p, e, k, idx;
    memset(g_inv_sprite_skip, 0, sizeof(g_inv_sprite_skip));
    memset(g_inv_overlay_sprite, 0, sizeof(g_inv_overlay_sprite));
    g_inv_overlay_active = 0;
    if (!g_display_side_by_side)
        return;
    for (p = 0; p < 2; ++p) {
        int first;
        if (!gPlayerInventoryOpen[p])
            continue;
        g_inv_overlay_active = 1;
        first = p == 0 ? INVENTORY_SELECTOR_TOEJAM : INVENTORY_SELECTOR_EARL;
        for (e = first; e < first + 7; ++e) {
            struct object_state *obj = &gPlayerInfo[e];
            if (!(obj->draw_flags & ENTITY_ACTIVE))
                continue;
            for (k = 0; k < obj->sprite_count && k < ENTITY_SPRITES_PER_VIEW; ++k) {
                if (obj->draw_flags & ENTITY_PRIMARY_VIEW) {
                    idx = (unsigned char)obj->primary_sprites[k];
                    if (idx > 0 && idx < TJE_SAT_RECORDS) {
                        g_inv_sprite_skip[idx] = 1;
                        g_inv_overlay_sprite[p][idx] = 1;
                    }
                }
                if (obj->draw_flags & ENTITY_SECONDARY_VIEW) {
                    idx = (unsigned char)obj->secondary_sprites[k];
                    if (idx > 0 && idx < TJE_SAT_RECORDS) {
                        g_inv_sprite_skip[idx] = 1;
                        g_inv_overlay_sprite[p][idx] = 1;
                    }
                }
            }
        }
        for (idx = 11; idx <= 22; ++idx) {
            if (side_hud_slot_owner(idx) == p + 1) {
                g_inv_sprite_skip[idx] = 1;
                g_inv_overlay_sprite[p][idx] = 1;
            }
        }
    }
}

static void render_sprites_line(int line, int x_min, int x_max, int split_hud,
                                int side_view, int side_left, int side_right,
                                int solo_view, int solo_player,
                                const uint8_t *skip_mask, const uint8_t *only_mask)
{
    memset(line_spr, 0, sizeof(line_spr));
    memset(line_hud, 0, sizeof(line_hud));
    const uint8_t *sat = tje_vdp.sat_shadow;
    int idx = 0;
    for (int steps = 0; steps < TJE_SAT_RECORDS; ++steps) {
        uint32_t rec = (uint32_t)idx * 8u;
        uint16_t yword = rd16(&sat[rec]);
        uint16_t sizeb = sat[rec + 2u];
        uint16_t link = sat[rec + 3u];
        uint16_t attr = rd16(&sat[rec + 4u]);
        uint16_t xword = rd16(&sat[rec + 6u]);
        int y = yword & 0x1FF;
        int ht = 1 + (sizeb & 3);
        int wt = 1 + ((sizeb >> 2) & 3);
        int rel = line + 128 - y;
        int skip = 0;
        int x_override = -1;
        if (skip_mask && idx < TJE_SAT_RECORDS && skip_mask[idx])
            skip = 1;
        if (only_mask && idx < TJE_SAT_RECORDS && !only_mask[idx])
            skip = 1;
        if (idx >= 1 && idx <= 10 && g_display_side_by_side &&
            (side_view || tje_vdp.split_transition >= 1)) {
            skip = 1;
        }
        if ((solo_view || netplay_solo_elevator_shared()) && idx >= 1 && idx <= 10) {
            skip = 1;
        }
        if (side_view) {
            if (idx >= 1 && idx <= 10) {
                skip = 1;
            } else if (idx >= 11 && idx <= 22) {
                int owner = side_hud_slot_owner(idx);
                if (owner != side_view) {
                    skip = 1;
                } else {
                    int yshift = (side_view == 2) ? -112 : 0;
                    rel = line + 128 - y - yshift;
                    switch (idx) {
                    case 11:
                    case 13:
                        x_override = side_right - ((((int)(xword & 0x1FF) - 128) >= 288) ? 20 : 24);
                        break;
                    case 12:
                    case 14:
                        x_override = side_right - 28;
                        break;
                    case 15:
                    case 17:
                        x_override = side_left + 6;
                        break;
                    case 16:
                    case 18:
                        x_override = side_left + 38;
                        break;
                    case 19:
                    case 20:
                        x_override = side_left - 2;
                        break;
                    case 21:
                    case 22:
                        x_override = side_right - 46;
                        break;
                    default:
                        break;
                    }
                }
            } else if (idx >= 25) {
                rel = line + 128 - y - ((side_view == 1) ? 56 : -56);
            }
        }
        if (solo_view && idx >= 25) {
            /* Solo full-height view uses the split camera Y with a -56
             * framing shift; secondary sprites carry the bottom-viewport
             * +112 Y bias, so shift them by the opposite amount. */
            rel = line + 128 - y - ((solo_player == 1) ? 56 : -56);
        }
        if (!skip && rel >= 0 && rel < ht * 8) {
            /* PC port: no Genesis 20-sprites-per-line / 320-pixel limits.
             * Widescreen gameplay also shows virtual coordinates outside the
             * original 0..319 range. Entity sprites there can carry negative
             * short X values (off the left) or X >= 512 (off the right); keep
             * the full signed coordinate so the 9-bit hardware field cannot
             * wrap an off-screen sprite onto the opposite edge while scrolling. */
            int xpos;
            if (tje_vdp.wide_active)
                xpos = (int)(int16_t)xword - 128;
            else
                xpos = (int)(xword & 0x1FF) - 128;
            int wpx = wt * 8;
            /* The fixed player-chain sprites 1..10 are the 320px split-screen
             * divider band. In widescreen top/bottom split mode repeat that
             * band across the output width; side-by-side draws its own
             * vertical divider and filters these slots above. */
            int divider_band = tje_vdp.wide_active &&
                               (gSplitScreenEnabled || tje_vdp.split_transition == 2) &&
                               idx >= 1 && idx <= 10 && !netplay_solo_elevator_shared();
            int first_draw_x = divider_band ? xpos - 320 : xpos;
            int last_draw_x = divider_band ? xpos + 320 : xpos;
            if (x_override >= 0)
                xpos = x_override;
            if (!divider_band) {
                first_draw_x = xpos;
                last_draw_x = xpos;
            }
            for (int draw_x = first_draw_x; draw_x <= last_draw_x; draw_x += 320) {
                if (draw_x + wpx <= x_min || draw_x >= x_max)
                    continue;
                uint32_t priority = (attr & 0x8000) ? 0x40 : 0;
                uint32_t palette = (attr >> 13) & 3;
                uint32_t vflip = (attr >> 12) & 1;
                uint32_t hflip = (attr >> 11) & 1;
                uint32_t base_tile = attr & 0x07FF;
                int logical_row = rel >> 3;
                int ty = rel & 7;
                if (vflip) {
                    logical_row = ht - 1 - logical_row;
                    ty = 7 - ty;
                }
                /* HUD/status sprites live in fixed chain slots 11..22. When the
                 * frame is composited the modern way they are drawn after the
                 * playfield and HUD panel instead of in hardware link order. */
                uint8_t *dst_line = (split_hud && !side_view && idx >= 11 && idx <= 22) ? line_hud : line_spr;
                for (int lx = 0; lx < wpx; ++lx) {
                    int sx = draw_x + lx;
                    int di = sx - x_min;
                    if (di < 0 || di >= (x_max - x_min)) continue;
                    if (dst_line[di] & 0x80) continue;
                    int logical_col = lx >> 3;
                    int tx = lx & 7;
                    if (hflip) {
                        logical_col = wt - 1 - logical_col;
                        tx = 7 - tx;
                    }
                    uint32_t tile = (base_tile + (uint32_t)logical_row +
                                     (uint32_t)logical_col * (uint32_t)ht) & 0x07FF;
                    uint8_t b = sprite_pattern_byte(tile, (uint32_t)(ty << 2) + (uint32_t)(tx >> 1));
                    uint32_t color = (tx & 1) ? (b & 0x0F) : (b >> 4);
                    if (color)
                        dst_line[di] = (uint8_t)(0x80 | priority | (palette << 4) | color);
                }
            }
        }
        idx = link;
        if (idx == 0 || idx >= TJE_SAT_RECORDS)
            break;
    }
}

typedef struct {
    int plane_a_base;
    int override_scroll;
    int scroll_x_a, scroll_y_a, scroll_x_b, scroll_y_b;
    int side_view, side_left, side_right;
    int solo_view, solo_player;
    const uint8_t *sprite_skip;
    const uint8_t *sprite_only;
    int dst_x;
    int force_black;
    int no_window;
} RenderLineOpts;

static void render_scanline(int line, int x_min, int width, int wide, int hud_overlay,
                            const RenderLineOpts *opt)
{
    const int ste = (tje_vdp.regs[12] & 0x08) != 0;
    const int h40 = (tje_vdp.regs[12] & 1) != 0;
    static const uint8_t shift_table[4] = { 6, 7, 0, 8 };
    static const uint8_t col_mask_table[4] = { 0x0F, 0x1F, 0x0F, 0x3F };
    static const uint16_t row_mask_table[4] = { 0x0FF, 0x1FF, 0x2FF, 0x3FF };
    uint32_t shift = shift_table[tje_vdp.regs[16] & 3];
    uint32_t col_mask = col_mask_table[tje_vdp.regs[16] & 3];
    uint32_t row_mask = row_mask_table[(tje_vdp.regs[16] >> 4) & 3];
    uint32_t ntab = (uint32_t)(tje_vdp.regs[2] << 10) & 0xE000u;
    if (opt && opt->plane_a_base >= 0)
        ntab = (uint32_t)opt->plane_a_base & 0xFFFFu;
    uint32_t ntbb = (uint32_t)(tje_vdp.regs[4] << 13) & 0xE000u;
    uint32_t ntwb = h40 ? ((uint32_t)(tje_vdp.regs[3] << 10) & 0xF000u)
                        : ((uint32_t)(tje_vdp.regs[3] << 10) & 0xF800u);
    uint32_t hscb = (uint32_t)(tje_vdp.regs[13] << 10) & 0xFC00u;
    int hscroll_mode = tje_vdp.regs[11] & 3;
    static const uint8_t hscroll_mask_table[4] = { 0x00, 0x07, 0xF8, 0xFF };
    uint32_t hofs = hscb + (((uint32_t)line & hscroll_mask_table[hscroll_mode]) << 2);
    int hsA = (int)(int16_t)rd16(&tje_vdp.vram[hofs & 0xFFFF]);
    int hsB = (int)(int16_t)rd16(&tje_vdp.vram[(hofs + 2) & 0xFFFF]);
    int vsA = (int)(int16_t)rd16(&tje_vdp.vsram[0]);
    int vsB = (int)(int16_t)rd16(&tje_vdp.vsram[2]);
    if (opt && opt->override_scroll) {
        hsA = opt->scroll_x_a;
        hsB = opt->scroll_x_b;
        vsA = opt->scroll_y_a;
        vsB = opt->scroll_y_b;
    }
    /* 2-cell vertical scroll mode (not used by this game, but supported). */
    int vertical_per_column = (tje_vdp.regs[11] & 0x04) != 0;
    int no_window = opt ? opt->no_window : 0;
    int dst_x = opt ? opt->dst_x : 0;

    int win_full, win_x0, win_x1;
    compute_window_clip(line, &win_full, &win_x0, &win_x1);

    if (!(tje_vdp.regs[1] & 0x40)) {
        /* Display disabled -> backdrop colour. */
        uint16_t *dst = &tje_vdp.frame[(size_t)line * (size_t)tje_vdp.frame_w + (size_t)dst_x];
        for (int x = 0; x < width; ++x) dst[x] = pixel_out[0x40];
        return;
    }

    int win_start = ((tje_vdp.regs[18] & 0x1F) << 3);
    int hud_bottom = win_start + 32; /* the 4x8 HUD panel rows; the 8px strip below shows the playfield */
    int ship_window_scene = (g_scene_widescreen == 4 || g_scene_widescreen == 5);
    for (int x = 0; x < width; ++x) {
        int sx = x + x_min;
        int in_left = (sx >= 0 && sx < TJE_SCREEN_W);
        int plane_vsA = vsA, plane_vsB = vsB;
        if (vertical_per_column) {
            int col = (in_left ? sx : 0) / 16;
            if (col > 19) col = 19;
            if (col < 0) col = 0;
            plane_vsA = (int)(int16_t)rd16(&tje_vdp.vsram[(col * 4) & 0x7E]);
            plane_vsB = (int)(int16_t)rd16(&tje_vdp.vsram[(col * 4 + 2) & 0x7E]);
        }
        uint8_t pixA, pixB;
        int bottom_window_filler = !no_window && (tje_vdp.regs[18] & 0x80) && line >= 216;
        int show_window = !no_window &&
                          window_covers(line, sx, win_full, win_x0, win_x1) &&
                          (in_left || (ship_window_scene && wide));
        if (!hud_overlay && !bottom_window_filler && show_window) {
            uint32_t row = ((uint32_t)line >> 3);
            int scol = sx >= 0 ? (sx >> 3) : -(((-sx) + 7) >> 3);
            uint32_t col = (uint32_t)scol & 63u;
            uint32_t row_stride = h40 ? 128u : 128u;
            uint32_t off = (ntwb + row * row_stride + col * 2) & 0xFFFF;
            uint16_t attr = rd16(&tje_vdp.vram[off]);
            uint32_t priority = (attr & 0x8000) ? 0x40 : 0;
            uint32_t palette = (attr >> 13) & 3;
            uint32_t vflip = (attr >> 12) & 1;
            uint32_t hflip = (attr >> 11) & 1;
            uint32_t tile = attr & 0x07FF;
            uint32_t tx = (uint32_t)sx & 7, ty = (uint32_t)line & 7;
            if (hflip) tx = 7 - tx;
            if (vflip) ty = 7 - ty;
            uint32_t pat = ((tile << 5) + (ty << 2) + (tx >> 1)) & 0xFFFF;
            uint8_t b = tje_vdp.vram[pat];
            uint32_t color = (tx & 1) ? (b & 0x0F) : (b >> 4);
            pixA = (uint8_t)(priority | (palette << 4) | color);
        } else {
            int sample_x = sx;
            pixA = sample_plane(1, line, sample_x, hsA, (int)ntab, col_mask, row_mask, shift, plane_vsA);
        }
        /* Sample plane B across the full widescreen width too: on starfield
         * levels it is the tiled background behind the playfield plane. */
        pixB = sample_plane(0, line, sx, hsB, (int)ntbb, col_mask, row_mask, shift, plane_vsB);
        line_bg[x] = ste ? lut_bg_ste[((uint32_t)pixB << 8) | pixA]
                         : lut_bg[((uint32_t)pixB << 8) | pixA];
    }

    /* Widescreen split transition: after the wipe, the original game shows
     * both characters moving over a full-screen black window plane. Extend
     * that black background across the widescreen margins while keeping the
     * sprites visible; the 4:3 path is untouched. Side-by-side uses the same
     * black character-move phase in both aspect ratios. */
    if ((opt && opt->force_black) || (wide && tje_vdp.split_transition == 2))
        memset(line_bg, 0, (size_t)width);

    render_sprites_line(line, x_min, x_min + width, hud_overlay,
                        opt ? opt->side_view : 0,
                        opt ? opt->side_left : 0,
                        opt ? opt->side_right : 0,
                        opt ? opt->solo_view : 0,
                        opt ? opt->solo_player : 0,
                        opt ? opt->sprite_skip : NULL,
                        opt ? opt->sprite_only : NULL);
    uint16_t *dst = &tje_vdp.frame[(size_t)line * (size_t)tje_vdp.frame_w + (size_t)dst_x];
    for (int x = 0; x < width; ++x) {
        uint8_t bg = line_bg[x];
        uint8_t sb = line_spr[x];
        uint8_t px;
        if (ste) {
            px = lut_bgobj_ste[((uint32_t)bg << 8) | sb];
        } else {
            px = lut_bgobj[((uint32_t)bg << 8) | sb];
        }
        if (hud_overlay) {
            /* Modern compositing: background -> all playfield sprites -> HUD
             * panel -> HUD sprites. The HUD panel is 32 pixels high and sits
             * above the bottom 8-pixel strip, which now shows the playfield. */
            int sx = x + x_min;
            if (line >= win_start && line < hud_bottom && sx >= 0 && sx < TJE_SCREEN_W) {
                uint32_t row = (uint32_t)line >> 3;
                uint32_t col = (uint32_t)sx >> 3;
                uint32_t off = (ntwb + row * 128u + col * 2) & 0xFFFF;
                uint16_t attr = rd16(&tje_vdp.vram[off]);
                uint32_t palette = (attr >> 13) & 3;
                uint32_t vflip = (attr >> 12) & 1;
                uint32_t hflip = (attr >> 11) & 1;
                uint32_t tile = attr & 0x07FF;
                uint32_t tx = (uint32_t)sx & 7, ty = (uint32_t)line & 7;
                if (hflip) tx = 7 - tx;
                if (vflip) ty = 7 - ty;
                uint32_t pat = ((tile << 5) + (ty << 2) + (tx >> 1)) & 0xFFFF;
                uint8_t b = tje_vdp.vram[pat];
                uint32_t color = (tx & 1) ? (b & 0x0F) : (b >> 4);
                /* Keep the HUD at the original normal (priority) brightness;
                 * without the 0x40 bit the shadow/highlight compositor treats
                 * the opaque HUD panel as shadowed and halves its intensity. */
                if (color) px = (uint8_t)(0x40 | (palette << 4) | color);
            }
            if (line_hud[x]) px = line_hud[x];
        }
        dst[x] = pixel_out[px];
    }
}

/* Extend the elevator ride's repeating 8-column background pattern across the
 * full 64-column plane so widescreen margins show the same scrolling backdrop
 * instead of being stretched or left stale. */
static void ws_extend_elevator_plane(void)
{
    uint32_t base = ((uint32_t)tje_vdp.regs[2] << 10) & 0xE000u;
    for (int row = 0; row < 32; ++row) {
        for (int col = 0; col < 64; ++col) {
            uint16_t tile = rd16(&tje_vdp.vram[(base + (uint32_t)row * 128u + (uint32_t)(col & 7) * 2u) & 0xFFFF]);
            wr16(&tje_vdp.vram[(base + (uint32_t)row * 128u + (uint32_t)col * 2u) & 0xFFFF], tile);
        }
    }
}

int tje_hw_widescreen_active(void)
{
    return tje_vdp.wide_active;
}

void tje_hw_set_scene_widescreen(int mode)
{
    g_scene_widescreen = mode;
}

void tje_native_set_display_widescreen(int enabled)
{
    g_display_widescreen = enabled ? 1 : 0;
}

void tje_native_set_display_side_by_side(int enabled)
{
    g_display_side_by_side = enabled ? 1 : 0;
}

int tje_hw_scene_widescreen_enabled(void)
{
    return g_scene_widescreen != 0 && g_display_widescreen != 0;
}

int tje_native_scene_widescreen(void)
{
    return g_scene_widescreen;
}

int tje_vdp_scene_widescreen_get(void)
{
    return g_scene_widescreen;
}

void tje_vdp_scene_widescreen_set(int mode)
{
    g_scene_widescreen = mode;
}

int tje_native_elevator_ride_active(void)
{
    return gVBlankFunc == ElevatorRideVBlank;
}

/* Netplay single-view mode falls back to the ordinary two-player screen for
 * modal/global states: inventory windows, map/ship screens, randomizer and
 * synchronous loops, life-request prompts, elevator rides (shared full-screen
 * ride), cutscenes/menus, final level, survivor and transitions. */
static int netplay_solo_fallback_active(void)
{
    int lvl1, lvl2;
    if (!g_netplay_solo_view)
        return 0;
    if (tje_vdp.z80_ram[TJE_NETPLAY_MODAL_Z80_OFF])
        return 1;
    if (gPlayerInventoryOpen[0] || gPlayerInventoryOpen[1])
        return 1;
    if (gInventoryRedrawPhase)
        return 1;
    if (gVBlankFunc != 0)
        return 1;
    if (g_scene_widescreen != 0)
        return 1;
    if (tje_vdp_window_fullscreen())
        return 1;
    if (tje_vdp.split_transition != 0)
        return 1;
    if (gLifeRequestPending != 0)
        return 1;
    if (gPlayerLives[0] < 0 || gPlayerLives[1] < 0)
        return 1;
    lvl1 = (int)(signed char)gPlayer1MapLevel;
    lvl2 = (int)(signed char)gPlayer2MapLevel;
    if (lvl1 < 1 || lvl1 > 25 || lvl2 < 1 || lvl2 > 25)
        return 1;
    return 0;
}

int tje_hw_netplay_solo_view(void)
{
    return g_netplay_solo_view;
}

int tje_hw_netplay_full_view(void)
{
    return g_netplay_solo_view && !netplay_solo_fallback_active();
}

int tje_hw_netplay_solo_hud(void)
{
    return g_netplay_solo_view && !netplay_solo_fallback_active();
}

void TjeNetplayModalPush(void)
{
    uint8_t *p;
    if (!g_netplay_solo_view)
        return;
    p = &tje_vdp.z80_ram[TJE_NETPLAY_MODAL_Z80_OFF];
    if (*p < 255u)
        ++*p;
}

void TjeNetplayModalPop(void)
{
    uint8_t *p;
    if (!g_netplay_solo_view)
        return;
    p = &tje_vdp.z80_ram[TJE_NETPLAY_MODAL_Z80_OFF];
    if (*p)
        --*p;
}

/* Called at each VBlank: when shared-style HUD vs split-style HUD changes,
 * request a deterministic redraw through the game's normal HUD path. */
void TjeNetplayHudTick(void)
{
    uint8_t *slot = &tje_vdp.z80_ram[TJE_NETPLAY_HUDMODE_Z80_OFF];
    if (!g_netplay_solo_view) {
        *slot = 0;
        return;
    }
    uint8_t desired = tje_hw_netplay_solo_hud() ? 1u : 0u;
    if (*slot != desired) {
        *slot = desired;
        gHudRedrawPending = 1;
    }
}

void tje_native_set_netplay_view(int solo_view, int view_player)
{
    g_netplay_solo_view = solo_view ? 1 : 0;
    g_netplay_view_player = view_player ? 1 : 0;
}

static void ws_fill_plane(uint16_t vram_base, const unsigned short *map, int level,
                          uint16_t cam_x, uint16_t cam_y, uint16_t attrs);

static int side_gameplay_render_active(void)
{
    int lvl1 = (int)(signed char)gPlayer1MapLevel;
    int lvl2 = (int)(signed char)gPlayer2MapLevel;
    if (!g_display_side_by_side || !gSplitScreenEnabled)
        return 0;
    if (gVBlankFunc != 0 || g_scene_widescreen != 0 || !gVBlankGraphicsEnabled)
        return 0;
    if (tje_vdp_window_fullscreen())
        return 0;
    if (lvl1 < 1 || lvl1 > 25 || lvl2 < 1 || lvl2 > 25)
        return 0;
    return 1;
}

static void side_fill_planes(void)
{
    int lvl1 = (int)(signed char)gPlayer1MapLevel;
    int lvl2 = (int)(signed char)gPlayer2MapLevel;
    if (lvl1 < 1 || lvl1 > 26) lvl1 = 1;
    if (lvl2 < 1 || lvl2 > 26) lvl2 = 1;
    ws_fill_plane(0xA000, &gPlayer1LevelMap[0][0], lvl1,
                  (uint16_t)gCamera1CommittedX,
                  (uint16_t)((int)gCamera1CommittedY - 56),
                  gCameraTileAttributes);
    ws_fill_plane(0xC000, &gPlayer2LevelMap[0][0], lvl2,
                  (uint16_t)gCamera2CommittedX,
                  (uint16_t)((int)gCamera2CommittedY - 56),
                  gCameraTileAttributes);
}

static uint16_t divider_cram_rgb(int color)
{
    uint16_t raw = rd16(&tje_vdp.cram[((uint32_t)color & 15u) * 2u]);
    uint32_t data9 = ((raw & 0xE00u) >> 3) | ((raw & 0xE0u) >> 2) | ((raw & 0x0Eu) >> 1);
    return pixel_lut[1][data9];
}

/* Vertical divider: 8px wide, the original split divider band rotated a
 * quarter turn so its tile pattern and alternating flips match the top/bottom
 * bar in the selected palette. */
static void draw_vertical_divider(int width)
{
    int x0 = width / 2 - 4;
    uint16_t colors[16];
    for (int c = 0; c < 16; ++c)
        colors[c] = divider_cram_rgb(c);
    for (int y = 0; y < TJE_SCREEN_H; ++y) {
        uint16_t *dst = &tje_vdp.frame[(size_t)y * (size_t)tje_vdp.frame_w];
        int seg = (y / 32) & 1;
        int local_x = y & 31;
        for (int bx = 0; bx < 8; ++bx) {
            int x = x0 + bx;
            if (x < 0 || x >= width)
                continue;
            int col = local_x >> 3;
            int tx = local_x & 7;
            int ty = 7 - bx;
            if (seg) {
                col = 3 - col;
                tx = 7 - tx;
                ty = 7 - ty;
            }
            uint8_t b = sprite_pattern_byte((uint32_t)(0x5a9 + col),
                                            (uint32_t)((ty << 2) + (tx >> 1)));
            int color = (tx & 1) ? (b & 0x0F) : (b >> 4);
            if (color)
                dst[x] = colors[color];
        }
    }
}

static void render_side_gameplay(int wide)
{
    int width = wide ? TJE_WIDE_W : TJE_SCREEN_W;
    int half = width / 2;
    int left = (TJE_SCREEN_W - half) / 2;
    int right = left + half;
    uint8_t *sat = tje_vdp.sat_shadow;
    uint8_t saved23 = sat[23u * 8u + 3u];
    uint8_t saved24 = sat[24u * 8u + 3u];
    RenderLineOpts o;

    sat[23u * 8u + 3u] = gPrimaryViewportUploadedLink;
    sat[24u * 8u + 3u] = 127;
    for (int row = 0; row < TJE_SCREEN_H; ++row) {
        memset(&o, 0, sizeof(o));
        o.plane_a_base = 0xA000;
        o.override_scroll = 1;
        o.scroll_x_a = -((int)gCamera1CommittedX);
        o.scroll_y_a = ((int)gCamera1CommittedY) - 56;
        o.scroll_x_b = o.scroll_x_a / 2;
        o.scroll_y_b = o.scroll_y_a / 2;
        o.side_view = 1;
        o.side_left = left;
        o.side_right = right;
        o.sprite_skip = g_inv_overlay_active ? g_inv_sprite_skip : NULL;
        o.dst_x = 0;
        o.no_window = 1;
        render_scanline(row, left, half, wide, 0, &o);
    }

    sat[23u * 8u + 3u] = 24;
    sat[24u * 8u + 3u] = gSecondaryViewportUploadedLink;
    for (int row = 0; row < TJE_SCREEN_H; ++row) {
        memset(&o, 0, sizeof(o));
        o.plane_a_base = 0xC000;
        o.override_scroll = 1;
        o.scroll_x_a = -((int)gCamera2CommittedX);
        o.scroll_y_a = ((int)gCamera2CommittedY) - 56;
        o.scroll_x_b = o.scroll_x_a / 2;
        o.scroll_y_b = o.scroll_y_a / 2;
        o.side_view = 2;
        o.side_left = left;
        o.side_right = right;
        o.sprite_skip = g_inv_overlay_active ? g_inv_sprite_skip : NULL;
        o.dst_x = half;
        o.no_window = 1;
        render_scanline(row, left, half, wide, 0, &o);
    }
    sat[23u * 8u + 3u] = saved23;
    sat[24u * 8u + 3u] = saved24;
}

#define INV_PANEL_W 216
#define INV_PANEL_H 120
#define INV_PANEL_BASE_ROW_P2 16

/* Narrow inventory-style panel geometry for side-by-side split screen.
 * The game writes a 27x15 tile panel; widescreen shows it at 1:1 in each
 * player's own half (27 columns = 216px, with the 8px central divider drawn
 * over the inner border column), while 4:3 scales it horizontally to the
 * 160px half-width so it still fits entirely inside that player's viewport. */
static void inventory_panel_rect(int width, int player, int *x0, int *w, int *y0)
{
    if (width == TJE_WIDE_W) {
        *x0 = player == 0 ? 0 : width - INV_PANEL_W;
        *w = INV_PANEL_W;
    } else {
        *x0 = player == 0 ? 0 : width / 2;
        *w = width / 2;
    }
    *y0 = player == 0 ? 0 : 104;
}

static void draw_inventory_window_background(int width, int player, int x0, int w, int y0)
{
    int base_row = player == 0 ? 0 : INV_PANEL_BASE_ROW_P2;
    uint32_t ntwb = (uint32_t)(tje_vdp.regs[3] << 10) & 0xF000u;
    for (int dy = 0; dy < INV_PANEL_H; ++dy) {
        int sy = y0 + dy;
        int row = base_row + (dy >> 3);
        int ty = dy & 7;
        uint16_t *dst;
        if (sy < 0 || sy >= TJE_SCREEN_H)
            continue;
        dst = &tje_vdp.frame[(size_t)sy * (size_t)tje_vdp.frame_w];
        for (int dx = 0; dx < w; ++dx) {
            int lx = (w == INV_PANEL_W) ? dx : (dx * INV_PANEL_W) / w;
            int col = lx >> 3;
            int tx = lx & 7;
            int sx = x0 + dx;
            uint16_t attr;
            uint32_t palette, vflip, hflip, tile, py, px, pat, color;
            uint8_t b, pix;
            if (sx < 0 || sx >= width)
                continue;
            attr = rd16(&tje_vdp.vram[(ntwb + (uint32_t)row * 128u +
                                      (uint32_t)col * 2u) & 0xFFFFu]);
            palette = (attr >> 13) & 3u;
            vflip = (attr >> 12) & 1u;
            hflip = (attr >> 11) & 1u;
            tile = attr & 0x07FFu;
            py = (uint32_t)ty;
            px = (uint32_t)tx;
            if (vflip)
                py = 7u - py;
            if (hflip)
                px = 7u - px;
            pat = ((tile << 5) + (py << 2) + (px >> 1)) & 0xFFFFu;
            b = tje_vdp.vram[pat];
            color = (px & 1u) ? (b & 0x0F) : (b >> 4);
            if (!color)
                continue;
            pix = (uint8_t)(((attr & 0x8000u) ? 0x40u : 0u) |
                            (palette << 4) | color);
            dst[sx] = pixel_out[pix];
        }
    }
}

static void render_inventory_overlay(int wide, int player)
{
    int width = wide ? TJE_WIDE_W : TJE_SCREEN_W;
    int x0, w, y0;
    uint8_t *sat = tje_vdp.sat_shadow;
    uint8_t saved23 = sat[23u * 8u + 3u];
    uint8_t saved24 = sat[24u * 8u + 3u];

    inventory_panel_rect(width, player, &x0, &w, &y0);
    draw_inventory_window_background(width, player, x0, w, y0);
    if (player == 0) {
        sat[23u * 8u + 3u] = gPrimaryViewportUploadedLink;
        sat[24u * 8u + 3u] = 127;
    } else {
        sat[23u * 8u + 3u] = 24;
        sat[24u * 8u + 3u] = gSecondaryViewportUploadedLink;
    }
    for (int dy = 0; dy < INV_PANEL_H; ++dy) {
        int sy = y0 + dy;
        uint16_t *dst;
        if (sy < 0 || sy >= TJE_SCREEN_H)
            continue;
        dst = &tje_vdp.frame[(size_t)sy * (size_t)tje_vdp.frame_w];
        render_sprites_line(sy, 0, INV_PANEL_W, 0, 0, 0, 0, 0, 0,
                            NULL, g_inv_overlay_sprite[player]);
        for (int dx = 0; dx < w; ++dx) {
            int lx = (w == INV_PANEL_W) ? dx : (dx * INV_PANEL_W) / w;
            int sx = x0 + dx;
            uint8_t px = line_spr[lx];
            if (sx < 0 || sx >= width)
                continue;
            if (px & 0x80u)
                dst[sx] = pixel_out[0x80u | (px & 0x3Fu)];
        }
    }
    sat[23u * 8u + 3u] = saved23;
    sat[24u * 8u + 3u] = saved24;
}
/* Netplay solo view: render the local player's full-screen single-player-like
 * viewport from the split-screen camera/plane data, with the combined
 * two-player HUD overlaid across the center bottom. */
static void render_solo_view(int wide)
{
    int width = wide ? TJE_WIDE_W : TJE_SCREEN_W;
    int x_min = wide ? -TJE_WIDE_EXTRA : 0;
    int view = g_netplay_view_player ? 1 : 0;
    int cam_x = view == 0 ? (int)gCamera1CommittedX : (int)gCamera2CommittedX;
    int cam_y = view == 0 ? (int)gCamera1CommittedY : (int)gCamera2CommittedY;
    uint8_t *sat = tje_vdp.sat_shadow;
    uint8_t saved23 = sat[23u * 8u + 3u];
    uint8_t saved24 = sat[24u * 8u + 3u];
    RenderLineOpts o;

    if (view == 0) {
        sat[23u * 8u + 3u] = gPrimaryViewportUploadedLink;
        sat[24u * 8u + 3u] = 127;
    } else {
        sat[23u * 8u + 3u] = 24;
        sat[24u * 8u + 3u] = gSecondaryViewportUploadedLink;
    }
    for (int row = 0; row < TJE_SCREEN_H; ++row) {
        memset(&o, 0, sizeof(o));
        o.plane_a_base = view == 0 ? 0xA000 : 0xC000;
        o.override_scroll = 1;
        o.scroll_x_a = -cam_x;
        o.scroll_y_a = cam_y - 56;
        o.scroll_x_b = o.scroll_x_a / 2;
        o.scroll_y_b = o.scroll_y_a / 2;
        o.solo_view = 1;
        o.solo_player = view + 1;
        o.no_window = 0;
        render_scanline(row, x_min, width, wide, 1, &o);
    }
    sat[23u * 8u + 3u] = saved23;
    sat[24u * 8u + 3u] = saved24;
}

void tje_vdp_render_frame(int widescreen)
{
    int wide = widescreen ? 1 : 0;
    int width = wide ? TJE_WIDE_W : TJE_SCREEN_W;
    int x_min = wide ? -TJE_WIDE_EXTRA : 0;
    int scene_mode = tje_native_scene_widescreen();
    int side_cfg = g_display_side_by_side != 0;
    build_inventory_sprite_filters();
    int side_wipe = side_cfg && tje_vdp.split_transition == 1;
    int side_move = side_cfg && tje_vdp.split_transition == 2;
    int solo_render = g_netplay_solo_view && tje_hw_netplay_full_view() &&
                      gSplitScreenEnabled && scene_mode == 0 &&
                      !tje_native_elevator_ride_active();
    int side_gameplay = solo_render ? 0 : side_gameplay_render_active();
    if (wide && (scene_mode == 2 || scene_mode == 4 || scene_mode == 5 ||
                 scene_mode == 7 || scene_mode == 8))
        x_min = -TJE_WIDE_EXTRA + 4; /* tile-aligned 48px left / 56px right view */
    tje_vdp.wide_active = wide;
    tje_vdp.frame_w = width;
    tje_vdp.frame_h = TJE_SCREEN_H;
    if (wide) {
        if (tje_vdp.split_transition == 1 && !side_cfg) {
            /* Top/bottom wipe: leave the full-width plane-A rows written by
             * AnimateSplitScreenWipe intact instead of refilling margins. */
        } else if (scene_mode == 8) {
            /* Final level keeps its scrolling map terrain behind a fixed nested border. */
            tje_vdp_ws_update_vram();
        } else if (scene_mode) {
            /* Sega logo / intro / ending / ship / menu scenes own their full-width planes. */
        } else if (solo_render) {
            /* Netplay solo view fills both player planes below. */
        } else if (side_gameplay || side_move) {
            /* Side-by-side fills both full-height views itself. */
        } else if (tje_native_elevator_ride_active()) {
            ws_extend_elevator_plane();
        } else {
            tje_vdp_ws_update_vram();
        }
    }
    if (solo_render || side_gameplay)
        side_fill_planes();
    build_pixel_out();

    if (solo_render) {
        render_solo_view(wide);
        return;
    }
    if (side_gameplay) {
        render_side_gameplay(wide);
        if (g_inv_overlay_active) {
            if (gPlayerInventoryOpen[0])
                render_inventory_overlay(wide, 0);
            if (gPlayerInventoryOpen[1])
                render_inventory_overlay(wide, 1);
        }
        draw_vertical_divider(wide ? TJE_WIDE_W : TJE_SCREEN_W);
        return;
    }

    /* The 40-line bottom window is the status/HUD panel. For gameplay we
     * composite the playfield first and the HUD on top as a modern renderer
     * would; full-screen windows (menus/map/inventory) keep their plane
     * replacement order. */
    int hud_overlay = !gSplitScreenEnabled &&
                      (tje_vdp.regs[18] & 0x80) &&
                      (((tje_vdp.regs[18] & 0x1F) << 3) >= 128);

    int hblank_done = 0;
    int hline = tje_vdp.regs[10] & 0xFF;
    /* In top/bottom split-screen the game skips updating a viewport's VDP
     * scroll/base registers while that player's inventory window covers the
     * half, leaving stale values from the other viewport. Drive the widescreen
     * margins behind an inventory window from that player's own terrain plane
     * and camera while the native renderer fills the fallback layout. */
    int split_inv_primary = scene_mode == 0 && gSplitScreenEnabled &&
                            gPlayerInventoryOpen[0] != 0;
    int split_inv_secondary = scene_mode == 0 && gSplitScreenEnabled &&
                              gPlayerInventoryOpen[1] != 0;
    for (int line = 0; line < TJE_SCREEN_H; ++line) {
        /* Split-screen still switches viewports at the HBlank boundary; normal
         * full-screen gameplay no longer mutates sprite/scroll state mid-frame. */
        int viewport_split = (gSplitScreenEnabled && !netplay_solo_elevator_shared()) ||
                             gPlayerInventoryOpen[0] || gPlayerInventoryOpen[1];
        if (!hblank_done && viewport_split && tje_irq_enabled &&
            (tje_vdp.regs[0] & 0x10) && line == hline) {
            hblank_done = 1;
            HandleHBlank();
        }
        RenderLineOpts opt;
        const RenderLineOpts *op = NULL;
        if (side_move) {
            memset(&opt, 0, sizeof(opt));
            opt.force_black = 1;
            op = &opt;
        } else if (split_inv_primary && line < TJE_SCREEN_H / 2) {
            memset(&opt, 0, sizeof(opt));
            opt.plane_a_base = 0xA000;
            opt.override_scroll = 1;
            opt.scroll_x_a = -((int)gCamera1CommittedX);
            opt.scroll_y_a = (int)gCamera1CommittedY;
            opt.scroll_x_b = opt.scroll_x_a / 2;
            opt.scroll_y_b = opt.scroll_y_a / 2;
            op = &opt;
        } else if (split_inv_secondary && line >= TJE_SCREEN_H / 2) {
            memset(&opt, 0, sizeof(opt));
            opt.plane_a_base = 0xC000;
            opt.override_scroll = 1;
            opt.scroll_x_a = -((int)gCamera2CommittedX);
            opt.scroll_y_a = (int)gCamera2CommittedY - (TJE_SCREEN_H / 2);
            opt.scroll_x_b = opt.scroll_x_a / 2;
            opt.scroll_y_b = (int)gCamera2CommittedY / 2 - (TJE_SCREEN_H / 2);
            op = &opt;
        }
        render_scanline(line, x_min, width, wide, hud_overlay, op);
    }
    if (side_wipe) {
        int inset = g_side_wipe_inset;
        if (inset > width / 2)
            inset = width / 2;
        if (inset > 0) {
            for (int y = 0; y < TJE_SCREEN_H; ++y) {
                uint16_t *dst = &tje_vdp.frame[(size_t)y * (size_t)tje_vdp.frame_w];
                memset(dst, 0, (size_t)inset * sizeof(uint16_t));
                memset(dst + width - inset, 0, (size_t)inset * sizeof(uint16_t));
            }
        }
    }
    if (side_move)
        draw_vertical_divider(width);
    if (!hblank_done && tje_irq_enabled && (tje_vdp.regs[0] & 0x10) && hline == 0xFF) {
        /* no active-area line match */
    }
}

/* ------------------------------------------------------------------------- */
/* Widescreen terrain name-table fill (decompiled metatile lookup logic)      */
/* ------------------------------------------------------------------------- */

static uint16_t ws_level_tile(uint8_t metatile, int tile_row, int tile_col)
{
    if (metatile & 0x80) {
        metatile &= 0x7F;
        if (metatile >= 122) return 0;
        if (tile_col < 0) tile_col = 0;
        return (uint16_t)(LevelMetatileMaps[metatile][tile_row][15 - tile_col] ^ 0x0800);
    }
    if (metatile >= 122) return 0;
    return LevelMetatileMaps[metatile][tile_row][tile_col];
}

static uint16_t ws_overlay_tile(uint8_t metatile, int tile_row, int tile_col)
{
    int index;
    uint16_t tile;
    if (metatile & 0x10) {
        metatile &= 0x0F;
        index = (int)metatile - 1;
        if (index < 0 || index >= 15) return 0;
        tile = OverlayMetatileMaps[index][tile_row][15 - tile_col];
        if (tile) tile ^= 0x0800;
        return tile;
    }
    index = (int)metatile - 1;
    if (index < 0 || index >= 15) return 0;
    return OverlayMetatileMaps[index][tile_row][tile_col];
}

static uint16_t ws_compute_tile(const unsigned short *map, int level, int world_col,
                                int world_row, uint16_t attrs)
{
    int map_x = world_col >> 4;
    int tile_col = world_col & 15;
    int map_row = world_row >> 3;
    int tile_row = world_row & 7;
    int wraps = (level == 1 || level == 26);
    uint16_t tile = 0;
    uint8_t metatile;
    if (world_col < 0 || map_row < 1 || map_row > 26 || map_x < 1 || map_x > 19 || world_col >= 336) {
        if (!wraps) return attrs;
        metatile = 82;
    } else {
        uint16_t cell = map[(map_row - 1) * 19 + (map_x - 1)];
        uint8_t overlay = (uint8_t)((cell & 0x1F00) >> 8);
        if (overlay) tile = ws_overlay_tile(overlay, tile_row, tile_col);
        if (!tile) {
            metatile = (uint8_t)(cell & 0xFF);
            tile = ws_level_tile(metatile, tile_row, tile_col);
        } else return (uint16_t)(tile | attrs);
    }
    if (!tile) tile = ws_level_tile(metatile, tile_row, tile_col);
    return (uint16_t)(tile | attrs);
}

static void ws_fill_plane(uint16_t vram_base, const unsigned short *map, int level,
                          uint16_t cam_x, uint16_t cam_y, uint16_t attrs)
{
    int base_col = ((int)(int16_t)cam_x) >> 3;
    int top_row = ((int)(int16_t)cam_y) >> 3;
    for (int k = 0; k < 64; ++k) {
        int world_col = base_col - 16 + k;
        int plane_col = world_col & 63;
        for (int t = 0; t < 32; ++t) {
            int world_row = top_row + t;
            int plane_row = world_row & 31;
            uint16_t tile = (map == 0 && level <= 0) ? attrs
                : ws_compute_tile(map, level, world_col, world_row, attrs);
            uint32_t off = ((uint32_t)vram_base + (uint32_t)plane_row * 128u + (uint32_t)plane_col * 2u) & 0xFFFE;
            /* Gameplay may clear a terrain tile's priority bit at runtime
             * (for example around a player falling past hanging earth).
             * Preserve that cleared priority while the computed tile still
             * matches the tile actually in VRAM. */
            uint16_t existing = rd16(&tje_vdp.vram[off]);
            if ((existing & 0x7FFFu) == (tile & 0x7FFFu))
                tile = (uint16_t)((tile & 0x7FFFu) | (existing & 0x8000u));
            wr16(&tje_vdp.vram[off], tile);
        }
    }
}

void tje_vdp_ws_update_vram(void)
{
    int lvl1 = (int)(signed char)gPlayer1MapLevel;
    int lvl2 = (int)(signed char)gPlayer2MapLevel;
    int split = gSplitScreenEnabled != 0;
    if (lvl1 < 1 || lvl1 > 26) lvl1 = 1;
    ws_fill_plane(0xA000, &gPlayer1LevelMap[0][0], lvl1,
                  (uint16_t)gCamera1CommittedX, (uint16_t)gCamera1CommittedY,
                  gCameraTileAttributes);
    if (split && lvl2 >= 1 && lvl2 <= 26) {
        ws_fill_plane(0xC000, &gPlayer2LevelMap[0][0], lvl2,
                      (uint16_t)gCamera2CommittedX, (uint16_t)gCamera2CommittedY,
                      gCameraTileAttributes);
    }
}
