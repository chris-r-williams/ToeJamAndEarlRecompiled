/* TJE native source port - frontend wrapper around the native game core. */
#ifndef TJE_CORE_H
#define TJE_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <SDL3/SDL.h>

typedef struct TjeCore TjeCore;

typedef struct {
    int width;
    int height;
    const uint16_t *pixels; /* RGB565, contiguous */
    int pitch;              /* in uint16_t units */
    bool valid;
} TjeFrameInfo;

TjeCore *tje_core_create(const char *core_path, const char *system_dir,
                         const char *save_dir, char *err, size_t errlen);
void tje_core_destroy(TjeCore *core);

bool tje_core_load_rom(TjeCore *core, const char *rom_path,
                       uint32_t level_maps_addr, uint32_t overlay_maps_addr,
                       char *err, size_t errlen);
void tje_core_unload_rom(TjeCore *core);
bool tje_core_is_loaded(const TjeCore *core);

#define TJE_CORE_SNAPSHOT_SLOTS 64

void tje_core_run_frame(TjeCore *core);
/* Run a frame during rollback replay: state advances identically but audio
 * samples are not forwarded to the frontend ring. */
void tje_core_run_frame_replay(TjeCore *core);
const TjeFrameInfo *tje_core_frame(const TjeCore *core);
double tje_core_fps(const TjeCore *core);
int tje_core_sample_rate(const TjeCore *core);
uint64_t tje_core_frames_run(const TjeCore *core);
bool tje_core_save_state(TjeCore *core, const char *path, char *err, size_t errlen);
bool tje_core_load_state(TjeCore *core, const char *path, char *err, size_t errlen);
/* In-memory rollback snapshots kept in the 32-bit helper process. */
bool tje_core_snapshot_save(TjeCore *core, uint32_t slot, uint32_t tag,
                            char *err, size_t errlen);
bool tje_core_snapshot_load(TjeCore *core, uint32_t slot, uint32_t tag,
                            char *err, size_t errlen);
bool tje_core_window_fullscreen(const TjeCore *core);
bool tje_core_elevator_ride(const TjeCore *core);
bool tje_core_scene_widescreen(const TjeCore *core);
void tje_core_set_display_widescreen(TjeCore *core, bool enabled);
void tje_core_set_display_side_by_side(TjeCore *core, bool enabled);
void tje_core_set_display_netplay_view(TjeCore *core, bool solo_view, int view_player);

/* Input: frontend controller bitmask per Genesis port (0/1), converted to game bits. */
void tje_core_set_pad(TjeCore *core, int port, uint16_t joypad_mask);

/* Widescreen extension. */
void tje_core_set_widescreen(TjeCore *core, bool enabled);
bool tje_core_widescreen_requested(const TjeCore *core);

/* Work RAM access (REV 02 address map, offsets from 0xFF0000). */
const uint8_t *tje_core_ram(const TjeCore *core, size_t *size);
uint8_t tje_ram_read8(const uint8_t *ram, uint16_t addr);
uint16_t tje_ram_read16(const uint8_t *ram, uint16_t addr);
uint32_t tje_ram_read32(const uint8_t *ram, uint16_t addr);

/* Audio control. */
void tje_core_set_volume(TjeCore *core, float volume_0_1);
void tje_core_reset_audio(TjeCore *core);

/* Raw serialization helpers from the core (used for debug / save states). */
size_t tje_core_serialize_size(TjeCore *core);
bool tje_core_serialize(TjeCore *core, void *data, size_t size);
bool tje_core_unserialize(TjeCore *core, const void *data, size_t size);
void tje_core_reset(TjeCore *core);

#endif
