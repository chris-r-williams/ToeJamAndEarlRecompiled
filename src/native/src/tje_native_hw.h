/* Native hardware interface injected into the transformed decompiled sources. */
#ifndef TJE_NATIVE_HW_H
#define TJE_NATIVE_HW_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* VDP control/data ports. */
void tje_hw_vdp_ctrl_word(unsigned short word);
void tje_hw_vdp_cmd(unsigned long cmd);
void tje_hw_vdp_data(unsigned short word);
unsigned short tje_hw_vdp_data_read(void);
void tje_hw_vdp_data_byte(unsigned char byte);

/* Z80 bus/reset and RAM window (the native audio driver replaces the Z80). */
void tje_hw_z80_reset(short value);
void tje_hw_z80_bus(short value);
char *tje_hw_z80_ram(void);

/* Controller ports. */
void tje_hw_ctrl_dir(int port, unsigned char value);
void tje_hw_ctrl_data_write(int port, char value);
char tje_hw_ctrl_data_read(int port);

/* Native upload helpers (raw bytes keep their 68000 big-endian word order). */
void TjeUploadRawWordsToVram(const void *bytes, int word_count);
void TjeDmaRawToVram(const void *bytes, unsigned int vram_addr, int word_count);
void TjeUploadWordsToVram(const unsigned short *words, int word_count);
void TjeDmaWordsToVram(const unsigned short *words, unsigned int vram_addr, int word_count);
void TjeDmaHardwareSpritesToVram(const void *sprites, unsigned int vram_addr, int word_count);
/* PC-port sprite extensions: queue runs targeting tile indices 1280..1919 go
 * to the native extended sprite-tile bank; raw map-icon uploads go to the
 * proper bank based on their tile index. */
void TjeDmaSpriteTilesToVram(const void *bytes, unsigned int vram_addr, int word_count);
void TjeUploadSpriteRawWordsToTile(const void *bytes, unsigned int tile, int word_count);
void TjeSetShadowSpriteY(int sprite_number, short y);
void TjeVdpClearExtensions(void);
/* Widescreen split-screen transition phase (1 wipe, 2 character move). */
void TjeSetSplitTransition(int phase);

/* True when the host is currently rendering the 424-pixel widescreen frame. */
int tje_hw_widescreen_active(void);
/* Side-by-side split-screen option and its virtual viewport geometry. */
int tje_hw_side_by_side_split(void);
int tje_hw_split_view_width(void);
int tje_hw_split_transition_center_x(int player);
void TjeSetSideSplitWipeInset(int inset);
/* Select widescreen for scenes (0 off, 1 Sega logo, 2 intro, 3 title, 4 ship screens). */
void tje_hw_set_scene_widescreen(int mode);
int tje_hw_scene_widescreen_enabled(void);

/* Netplay single-view mode (splitscreen toggle off): each peer renders one
 * full-screen viewport for its own player, with a shared-style two-player HUD.
 * Falls back to the normal two-player screen during blocking/global states. */
int tje_hw_netplay_solo_view(void);
int tje_hw_netplay_full_view(void);
int tje_hw_netplay_solo_hud(void);
void TjeNetplayModalPush(void);
void TjeNetplayModalPop(void);
void TjeNetplayHudTick(void);

/* Cooperative frame boundary (calls VBlank/HBlank/audio/render and yields to host). */
void tje_native_wait_frame(void);

/* Native equivalents for the remaining 68000 assembly routines. */
long tje_math_abs(long v);
long tje_math_lmodt(long dividend, long divisor);
long tje_math_ldivt(long dividend, long divisor);
long tje_math_lmult(long a, long b);
long tje_math_ulmodt(unsigned long dividend, unsigned long divisor);
long tje_math_uldivt(unsigned long dividend, unsigned long divisor);

#ifdef __cplusplus
}
#endif

#endif
