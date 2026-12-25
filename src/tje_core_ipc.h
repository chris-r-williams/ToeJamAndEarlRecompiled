/* Shared-memory/pipe protocol between the 64-bit frontend and the 32-bit
 * native game-core helper. Keep this layout identical in both ABIs. */
#ifndef TJE_CORE_IPC_H
#define TJE_CORE_IPC_H

#include <stdint.h>

#define TJE_CORE_SHM_MAGIC   0x544A4531u
#define TJE_CORE_SHM_VERSION 2u
#define TJE_IPC_MAX_FRAME_W  424
#define TJE_IPC_MAX_FRAME_H  224
#define TJE_IPC_MAX_AUDIO_FRAMES 4096
#define TJE_IPC_RAM_SIZE     0x10000u
#define TJE_IPC_ROM_PATH_MAX 1024
#define TJE_IPC_ERR_MAX      512
#define TJE_IPC_SNAPSHOT_SLOTS 64

enum {
    TJE_CORE_CMD_NONE = 0,
    TJE_CORE_CMD_LOAD,
    TJE_CORE_CMD_UNLOAD,
    TJE_CORE_CMD_FRAME,
    TJE_CORE_CMD_SAVE_STATE,
    TJE_CORE_CMD_LOAD_STATE,
    TJE_CORE_CMD_SNAPSHOT_SAVE,
    TJE_CORE_CMD_SNAPSHOT_LOAD,
    TJE_CORE_CMD_SHUTDOWN
};

#pragma pack(push, 4)
typedef struct TjeCoreRequest {
    uint32_t type;
    uint32_t pad0;              /* game pad mask, not retro mask */
    uint32_t pad1;
    int32_t widescreen;
    int32_t display_widescreen;
    int32_t display_side_by_side;
    int32_t display_netplay_solo;
    int32_t display_netplay_player;
    int32_t revision;           /* 0 = REV 00, 1 = REV 02 */
    int32_t snapshot_slot;      /* rollback snapshot ring slot */
    int32_t replay;             /* FRAME: run silently for rollback replay */
    uint32_t snapshot_tag;      /* rollback frame identifier */
    char rom_path[TJE_IPC_ROM_PATH_MAX];
    char state_path[TJE_IPC_ROM_PATH_MAX];
    char rom_sha1[64];
} TjeCoreRequest;

typedef struct TjeCoreResponse {
    int32_t ok;
    char err[TJE_IPC_ERR_MAX];
} TjeCoreResponse;

typedef struct TjeCoreShm {
    uint32_t magic;
    uint32_t version;
    int32_t loaded;
    int32_t frame_w;
    int32_t frame_h;
    int32_t frame_valid;
    int32_t audio_frames;
    int32_t ram_size;
    int32_t window_fullscreen;
    int32_t elevator_ride;
    int32_t scene_widescreen;
    uint16_t frame[TJE_IPC_MAX_FRAME_W * TJE_IPC_MAX_FRAME_H];
    int16_t audio[TJE_IPC_MAX_AUDIO_FRAMES * 2];
    uint8_t ram[TJE_IPC_RAM_SIZE];
} TjeCoreShm;
#pragma pack(pop)

#endif
