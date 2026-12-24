#ifndef TJE_RAM_SPRITES_H
#define TJE_RAM_SPRITES_H

#include "sprites.h"

/* Separate pools: the matching counts of hardware sprites and tile groups
 * do not imply that they share allocation state. */
/* PC port: hardware sprite slots and sprite tile groups are expanded past
 * the Mega Drive VDP limits.  Sprite handles still stay <= 127 so the
 * decompiled signed-char handle fields remain valid. */
#define HARDWARE_SPRITE_COUNT 128
#define VIEWPORT_SPRITE_SLOT_COUNT 102
#define SPRITE_TILE_GROUP_COUNT 160
#define VIEWPORT_SPRITE_FIRST 25
#define SPRITE_TILE_POOL_FIRST 640
#define SPRITE_TILES_PER_GROUP 8
/* The split-screen divider sprites use static font/background tile 0x5a9
 * (1449) in VRAM, which falls in extended group 101 (tiles 1448..1455).
 * Keep that group out of the dynamic sprite pool so the extended tile bank
 * does not shadow the divider band. */
#define SPRITE_TILE_RESERVED_GROUP 101

/* SetRAMIndexes starts the hardware chain at record zero. */
#define SPRITE_CHAIN_ROOT_SLOT 0
/* SelectSpriteChainStart selects record one for the player-only chain and eleven for the HUD. */
#define SPRITE_CHAIN_PLAYER_HEAD_SLOT 1
#define SPRITE_CHAIN_HUD_HEAD_SLOT 11
/* BuildViewportSpriteLinks starts each viewport list at its reserved sentinel record. */
#define SPRITE_CHAIN_PRIMARY_HEAD_SLOT 23
#define SPRITE_CHAIN_SECONDARY_HEAD_SLOT 24
/* BuildViewportSpriteLinks and TerminateSpriteChainAtHead link unused tails through record 127. */
#define SPRITE_CHAIN_TERMINATOR_SLOT 127
/* SetupPlayer terminates record 79's link with the VDP end-of-chain value. */
#define SPRITE_LINK_END 0

/* FunkatronUpdateSceneEntities switches between the descriptor's idle and interaction sequences. */
#define FUNKATRON_SPRITE_IDLE 0
#define FUNKATRON_SPRITE_INTERACTION 1

/* Dynamic entity handles map to the allocator's separate byte flags. */
#define DYNAMIC_ENTITY_FIRST_SLOT 6
#define DYNAMIC_ENTITY_GAMEPLAY_SLOTS 20
#define DYNAMIC_ENTITY_SLOT_COUNT 34

/* gViewportSpriteSlotFlags bits, as written by allocation and tested by release. */
#define SPRITE_SLOT_ALLOCATED 1
#define SPRITE_SLOT_LOCKED 2
#define SPRITE_SLOT_SECONDARY_VIEW 4

/* PC port: the per-frame tile upload budget was a VDP DMA bandwidth limit.
 * The native multiprocess buffer is large enough to upload every newly
 * visible sprite immediately, so the effective budget is removed. */
#define SPRITE_FRAME_TILE_BUDGET 0x7fffffff

struct object_state;

/* Expanded PC-port hardware sprite records (128; handles <=127 preserve the
 * decompiled signed-char handle fields). The following byte views retain
 * their canonical types: gHardwareSpriteRootLink is record zero's link byte,
 * gHudHardwareSpriteBytes begins at record eleven, and
 * gPrimaryViewportSentinelLink is record 23's link byte. */
extern struct hardware_sprite gHardwareSpriteTable[HARDWARE_SPRITE_COUNT];
extern unsigned char gHardwareSpriteRootLink;
extern char gHudHardwareSpriteBytes[];
extern unsigned char gPrimaryViewportSentinelLink;

/* PC port: enlarged upload staging buffer and queue (backed by the native
 * extension RAM region; see TJE_EXT_BASE). */
#define SPRITE_TILE_UPLOAD_BUFFER_SIZE 131072
#define SPRITE_TILE_UPLOAD_RUN_WORDS 1024
#ifndef TJE_LOCAL_GSPRITETILEUPLOADBUFFER
extern char gSpriteTileUploadBuffer[SPRITE_TILE_UPLOAD_BUFFER_SIZE];
#endif

/* Tile-cache state, sprite-load words and hardware-link bookkeeping. */
extern unsigned long gSpriteTileBufferOffset;
extern unsigned short gSpriteTileUploadRuns[SPRITE_TILE_UPLOAD_RUN_WORDS];
extern unsigned long gSpriteTileUploadQueueWordCount;
extern unsigned char gPrimaryViewportUploadedLink;
extern unsigned char gSecondaryViewportUploadedLink;

/* Entity draw-list heads; only pointer declarations need the record tag. */
extern struct object_state *gEntityDrawListHead;
extern struct object_state *gInventoryDrawListHead;

/* Allocation flags for the expanded sprite-slot pool, tile groups and
 * dynamic object slots. The dynamic allocator uses 20 slots normally and
 * 34 on level 26; the existing entity array capacities are retained. */
extern char gViewportSpriteSlotFlags[VIEWPORT_SPRITE_SLOT_COUNT];
extern char gSpriteTileGroupAllocated[SPRITE_TILE_GROUP_COUNT];
extern char gDynamicEntitySlotAllocated[DYNAMIC_ENTITY_SLOT_COUNT];

/* Funkatron placement-to-object handles and scene update phase. */
extern char gFunkatronPlacementEntities[277];
extern char gFunkatronUpdatePhase;

/* Enable copying of sprite pieces that share previously uploaded tile data. */
extern short gSharedTileSpriteCopiesEnabled;

#endif
