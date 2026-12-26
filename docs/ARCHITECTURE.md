# Architecture

## Runtime flow

```
LauncherUI (SDL3 renderer, virtual 1280x720 canvas)
  -> user picks ROM (file browser)
  -> rom.c: SHA-1 + CRC-32 against REV 00 / REV 02 identifiers
  -> assets.c: extract 4,163 catalogued units from ROM into cache .pak + manifest
  -> Launch:
       tje_core.c (64-bit frontend IPC wrapper)
         spawns build/lib32/tje_core32 via bundled ld-linux.so.2
         LOAD request -> helper tje_native_start():
           map work RAM at 0xFF0000 and converted data at 0x00200000
           load ROM bytes; canonicalise REV 00 data to REV 02 layout if needed
           swap multi-byte fields to host endianness; relocate typed pointers
           start native game thread -> VDPInitialisation() -> FurtherInitialisation()
         each host frame:
           frontend latches pads and widescreen
           FRAME request -> helper native run_frame -> game tick (VBlank/render/audio)
           game logic runs until next WaitForNextVBlank boundary
           helper copies RGB565 frame, audio, work RAM and core status into shared memory
           frontend reads the shared frame/audio/RAM after the pipe response
       netplay: UDP HELLO/ACK handshake -> input-only rollback session -> GAME
```

## Build targets and ABI

The Linux build produces two executables:

- `build/tje_recompiled`: native 64-bit x86-64 ELF. Contains the SDL3 frontend, UI, software
  renderer/compositor, audio output ring, input handling, config and netplay, compiled as normal
  64-bit C11 (`src/*.c`). Links `build/lib64/libSDL3.so.0` with `$ORIGIN/lib64` rpath.
- `build/lib32/tje_core32`: native 32-bit i386 helper. Contains the decompiled game code and the
  native hardware/runtime/VDP/audio layer + `ymfm`. Launched by the frontend through the bundled
  `build/lib32/ld-linux.so.2` with `--library-path build/lib32`.

Why the game core remains 32-bit:

- The decompiled C uses 4-byte pointers and `long`, matching MCC68K; ROM tables and work-RAM
  records (for example sprite pieces/frames, object state and earthling definitions) store
  4-byte pointers at fixed offsets.
- With `-fpack-struct=2`, structures such as `struct object_state` reproduce the original 128-byte
  record and two-byte member alignment.
- Decompiled game sources and native core/runtime/VDP/audio files are compiled i386 with
  `-fpack-struct=2 -fsigned-char -fno-strict-aliasing`; generated `native_meta.c` also uses
  `-fpack-struct=2`. The frontend is compiled separately with the normal 64-bit ABI.
- A fully 64-bit game core would require rewriting the decompiled pointer/long structures, ROM
  pointer tables and work-RAM layout; the port instead isolates that ABI in the helper process.

### Save states

The frontend exposes quick save/load on `F5`/`F9` and as rows in the pause overlay. A save writes
a single atomic `saves/quicksave.state` file via the 32-bit helper:

- The request reaches the game thread at its cooperative `tje_native_wait_frame()` checkpoint, so
  the stack contains the deterministic game call chain rather than a libc/pthread frame.
- The game thread calls `getcontext`, then snapshots work RAM, the converted ROM/data window,
  helper extension RAM (expanded sprite tables/tile-upload staging), `TjeVdp`, the native audio
  driver (PSG, PCM, and ymfm via `ymfm::save_restore`), the audio frame
  accumulator, the widescreen scene mode, the `ucontext_t`, and the used portion of its dedicated
  static game stack. The stack snapshot stops at the game-thread entry stack pointer
  (`tje_game_stack_limit`), so TLS/TCB data at the top of the thread stack is never overwritten.
- The file header records magic/version, pointer width, a core code/ABI fingerprint and the ROM
  SHA-1. Loading rejects mismatched ROMs/builds and corrupt sizes.
- On load the helper reads/validates the file, restores non-stack state, switches to a temporary
  stack, copies the saved stack bytes back (preserving the live TCB/TLS), and resumes the saved
  `ucontext_t` at the original checkpoint. The frontend clears its audio ring and refreshes its
  cached frame; the loaded game resumes on the next frame request.
- The 32-bit Windows build implements the same checkpoint with a small i686 context switch,
  a fixed-address static game stack (the PE has dynamic base disabled) and the same separate
  restore-stack trampoline, so disk save states and in-memory rollback snapshots work there too.
- Save/load is blocked during netplay because rolling one peer back to an arbitrary local state
  would desynchronise the netplay session. Netplay rollback uses a separate internal ring of
  in-memory snapshots (64 slots) captured/restored through helper IPC; those snapshots never
  touch disk or the network. The pause/settings overlay is also disabled during netplay; Esc
  only arms a top-left OSD notice and a second Esc ends netplay and returns to the launcher.
  F11 fullscreen toggling remains available.

### 64-bit frontend / 32-bit helper IPC

`src/tje_core_ipc.h` defines fixed-width `#pragma pack(4)` request/response and shared-memory
structs so the 32-bit and 64-bit ABIs agree:

- The frontend creates a `memfd` of `sizeof(TjeCoreShm)`, maps it shared, forks/execs the helper
  (passing the shm fd and two pipe fds), then uses synchronous request/response pipes.
- Commands: `LOAD` (ROM path + revision), `UNLOAD`, `FRAME` (game pad masks, widescreen flags,
  side-by-side display flag, netplay solo-view flag and local view player) and `SHUTDOWN`.
- Shared memory carries the helper's RGB565 frame (up to 424×224), up to 4096 stereo audio frames,
  the 64 KiB work-RAM snapshot, a magic/version check, and status (frame size/valid, ram size,
  window-fullscreen, elevator-ride, scene-widescreen).
- Each `FRAME` request runs one native game frame in the helper, copies the results to shared
  memory, and replies; the frontend then feeds the audio into its SDL stream and exposes the frame
  and RAM through the existing `TjeCore` API.

`tools/prepare_native_game.py` reads the untouched vendored decompiled C under `src/native/game/`
and writes transformed sources to `build/native/game/`. The transform:

1. Replaces absolute-address VDP/Z80/controller register macros with calls into the native
   hardware layer (`tje_hw_vdp_ctrl_word`, `tje_hw_vdp_cmd`, `tje_hw_vdp_data`, etc.).
2. Converts original 68000 interrupt busy-waits into cooperative `tje_native_wait_frame()` calls
   so gameplay, ring transitions, inventory/map/menu loops, and cutscenes advance correctly
   without preemptive interrupts.
3. Routes raw tile-byte uploads and hardware-sprite DMA tables through byte-order-aware helpers.
4. Applies small portability fixes for paths where the 68000 happened to read harmless memory
   instead of avoiding a NULL pointer (for example, unpositioned intro sprite parts).
5. Injects the side-by-side split-screen hooks: vertical wipe steps in `split_screen_wipe.c`,
   side-specific character-move targets in `split_views.c`, full-height vertical visibility
   adjustments in `entity_visibility.c`, `item_updates.c` and `telephone.c`, and inventory
   world-sprite/camera preservation in `inventory.c`/`entity_sprite_rendering.c` so window
   overlays can be composited while both split views remain live.
6. Injects the netplay solo-view hooks: forced split-screen camera state when the netplay
   split-screen toggle is off, forced camera recentering on view-mode refresh events,
   full-height visibility for both viewports, both player entities in both viewport chains,
   shared-style two-player HUD layout/positioning and VBlank HUD-layout refresh, modal depth
   hooks for map/ship/randomizer fallback states, and a dual-viewport pause box whose secondary
   copy is centered against the primary camera so both peers see it in their solo view.

The unmodified decompiled C and headers are kept in the tree for reference and provenance; no ROM
assets are present.

## Native hardware layer

### Memory map

- `0xFF0000..0xFFFFFF`: 64 KiB work RAM mapped at the original 68000 addresses. Generated linker
  symbols (`src/native/generated/native_symbols.S`) assign every work-RAM symbol to its original
  address, so scalar aliases (record/array views and low-byte/low-word aliases) line up naturally.
  Low-byte/low-word aliases are adjusted to offset 0 on the little-endian host.
- `0x30000000..0x3003FFFF`: 256 KiB native helper extension RAM for expanded fixed-size sprite
  arrays (128 hardware sprite records, 102 viewport flags, 160 tile-group flags, 128 KiB tile
  upload staging and queue). The original work-RAM slots remain untouched; save states and
  rollback snapshots include the extension block.
- `0x00200000 + cartridge_offset`: converted ROM data (mapped 1 MiB at `0x00200000`). This address
  range is below the 24-bit DMA/68K source reach and keeps host data pointers valid for the ported
  upload helpers.
- Hardware registers with side effects are not mapped as raw memory; the source transform calls
  explicit handlers.

### ROM data conversion and relocation

`tools/gen_native_meta.py` reads metadata from an external
`mooki000/toejam-earl-decomp` checkout (`DECOMP_DIR=...`) and emits the checked-in
`src/native/generated/native_meta.c/.h` plus `native_symbols.S`:

- Typed data units (`values`, `palette`, `pointer_table`, `records`, `metasprite`,
  `sprite_header`, `music`, `pcm`, `tiles`, text, animations) are processed at startup:
  - 16/32-bit numeric fields are byte-swapped from ROM big-endian to host little-endian;
  - pointer fields (`pointer_table`, record pointer fields, metasprite/sprite-piece `tile_data`
    pointers) are resolved to host data pointers (`0x00200000 + offset`) or host code pointers
    (25 earthling callbacks and `MusicProcessTemplateRestartHook`);
  - byte-oriented tile/compression/text/PCM streams remain byte streams;
  - music VM callback absolute addresses are relocated to host function pointers.
- REV 00 data is copied from REV 00 unit addresses into the corresponding REV 02 unit offsets,
  then converted in the REV 02 layout. A generated unit-name map handles the address shifts.
  Code pointers are resolved using the REV 00 symbol address table; all other data content is
  identical. The engine therefore runs REV 02 logic with REV 00 assets.

### Non-C game routines reimplemented in C

`src/native/src/tje_native_asm.c` ports all used 68000 assembly game routines:

- controller reads (`GetCtrl1Input`, `GetCtrl2Input`) return the current frame's native pad mask;
- VDP helpers (`ClearVideoRAM`, `ClearVerticalScrollRam`, `ClearColourRAM`,
  `CopyLongwordRunToVramTile`, `FillVdpDataWords`, `FillVdpDataBytes`, `MoveDataToVRAM`,
  `UploadVramWordRectangle`, `CopyPaletteToCRAMSlot`);
- DMA helper (`DmaCopyWordsToVram`) plus struct-aware hardware-sprite serializer;
- sprite decompressors (`SpriteUnpackRLE`, `SpriteUnpackInterleavedRLE`, `SpriteUnpackRaw`),
  including the original zero-run bias;
- five collision queries with their 16-bit arithmetic/comparison rules;
- interrupt wrappers, reset entry, runtime math helpers (`abs`, `ldivt`, `lmodt`, `lmult`,
  `uldivt`, `ulmodt`).

## Video / VDP

`src/native/src/tje_native_vdp.c` implements the subset of Genesis VDP Mode 5 state used by the
game, but presents it with modern full-frame compositing rather than scanline interrupt tricks:

- Control-port register/command state machine (VRAM/CRAM/VSRAM addresses, auto-increment,
  register writes, word/byte data ports, data reads).
- Background scanline builder for planes A and B (64×32/other playfield sizes, horizontal and
  vertical scroll tables, H40 320×224 and widescreen 424×224, CRAM 9-bit colors, priority and
  shadow/highlight merge tables).
- Sprite attribute table chain traversal with sprite sizes, flips, palettes and priority. The
  PC port expands the game sprite pools to 128 hardware records (102 viewport slots), removes the
  Genesis per-line 20-sprite / 320-pixel limits, expands the sprite-tile pool to 160 eight-tile
  groups, and removes the per-frame 112-tile upload budget. Tile groups 80..159 and expanded SAT
  records are backed by native state (a 128-record SAT shadow and an extended sprite-tile bank)
  so they do not overwrite VRAM name tables, fonts, or HUD tiles. In gameplay, sprites are
  rendered in two logical groups:
  - playfield/entity sprites are composited over the background;
  - fixed HUD sprite slots (11..22) are composited after the HUD panel.
- **Render order (gameplay)**: whole background → all playfield sprites → 320×32 HUD panel
  overlay → HUD sprites. The HUD panel is four tile rows (lines 184..215 in the standard
  gameplay layout). The game's fifth/filler HUD row (tile `0x580`, opaque black) is not drawn,
  so the 8-pixel strip beneath the status bar shows the playfield instead of a black band.
  The same filler-row suppression applies to lower-half inventory/mail-order windows (`reg18`
  bit 7, lines 216..223), preventing a black strip under the HUD while buying mailbox presents.
  Entity sprites are not cut off at the HBlank line.
- **No mid-frame HBlank chain cut in single-screen gameplay**. The original HBlank handler
  terminated the primary sprite chain at line 182 to hide sprites under the HUD; the native
  renderer ignores that scanline-side-effect and relies on explicit HUD-over-sprite layering.
  The original top/bottom split-screen path still invokes the viewport switch at the split line
  to render its two viewports; side-by-side and netplay solo view render their views themselves.
- **Netplay split-screen toggle**: `netplay_split_screen` (config, launcher **NETPLAY SPLIT-SCREEN**
  row, `--netplay-split 0|1`, IPC request and netplay handshake bit 2) defaults to **off**. With it
  off, each peer renders one full-screen viewport centered on its own player using split-screen
  camera data with a -56px vertical framing shift and full-height visibility, while the game draws
  the combined shared-screen two-player HUD across the bottom. Both peers keep identical gameplay
  camera/simulation state; only the local view player selects plane A/primary sprites (host) or
  plane C/secondary sprites (joiner). Modal/global states (inventory windows, map/ship screens,
  randomizer, life-request prompt, cutscenes/final level, survivor mode and transitions) fall
  back to the ordinary two-player screen, with a VBlank HUD-layout tracker redrawing the
  shared/split HUD when the mode changes. Elevator rides render the shared full-screen ride
  scene without the top/bottom divider, and pausing stays in the solo viewport with a pause box
  allocated into both viewport sprite chains (shared tile run) and centered for each peer.
  Forced view-mode refreshes recenter both split cameras so arriving on a new level through the
  elevator snaps to the destination instead of panning from the old camera position.
- **Side-by-side split-screen option**: `side_by_side_split` (config, launcher and pause-overlay
  toggles, `--side-by-side 0|1`, IPC/native display request, netplay handshake) defaults to off
  so the original top/bottom layout remains the default. When enabled, gameplay renders each
  player's camera into a full-height half-width viewport: 160×224 per half at 4:3 or 212×224 in
  widescreen (the original 160px-wide virtual view centered on x=160; the two HUD layouts and
  player/HUD sprite chains are filtered and repositioned into their halves, with playfield
  sprites shifted ±56px vertically for the full-height view). The renderer fills both full-height
  camera planes (the top/bottom viewport-selection logic is left intact for game logic), draws an
  8px vertical divider centered on the screen from the original divider tile `0x5a9` palette-0
  CRAM colors with alternating segment flips, and switches the split entering wipe to inward
  left/right masking in 8px steps (`TjeSetSideSplitWipeInset`). The game-side hooks injected by
  `tools/prepare_native_game.py` adapt `split_screen_wipe.c` steps to the vertical view width,
  `split_views.c` target positions, and entity/item/telephone vertical culling to the full-height
  shifted views. In side-by-side split-screen, inventory/mail-order/identify windows do not
  switch layouts: the game keeps both players' world cameras/sprites alive and draws a narrow
  27×15-tile window panel (one present column, three visible rows, 16-slot scroll range, BUCKS
  and POINTS stacked in the left box, rank/health/lives in the right box). The renderer maps
  that panel into each player's own half-width viewport — P1 at top-left, P2 at bottom-right;
  27 columns = 216px in widescreen (the 8px divider is drawn on top over the inner border
  column) and horizontally scaled into the 160px half in 4:3 — so neither window overlaps the
  other player's viewport. The opening player's inventory/HUD sprites are drawn with the panel
  and filtered out of the side world views. Side-by-side still falls back to the original
  top/bottom renderer for full-screen map, ship screens, elevator rides, non-gameplay scenes,
  cutscenes and the final level (scene mode 8).
- Top-screen inventory/present windows cover 320 pixels across the centered view; in widescreen
  the same 320-pixel panel is centered while terrain continues across both margins, and the
  split viewport switch at line 112 keeps menu sprites above and gameplay sprites below. In
  side-by-side mode the narrow 27-column panel replaces that 40-column layout and is composited
  into the player's own half as described above.
- Full-screen game windows (main menu, map) use the window plane as the panel layer before
  sprites, preserving menu cursor and map rendering.
- Widescreen terrain fill restates the decompiled `GetLevelMetatileTile`,
  `GetOverlayMetatileTile`, metatile map decode, level wrap rules and 64-column/32-row camera
  fill for the 52-pixel margins. During the elevator ride the engine instead extends the
  repeating 8-column ride-backdrop tile pattern over all 64 plane columns, so the margins show
  the same vertically scrolling background without stretching.
- Frame output is 424×224 during gameplay, the present/inventory overlay, the elevator ride,
  the Sega logo, title screen, Who/What/Jam Out menus, all Jam Out dance layouts, intro
  cutscenes and the two rocketship screens (level-status summary and piece-found display), and
  320×224 otherwise. Widescreen gating in `src/main.c` allows gameplay (`gVBlankFunc == 0`,
  level 1..26, window not full-screen map), the elevator ride (`gVBlankFunc ==
  ElevatorRideVBlank`), and scenes marked through `tje_hw_set_scene_widescreen()` (mode 1 Sega
  logo, 2 intro, 3 title, 4 ship screens, 5 menus, 6 Jam Out, 7 ending cutscenes, 8 final
  level). Scene widescreen skips the level-map terrain fill because those scenes own full-width
  planes (mode 8 keeps the scrolling terrain fill but uses the tile-aligned 424px view): Sega/intro/menu starfields
  use the 64-column plane B, transition backgrounds already repeat across 64 columns, intro
  border clearing also clears margin columns for the starfield, the intro crash background
  repeats its packed tile blocks into the right margin, and the title screen's 64-column
  plane-A transition pattern extends behind its centered logo. The full-screen map remains 4:3.
- Menu and Jam Out widescreen: `GeneralMenuHandler` sets scene mode 5 for the Who, What, Jam
  Out and controller menus. They use the same tile-aligned 48px-left / 56px-right 424px view as
  the intro/ship scenes and expose the full-screen window plane across the whole width. The
  original 40-column border still consumes its PRNG draws; the added right-side border columns
  (including the edges at columns 58 and 46) are deterministic, and the old interior vertical
  edges at columns 0/39 are cleared so only the outer frame remains. Menu text, headers and the
  pointing-hand cursor stay at their original 320px coordinates. Jam Out sets scene mode 6 when
  the song-selection wait ends and clears it on exit, keeping the original centered `-52`
  view. Its 64-column transition backdrop fills the margins behind the lead pair, and the
  four-pair layout extends its 20x14 packed blocks into the right margin plus a partial block at
  plane columns 57..63 so the wrapped left margin is a seamless continuation of the 20-column
  block grid. All added Jam Out drawing is PRNG-neutral.
- Completed ship and ending widescreen: `PlayShipCompletionSequence` uses scene mode 4
  (full-width window plane), extends its checkerboard transition background to 64 columns, and
  frames the 424px view with the outer border while preserving the original 40-column PRNG
  draws. `PlayEndingSequence` sets scene mode 7 so the ending island/metatile background,
  starfield rocketship scenes, outer randomized border and scrolling credits keep their
  full-width planes instead of being overwritten by the gameplay terrain fill; the scene mode
  clears when the ending returns and the final level sets mode 8.
- Funkotron (level 26) widescreen: the level is a fixed 53-column tile-aligned view (scene mode
  8) with the Funkotron terrain filling behind the HUD-less playfield. `DrawNestedWindowFrame`
  draws the double checkered plane-B border wrapped around the outer 424px perimeter
  (visible plane columns 58..63 and 0..46) instead of the original 40-column center frame.
  Funkotron scene placement objects and generic entity/item visibility use a 56px horizontal
  margin (covering the tile-aligned 48px-left/56px-right view), so flowers, characters and
  sprites are allocated before entering the widescreen edges instead of popping in.
- Intro and ship-screen border/framing: while a widescreen intro or ship-screen scene is active,
  rendering shifts the 320-pixel view to a tile-aligned 48px-left / 56px-right margin (still
  424px output). The purple border frames the full outer perimeter (plane columns 58 and 46 for
  the left and right edges, rows 0/27 for top/bottom); the 4:3 intro and ship screens keep their
  original 40-column random border. Widescreen border helpers consume the same `GetRandomNumber`
  calls as the original 40-column border and use deterministic tiles for the added cells, so
  display settings never perturb game PRNG state or netplay determinism.
- Rocketship screen widescreen: both `ShowShipPieces` variants each use the full-screen window
  plane drawn by `InitializeShipScreenTilemapAndPalettes`. With widescreen enabled the
  8-column background pattern repeats eight times to fill all 64 window columns, the outer
  border frames columns 58..63 and 0..46, and the renderer samples the window plane across the
  full 424-pixel width for scene mode 4. The scene flag is cleared when returning to gameplay;
  the post-acknowledgement ship-completion transition keeps its original 4:3 presentation.
- Sega logo widescreen path: the ship starts at x=384 (off the right edge of the 424px frame)
  and runs to x=-84 (past the left edge) instead of the 4:3 280..-50 path; the upward jump over
  the logo keeps its original relative position, so the ship travels further before jumping.
- Top/bottom split-screen widescreen transition: `EnterSplitScreen` signals the native renderer
  through `TjeSetSplitTransition` for the wipe and character-move phases. During the wipe the
  widescreen terrain refill is suspended so the original full-width plane-A black rows close
  from top and bottom across all 424 pixels; during the character-move phase the renderer forces
  the background black across the full width while sprites move. The fixed player-chain divider
  sprites restore the thin purple/orange band between the two views (including during the
  full-black character-move phase); in widescreen that 320px periodic band is repeated across
  both margins so it spans the full 424px width. The original 4:3 path is unchanged. With
  `side_by_side_split` enabled, the same `EnterSplitScreen` calls drive the side-by-side renderer:
  the wipe masks the full-height image inward from both outer edges in 8px vertical steps and the
  character-move phase uses a black background, side-specific target positions and the vertical
  divider.
- Widescreen-aware culling: while widescreen is active, entity/sprite visibility, level-item
  (present) allocation and telephone creation extend their horizontal visibility bounds by the
  52-pixel extra margin on each side (`tje_hw_widescreen_active()`), so sprites remain allocated
  and render until they actually leave the 424-pixel frame. In 4:3 mode the original bounds are
  retained. In side-by-side split-screen the same visibility paths shift their vertical bounds
  to the full-height viewport (camera Y minus 56, with the full 224-line view height) instead of
  the original 112-line half view.

## Frame timing / cooperative VBlank

The game was written around 68000 interrupts. The native port keeps the original game flow in a
dedicated game thread, with the host frontend controlling when a frame is granted:

- The game calls `tje_native_wait_frame()` at every original busy-wait/VBlank boundary.
- The host `tje_core_run_frame()` sets the pads/widescreen state, grants one frame permit, and
  waits for completion.
- The game thread consumes the permit, latches the inputs for that frame, calls the game's
  `HandleVBlank()`, renders the VDP frame, generates the audio samples for that tick, and signals
  completion. It then runs game logic until the next wait boundary.
- There is no wall-clock-dependent game logic. The `GetRandomNumber()` call in the original
  main-loop VBlank spin is fixed to one draw per frame, and the uninitialized frame-count local in
  `FurtherInitialisation` is initialized to its observed value of zero, making offline and
  netplay runs deterministic.
- Input-release loops that run while display blanking is disabled (for example Jam Out's initial
  `while (GetCtrl1Input() | GetCtrl2Input()) WaitForNextVBlank(1);` after the song menu returns)
  yield through `tje_native_wait_frame()` explicitly. `WaitForNextVBlank()` is a no-op when the
  display-enable bit is off, and the host controller snapshot only changes between frames, so
  otherwise a held button would spin forever.

`RestartFromResetEntry` triggers a `longjmp` back to the game-thread reset point, which clears work
RAM, reinitializes VDP/audio, and re-enters `VDPInitialisation()`.

## Audio architecture

The original game drives YM2612 FM channels from 68000 code with a six-channel sequencer and
requests PSG/PCM jobs from a Z80 sound driver. The native port replaces the Z80 execution and
sound hardware with native code:

- `src/native/src/tje_native_sound.c` is a native C port of the 68000 music/SFX sequencer:
  channel ownership/priority, VM opcode interpreter (notes, key release, frequency, patch
  selection, loops, callbacks, branches, Jam Out percussion opcodes), song-template loading,
  channel-template effects, PCM/PSG request scheduling and speech/track timers. Its YM2612
  register writes go to the native audio driver.
- `third_party/ymfm` (BSD-3-Clause, Aaron Giles) provides the YM2612 FM/DAC chip core.
  `src/native/src/tje_native_ymfm.cpp` is a small C adapter that accepts the two-port register
  stream, routes channel-6 DAC playback, and resamples the chip's 53.267 kHz output to the
  48 kHz stereo mixer.
- `src/native/src/tje_native_audio.c` implements the rest of the native driver:
  - a 3-tone + noise SN76489-compatible PSG model with the Genesis integrated-clone 15-bit
    noise LFSR and 2 dB/step attenuation table;
  - sequencer percussion PCM (opcodes 9..12) can preempt an already-playing PCM hit; the
    PSG-active status used by those requests tracks only the PSG effect state, not PCM playback;
  - a native transcription of every PSG effect routine and the wait-loop timing from
    `src/native/game/src/z80/sound_driver.s` (27 effect IDs, persistent background-noise
    restore behavior, silence/mute rules). This is not a Z80 interpreter: each effect is built
    as a compact timed register-write program;
  - unsigned 8-bit PCM playback streamed through the YM2612 channel-6 DAC at the Z80 driver
    loop rate (~8.688 kHz, derived from its 412-cycle loop at 3.579545 MHz);
  - mixing into 48 kHz stereo `int16` output with clamping, written into the frontend's SDL3
    audio ring.

No Z80 interpreter, sound-driver ROM, or game-logic emulator is executed.

## Frontend modules

- `src/main.c`: SDL window/renderer (including the embedded medium `T&E` window icon from `src/tje_icon_data.h`, generated by
  `tools/make_icons.py` (small `TE`, medium `T&E`, large `TJ&E` artwork per size)), `LAUNCHER -> LOBBY -> GAME`
  state machine, CLI, input scripts, widescreen gating, netplay ratio / layout / split-screen
  toggle adoption, disabled netplay overlay / double-Esc leave, test hooks.
- `src/ui.c`, `src/launcher.c`, `src/overlay.c`, `src/controls.c`: procedural UI, ROM browser,
  launcher options, in-game pause/settings overlay, and the shared controls viewer/rebinder
  modal opened from either the launcher or the overlay. The controls screen shows 24 bindings
  (Player 1 keyboard, Player 2 keyboard, shared gamepad), captures raw key/gamepad presses for
  rebinding (Esc/Back cancels), swaps conflicting bindings, and can reset defaults.
- `src/input.c`: SDL3 gamepads + keyboard → retro button masks / UI events. Keyboard scancodes
  and gamepad buttons come from `TjeConfig` per action (`TJE_CTRL_*`); left-stick movement and
  UI navigation (arrows/D-pad, Enter/South, Esc/Back) are fixed, and default gamepad A/C
  (West/East) keep their North/LB and RB aliases until those buttons are bound elsewhere. Raw
  key/button presses are also forwarded in `TjeUiEvents` for the rebinding screen.
- `src/render.c`: RGB565 source frames → RGBA scaled/effected output (nearest/bilinear/sharp,
  Scale2x/Scale3x, Eagle2x, CRT, LCD, SDL pixel-art). The final composite is built directly
  into a full-window software framebuffer and presented 1:1 (row-expanded nearest scaling and
  a separable intermediate-resolution bilinear path), avoiding SDL's slow per-pixel scaled
  texture path in fullscreen software rendering. Fullscreen effect surfaces use integer 2x/4x/8x
  steps at 1080p/1440p/4K.
- `src/netplay.c`: UDP handshake (negotiating the host's widescreen, side-by-side split layout
  and netplay split-screen toggle), rollback input history/prediction, redundant input bundles,
  rollback detection and timeout reporting.
- `src/tje_core.c`: 64-bit IPC core wrapper: spawns/shuts down `tje_core32`, sends load/frame/
  unload/snapshot/state requests, reads shared frames/audio/RAM/status, keeps the SDL audio ring,
  converts retro pad masks and answers core queries.
- `src/tje_core_service.c`, `src/tje_core_ipc.h`: 32-bit helper main loop and the shared-memory /
  pipe protocol layout used by both processes, including file save/load state and rollback
  snapshot commands. Replay frame requests suppress audio forwarding to the frontend ring.
- `src/native/src/tje_native_state.c`: save-state file serialization/validation (work RAM, data
  window, VDP, audio, stack/context), the in-memory rollback snapshot ring, and the ROM/core code
  fingerprint; the runtime owns the cooperative game-thread snapshot/restore checkpoint.
- `src/rom.c`, `src/assets.c`, `src/sha1.c`, `src/config.c`: ROM validation/cache, SHA-1/CRC,
  persistent config (including `kb_p1_*`, `kb_p2_*` scancode bindings and `pad_*` gamepad button
  bindings, saved/loaded alongside the display/audio/netplay options).

## Netplay protocol

Packet header (12 bytes): magic `TJEN`, version 2, type, flags, big-endian session id.

- `HELLO` / `HELLO_ACK` (52 bytes): 40-byte ROM SHA-1 hex string; mismatch -> `REJECT`.
  `HELLO_ACK` sets header byte 6 bit 0 to the host's widescreen ratio, bit 1 to the host's
  side-by-side split-screen setting and bit 2 to the host's netplay split-screen toggle; the
  joiner applies all three to its local config in `begin_play_state` before the session's first
  frame (saving the adopted settings), so display layout never diverges during split-screen
  transitions.
- `INPUT` (152 bytes): base frame, count (1..64), 64 16-bit local controller masks for frames
  `base..base+count-1`, and a ping timestamp at offset 148. Every new local frame records its
  input and sends the last 64 frames, so dropped packets recover from redundancy.
- `PONG` (16 bytes): echoed ping timestamp (RTT EMA).
- `BYE` (12 bytes): graceful close.

There is no work-RAM hash, state hash, snapshot, or RAM transfer. Both peers execute the same
deterministic native game code for the same frame and inputs. For each new frame the frontend
records its local input, sends the bundle, and executes the frame immediately using confirmed
remote input when available or a prediction equal to the latest confirmed remote input
(neutral before any input arrives). If a later bundle supplies a different real input for an
already-executed frame, rollback replays from the earliest mispredicted frame:

- Frames `0..current` are checkpointed in a 64-slot helper-side snapshot ring (snapshot `F`
  captures the state immediately after frame `F-1`, before executing frame `F`). Each snapshot
  includes the same complete state as a manual save state, with the game thread parked at its
  cooperative `wait_frame` checkpoint. Snapshot storage is preallocated per slot in the helper;
  nothing is written to disk or sent over the network.
- On mismatch the earlier snapshot is restored through helper IPC, the affected executed frames
  are re-run in replay mode (same game/VDP/audio state updates, but audio samples are not
  forwarded to the frontend), and the new snapshots for those frames are refreshed.
- The new current frame then runs normally and its post-frame snapshot is stored. If rollback
  needs a frame older than the 64-slot ring (or snapshot storage fails), the session aborts with
  an error. Host supplies Player 1's inputs and join supplies Player 2's. Eight seconds without
  peer traffic marks the session lost.
- The test-mode netplay runner lets peers run unpaced (bounded drift) so prediction and rollback
  are exercised, then polls until the last 64 frames' remote inputs are confirmed and replays any
  remaining mismatch so both peers' final rendered frames are byte-identical. Test logs report
  `rollbacks=` and `predicted=` counters.

Keeping a deterministic 2D game in sync is an input-protocol and simulation-discipline problem,
not a state-transfer problem: send frame-indexed inputs with redundancy, never RAM dumps or
hashes; keep simulation fixed-timestep and free of wall-clock, host-float, unordered or
visual-only PRNG side effects; and predict remote inputs with rollback from an in-memory ring of
complete machine snapshots. Any checksum is optional diagnostics only, not the sync mechanism.
