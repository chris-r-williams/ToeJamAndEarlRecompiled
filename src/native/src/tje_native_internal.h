/* Internal interfaces shared by the native TJE runtime pieces. */
#ifndef TJE_NATIVE_INTERNAL_H
#define TJE_NATIVE_INTERNAL_H

#include <stdint.h>
#include <stddef.h>

#define TJE_SCREEN_W 320
#define TJE_SCREEN_H 224
#define TJE_WIDE_EXTRA 52
#define TJE_WIDE_W (TJE_SCREEN_W + 2 * TJE_WIDE_EXTRA)
#define TJE_FB_MAX_W TJE_WIDE_W

/* PC-port sprite extensions.  The first 80 tile groups still use the
 * original VRAM pool; groups 80..159 live in ext_sprite_tiles and are
 * addressed by tile indices 1280..1919 (translated by the sprite renderer). */
#define TJE_SAT_RECORDS 128
#define TJE_SPRITE_VRAM_GROUPS 80
#define TJE_SPRITE_EXT_GROUPS 80
#define TJE_SPRITE_EXT_TILE_BASE (640 + TJE_SPRITE_VRAM_GROUPS * 8)
#define TJE_SPRITE_EXT_TILE_COUNT (TJE_SPRITE_EXT_GROUPS * 8)
/* Extended group containing the static split-screen divider tile (0x5a9). */
#define TJE_SPRITE_RESERVED_TILE_BASE (640 + 101 * 8)
#define TJE_SPRITE_RESERVED_TILE_COUNT 8

/* Native extension RAM mapped by the 32-bit helper for relocated/expanded
 * fixed-size game arrays (hardware sprites, tile flags, upload staging). */
#ifdef _WIN32
/* Windows in-process build maps ROM data at 0x20000000 and work RAM at
 * 0x30000000, so the expanded-state extension region moves to 0x40000000. */
#define TJE_EXT_BASE 0x40000000u
#else
#define TJE_EXT_BASE 0x30000000u
#endif
#define TJE_EXT_SIZE 0x40000u

typedef struct TjeVdp {
    uint8_t vram[0x10000];
    uint8_t cram[0x80];
    uint8_t vsram[0x80];
    uint8_t regs[0x20];
    uint16_t addr;
    uint16_t addr_latch;
    uint8_t code;
    uint8_t pending;
    uint8_t read_latch;

    uint8_t z80_ram[0x2000];
    unsigned char ctrl_dir[2];
    char ctrl_latch[2];

    uint16_t frame[TJE_WIDE_W * TJE_SCREEN_H];
    int frame_w;
    int frame_h;
    int wide_active;
    /* Widescreen split-screen transition phase (0 none, 1 wipe, 2 move). */
    int split_transition;

    /* Native SAT mirror for expanded sprite records, plus the extended
     * sprite-tile bank (tile indices 1280..1919). */
    uint8_t sat_shadow[TJE_SAT_RECORDS * 8];
    uint8_t ext_sprite_tiles[TJE_SPRITE_EXT_TILE_COUNT * 32];
} TjeVdp;

extern TjeVdp tje_vdp;

void tje_vdp_init(void);
void tje_vdp_render_frame(int widescreen);
int tje_vdp_window_fullscreen(void);
void tje_vdp_ws_update_vram(void);

/* Runtime hooks */
int tje_native_frame_requested(void);
void tje_native_render_and_present(void);

/* Audio driver hooks */
void tje_audio_reset(void);
void tje_audio_frame_tick(int samples);
void tje_audio_ym_write(int port, uint8_t reg, uint8_t val);
void tje_audio_z80_command(uint8_t cmd);
void tje_audio_psg_effect(uint8_t id);
void tje_audio_pcm_start(const void *pcm_header, uint8_t command);
void tje_audio_set_psg_callback(void (*cb)(int));
int tje_audio_psg_active(void);
int tje_audio_psg_status(void);

/* State save/restore helpers. */
size_t tje_audio_state_size(void);
void tje_audio_save_state(void *dst);
int tje_audio_load_state(const void *src, size_t len);
size_t tje_ymfm_state_size(void);
int tje_ymfm_save_state(void *dst, size_t cap);
int tje_ymfm_load_state(const void *src, size_t len);
int tje_vdp_scene_widescreen_get(void);
void tje_vdp_scene_widescreen_set(int mode);

int tje_native_state_save(const char *path, const char *rom_sha1,
                          const void *uc_buf, size_t uc_size,
                          const void *stack_data, uint32_t stack_addr, uint32_t stack_size,
                          double audio_accum, int scene_wide,
                          char *err, size_t errlen);
int tje_native_state_load(const char *path, const char *rom_sha1,
                          void *uc_buf, size_t uc_size,
                          uint8_t **stack_data_out, uint32_t *stack_addr_out,
                          uint32_t *stack_size_out, double *audio_accum_out,
                          int *scene_wide_out,
                          uint32_t stack_base, uint32_t stack_top,
                          char *err, size_t errlen);

/* In-memory rollback snapshots (used by the netplay rollback ring). */
#define TJE_SNAPSHOT_SLOTS 64
int tje_snapshot_store(int slot, uint32_t tag,
                       const void *uc_buf, size_t uc_size,
                       const void *stack_data, uint32_t stack_addr, uint32_t stack_size,
                       double audio_accum, int scene_wide,
                       char *err, size_t errlen);
int tje_snapshot_restore(int slot, uint32_t tag,
                         void *uc_buf, size_t uc_size,
                         uint8_t **stack_data_out, uint32_t *stack_addr_out,
                         uint32_t *stack_size_out, double *audio_accum_out,
                         int *scene_wide_out,
                         uint32_t stack_base, uint32_t stack_top,
                         char *err, size_t errlen);
void tje_snapshot_clear(void);

#endif
