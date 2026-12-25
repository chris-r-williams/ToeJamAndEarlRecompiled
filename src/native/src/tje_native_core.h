#ifndef TJE_NATIVE_CORE_H
#define TJE_NATIVE_CORE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    void (*audio_sink)(const int16_t *samples, int frames, void *user);
    void *user;
} TjeNativeCallbacks;

/* revision_index: 0 = REV 00, 1 = REV 02 */
int tje_native_start(const uint8_t *rom, size_t rom_size, int revision_index,
                     const TjeNativeCallbacks *cb, char *err, size_t errlen);
void tje_native_stop(void);

/* Advance the game by exactly one video frame. Returns 0 on success. */
int tje_native_run_frame(uint16_t game_pad0, uint16_t game_pad1, int widescreen);

const uint16_t *tje_native_frame(int *width, int *height);
uint8_t *tje_native_ram(size_t *size);
int tje_native_window_fullscreen(void);
int tje_native_elevator_ride_active(void);
int tje_native_scene_widescreen(void);
void tje_native_set_display_widescreen(int enabled);
void tje_native_set_display_side_by_side(int enabled);
void tje_native_set_netplay_view(int solo_view, int view_player);
int tje_native_save_state(const char *path, const char *rom_sha1,
                          char *err, size_t errlen);
int tje_native_load_state(const char *path, const char *rom_sha1,
                          char *err, size_t errlen);
int tje_native_snapshot_save(int slot, uint32_t tag, char *err, size_t errlen);
int tje_native_snapshot_load(int slot, uint32_t tag, char *err, size_t errlen);

#endif
