# ToeJam & Earl Recompiled — Native Source Port

A true native source port of *ToeJam & Earl* (Sega Genesis, 1991). 

![Title screen](assets/title.png)

![Splitscreen](assets/splitscreen.png)

![Side-by-side](assets/side-by-side.png)

![Credits](assets/credits.png)

## Features
- **In-game widescreen**: No stretching-to-fill to be found, here. True native widescreen with human-directed, screen-by-screen implementation, including updating animations that traverse the screen, adding tiles to backgrounds, fixing pop-in from the left and right edges, fixing the split-screen transition, updating borders to go around the entire screen, removing sprite limits to account for more on-screen sprites, and manual verification of the intro, gameplay, menus, and credits.
- **NEW Side-by-side split-screen**: Toggle **SIDE-BY-SIDE SPLIT-SCREEN** in the launcher or pause overlay (or use `--side-by-side 1`) to lay the two players' views out left/right instead of the original top/bottom layout. The default remains the original top/bottom split. In side-by-side split-screen, present/mail-order/identify inventory windows use a redesigned narrow 27×15-tile panel that stays inside the opening player's own half-width viewport (P1 at top-left, P2 at bottom-right): one present column with three visible rows and double the scroll range, BUCKS and POINTS stacked in the left box, and rank/health/lives in the right box. The 8px vertical divider stays on top between the two views. Full-screen map, ship-status, elevator-ride, cutscene and final-level scenes keep their normal shared/full-screen presentation.
- **2-player netplay WITHOUT split-screen**: When netplay splitscreen is turned off, each peer gets a full-screen, single-player-style view of their own character with the combined two-player HUD.
- **Modern full-frame compositing**: updated gameplay renders the whole playfield background, then all playfield sprites, then the status/HUD panel and HUD sprites on top. It no longer switches the sprite chain at a mid-frame HBlank scanline (which cut off elevators and other sprites in the lower part of the screen), and the strip beneath the status bar shows the playfield rather than a black fill. Split-screen still uses explicit two-viewport rendering.
- **True native game code.** 109 decompiled C translation units (598 functions) are compiled directly into the native game-core executable. The remaining M68k assembly routines (collision queries, RLE decoders, VDP/DMA/controller helpers, interrupts, runtime math, and the sound sequencer) are implemented in native C in `src/native/src/`.
- **No game emulator core.** Gameplay runs as native host code; only the YM2612 audio chip register stream is rendered by a small chip-synthesis core.
- **64-bit frontend, native 32-bit core helper.** `build/tje_recompiled` is a native x86-64 ELF executable (SDL3, UI, renderer, input, netplay). It spawns `build/lib32/tje_core32` through the bundled 32-bit loader for the decompiled game logic. The helper is native i386 because the decompiled ABI uses 4-byte pointers/longs; there is no 68000/Z80 emulation.
- **No game assets in this repository.** Sprites, tiles, palettes, maps, text, music, FM patches, PCM samples, and sound streams come from the selected ROM at runtime. The frontend still validates/identifies the ROM and extracts its catalogued asset cache under the SDL user data directory, while the native core reads the same ROM directly.
- **ROM validation**: SHA-1 + CRC-32 checks for REV 00 and REV 02.
- **Hybrid audio driver**: The ported game sequencer writes the original YM2612 register stream into the BSD-licensed `ymfm` YM2612 emulated core for FM music and channel-6 DAC PCM. Sequencer percussion PCM requests can preempt a running PCM hit, matching the Z80 driver's mailbox behavior (PSG-active state is tracked separately from PCM playback). The PS (SN76489-compatible) is a native model driven by a native transcription of the original Z80 sound driver's PSG effect routines and their wait-loop timing; PCM is streamed at the original driver's ~8.688 kHz rate. No Z80 interpreter or sound-driver ROM is executed.
- **Launcher UI** (SDL3): project launcher with ROM file browser, revision/status display, scaling filter selection, widescreen, side-by-side split-screen, integer scaling, VSync, fullscreen, volume, FPS counter, netplay host/join fields, netplay split-screen toggle, recent ROM path, controls viewer/remapper, and help screen.
- **Controllers**: SDL3 Game Controller API with hot-plug handling. Controller 1 = Player 1, Controller 2 = Player 2. Full keyboard fallback.
- **Remappable controls**: both the launcher and the in-game pause overlay open a controls screen for viewing and rebinding Player 1 keyboard, Player 2 keyboard, and the shared gamepad layout. Bindings apply live and persist in `config.ini`; conflicting assignments swap actions and a reset button restores the defaults.
- **Pixel-art scaling / display enhancements**:
  - Nearest / Integer (nearest is the default filter)
  - Bilinear
  - Sharp Bilinear
  - Scale2x (EPX) / Scale3x (EPX)
  - Eagle 2x
  - CRT Scanlines (scanline beam, RGB slot mask, horizontal bloom, vignette)
  - LCD Grid
  - SDL Pixel Art (SDL 3.4 pixel-art scale mode)
- **Input-only rollback netplay**: host/join over UDP with ROM SHA-1 handshake and only the data needed for deterministic execution: 64-frame redundant 16-bit per-player input bundles and ping/RTT timestamps. Remote inputs are predicted from the latest confirmed input; when a prediction is wrong, the core restores a pre-frame snapshot from a 64-slot in-memory snapshot ring, replays affected frames silently, and resumes the current frame. No work-RAM hash, state hash, snapshot, or RAM dump is exchanged over the network. Host controls Player 1; join controls Player 2. The **NETPLAY SPLIT-SCREEN** toggle defaults to **OFF**: each peer then renders a single full-screen viewport centered on its own player (like single-player framing) with the combined shared-screen two-player HUD showing both players, while the other peer gets their own matching view. Blocking/global moments (map, inventory/mail-order/identify windows, randomizer, ship status/completion, life-request prompt, cutscenes/final level and transitions) revert to the normal two-player screen; elevator rides show the shared full-screen ride scene without the split divider, and pausing keeps the single viewport with the centered pause box visible to both peers. Turning the toggle **ON** restores the conventional mirrored shared/split-screen display. The host's widescreen setting, side-by-side layout and netplay split-screen toggle are sent in the handshake and applied to the joiner before the session starts. The pause/settings overlay is disabled in netplay: Esc shows an on-screen notice, and pressing Esc a second time ends netplay and returns to the launcher. F11 still toggles fullscreen at any time. 8 seconds without peer traffic reports a lost connection. Widescreen extensions are visual-only and do not consume extra game PRNG draws, so display settings never diverge game state.
- **Save states**: `F5` quick-saves and `F9` quick-loads the current game state; the pause overlay also has **SAVE STATE** and **LOAD STATE** rows. The snapshot covers work RAM, the converted ROM/data window, VDP state (VRAM/CRAM/VSRAM/registers/frame), native PSG + PCM + YM2612/ymfm audio state, the game sequencer, and the cooperative game thread's stack/context. States are written to `saves/quicksave.state` under the SDL user data directory and are validated against the loaded ROM and core build. Save/load is disabled during netplay.
- **In-game pause overlay** (`Esc` / controller Back/Guide): resume, live scaling/volume/ widescreen/side-by-side split-screen/VSync/fullscreen changes, controls viewer/remapper, save/load state, screenshot (BMP), return to launcher, quit.
- **Audio**: stereo 48 kHz output through SDL3 audio streams, volume/mute control.

## ROM requirements

A plain, non-interleaved 1 MiB Genesis/Mega Drive ROM dump:

| Revision | SHA-1 | CRC-32 |
|---|---|---|
| REV 00 | `7f82d8b57fff88bdca5d8aff85b01e231dc1239a` | `d1b36786` |
| REV 02 | `85e8d0a4fac591b25b77c35680ac4175976f251b` | `7a588f4b` |

Both revisions use the REV 02 compiled game logic. For REV 00, the data units are relocated from their REV 00 cartridge addresses into the REV 02 data layout and all typed pointers/music callbacks are converted to native pointers at load time.

## Build

Requirements on Linux:

- 64-bit GCC (`gcc`) and the system 64-bit runtime
- 32-bit i386 GCC/G++ support (`gcc -m32`, `g++ -m32`, 32-bit `libgcc`) for the game-core helper
- `make`, `python3`
- `.sdk/x86_64/`: SDL3 3.4.22 headers and 64-bit `libSDL3` (copied into `build/lib64/`)
- `.sdk/i686/`: i686 glibc headers, linker startup objects and the 32-bit loader/runtime bundle (copied into `build/lib32/` for the helper)

`build/tje_recompiled` is a 64-bit x86-64 ELF executable. The frontend files in `src/*.c` use the normal 64-bit C11 ABI and SDL3. The decompiled game sources and native core/runtime/VDP/audio files are compiled separately as 32-bit i386 (`-fpack-struct=2 -fsigned-char -fno-strict-aliasing`) and linked into `build/lib32/tje_core32`, because the decompiled C uses 4-byte pointers and `long` and the original MCC68K two-byte structure alignment.

The two processes talk over a small fixed-layout shared-memory region plus pipe RPC (`src/tje_core_ipc.h`): the 64-bit frontend sends input/widescreen commands and receives each frame's RGB565 image, stereo audio, work RAM and core status. The helper is launched through the bundled `build/lib32/ld-linux.so.2`, so the game core does not depend on a system-wide 32-bit glibc. Only this ABI-bound game-core helper is 32-bit; the launcher, UI, renderer, audio output, input, netplay and SDL3 frontend are all 64-bit. A fully 64-bit game core would require rewriting the decompiled pointer/long structures, ROM pointer tables and work-RAM layout, which is outside the native frontend port.

```sh
make                 # builds 64-bit build/tje_recompiled + 32-bit build/lib32/tje_core32
make run             # build and launch
make clean           # remove build/
make gen-meta DECOMP_DIR=/path/to/toejam-earl-decomp  # regenerate metadata from an external decomp checkout
make windows         # cross-build Windows zip via tools/build_win32.sh
make appimage        # build build/ToeJamAndEarlRecompiled-x86_64.AppImage
make flatpak         # build build/ToeJamAndEarlRecompiled-x86_64.flatpak
make packages        # both Linux packages
```

`build/tje_recompiled` links against `build/lib64/libSDL3.so.0` via `$ORIGIN/lib64`; `make` copies the bundled 64-bit SDL3 runtime there, so no system SDL3 installation is required. SDL3 loads the system's 64-bit X11/Wayland/audio libraries at runtime; the built-in software renderer works without desktop GL/Vulkan drivers. When `DISPLAY` is available the frontend defaults to SDL's X11 driver (on Wayland desktops this runs through XWayland); an explicit `SDL_VIDEODRIVER=wayland` is respected if the system has the needed 64-bit libraries. `SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software` is used for headless tests.

The game C sources live in `src/native/game/`; `tools/prepare_native_game.py` copies them into `build/native/game/` with hardware register accesses rewritten to native calls (and the few portability/cooperative-wait adjustments required by the single-threaded frame model described in `docs/ARCHITECTURE.md`). Native metadata under `src/native/generated/` is generated from the upstream decompilation config, not from ROM assets. The decompilation workspace itself is not bundled; clone [mooki000/toejam-earl-decomp](https://github.com/mooki000/toejam-earl-decomp) separately and pass `DECOMP_DIR=...` when regenerating metadata.

### Linux packages (AppImage / Flatpak)

`tools/build_appimage.sh` (or `make appimage`) creates `build/ToeJamAndEarlRecompiled-x86_64.AppImage`. The AppImage bundles the 64-bit frontend and SDL3 plus the private 32-bit helper runtime, so no system SDL3 or 32-bit glibc is required; desktop entry, AppStream metadata, hicolor icons and third-party licenses are included. `appimagetool` is used from `APPIMAGETOOL`/`PATH` or downloaded into the ignored `.sdk/tools/` cache on first use (set `APPIMAGE_EXTRACT_AND_RUN=1` to run the resulting AppImage on systems without FUSE).

`tools/build_flatpak.sh` (or `make flatpak`) creates `build/ToeJamAndEarlRecompiled-x86_64.flatpak`, an x86-64 single-file Flatpak bundle whose metadata targets the Freedesktop runtime and SDK (`org.freedesktop.Platform` / `org.freedesktop.Sdk`, branch `26.08` by default; override with `FREEDESKTOP_VERSION=25.08`). The app ID is `io.github.chris_r_williams.ToeJamAndEarlRecompiled`. The bundle includes the private 32-bit helper runtime and 64-bit SDL3 under `/app/lib`, plus desktop/metainfo/icons/licenses, and requests network/IPC, X11/Wayland, PulseAudio, DRI and read-only host filesystem access (for the user's ROM selection in the launcher). Building requires the `flatpak` CLI (or a toolbx host fallback); installing/running it requires the matching Freedesktop runtime, e.g.:

```sh
flatpak install --user ./build/ToeJamAndEarlRecompiled-x86_64.flatpak
flatpak run io.github.chris_r_williams.ToeJamAndEarlRecompiled
```

`make packages` builds both. `tools/build_linux_packages.sh` is the equivalent direct script; it runs `make all` first, leaving `build/tje_recompiled` (plus the bundled runtime) available for local testing even though only the AppImage and Flatpak bundle are release artifacts.

### Windows cross-build

`tools/build_win32.sh` (or `make windows`) cross-compiles the 32-bit Windows build with the MinGW-w64/SDL3 toolchain under `.sdk/i686-mingw/` (override with `MINGW_ROOT=/path/to/toolchain` for the same unpacked layout). The Windows build links the game directly into one 32-bit GUI executable via `src/tje_core_win32.c`; it generates Windows-address metadata and PE symbol names in `build/win_meta/`. It writes `build/windows/ToeJamAndEarlRecompiled.exe` and packages `build/ToeJamAndEarlRecompiled-win32.zip` containing the executable, `SDL3.dll`, and `SDL3-LICENSE.txt`. The Windows build supports the same save states, rollback snapshots and rollback netplay as the Linux build using a native Windows cooperative context/stack restore.

## Run

```sh
./build/tje_recompiled                 # opens the launcher UI
./build/tje_recompiled --rom game.bin  # pre-selects the ROM in the launcher
./build/tje_recompiled --rom game.bin --launch
```

At first launch the launcher asks for a ROM. After selection the ROM is validated and its catalogued assets are extracted/cached under:

```
<SDL pref path>/assets/assets_<rev>_<sha1-prefix>.pak
<SDL pref path>/assets/assets_<rev>_<sha1-prefix>.manifest.txt
```

On Linux with the default SDL settings this is `~/.local/share/TJE/ToejamAndEarlRecompiled/`. The same directory holds `config.ini` (including the persisted `side_by_side_split` and `netplay_split_screen` settings), `saves/`, and `screenshots/`.

### Command-line options

```
--rom PATH              Pre-select ROM image (REV 00 or REV 02)
--scale NAME|N          nearest, bilinear, sharp, scale2x, scale3x, eagle2x, crt, lcd, pixelart
--widescreen 0|1
--side-by-side 0|1   Side-by-side split-screen (default top-bottom)
--integer 0|1
--vsync 0|1
--fullscreen
--volume 0-100
--netplay off|host|join
--netplay-split 0|1   Netplay split-screen (default 0: per-player single view)
--connect IP
--port N
--launch                Skip the launcher and start immediately
--help
```

Testing/automation helpers (useful for CI and screenshots):

```
--frames N              Run N offline (or netplay) frames as fast as possible, then exit
--screenshot PATH       Save final rendered framebuffer (BMP) in --frames mode
--raw-screenshot PATH   Save final raw RGB565 core frame (BMP) in --frames mode
--input-script S        Frame input script: 'start-end:button[+button],...' (Player 1)
--launcher-shot PATH    Render one launcher frame to BMP and exit
```

Example: run to in-game and capture a widescreen gameplay screenshot:

```sh
SCHED="$(python3 -c "print(','.join(f'{x}-{x}:start' for x in range(560,700,15)))"),800-900:right"
./build/tje_recompiled --rom path/to/tje.md --frames 1001 --widescreen 1 \
    --input-script "$SCHED" --screenshot /tmp/out.bmp --raw-screenshot /tmp/raw.bmp
```

## Controls

Open **CONTROLS...** in the launcher (left feature panel) or the in-game pause overlay to view and rebind every gameplay control. The screen has three columns: Player 1 keyboard, Player 2 keyboard, and the shared gamepad layout (used by both controllers). Select a binding with the mouse or arrow keys, press Enter / click, then press the new key or gamepad button; Esc / Back cancels a capture. If a key or button is already assigned, the two actions swap bindings so no binding is lost. **RESET DEFAULTS** restores the layout below. Changes apply immediately, persist in `config.ini` (`kb_p1_*`, `kb_p2_*`, `pad_*`), and are saved automatically.

Default bindings:

| Action | Player 1 keyboard | Player 2 keyboard | Gamepad (both controllers) |
|---|---|---|---|
| Move | W / A / S / D | I / J / K / L | D-pad or left stick |
| A | C | . | West (Xbox X) |
| B | V | / | South (Xbox A) |
| C | B | Right Shift | East (Xbox B) |
| Start | Enter | Left Shift | Start |
| Pause menu | Esc | — | Back / Guide |
| Help | F1 | | |
| FPS counter | F3 | | |
| Save state | F5 | | |
| Load state | F9 | | |
| Fullscreen | F11 | | |
| Screenshot | F12 | | |
| Quit | Ctrl+Q / close window | | |

The left stick always moves in addition to the bound buttons. While the gamepad A/C bindings remain on their defaults (West/East), North / LB also send A and RB also sends C; rebinding those buttons to another action disables the alias. Esc and gamepad Back / Guide remain reserved for the pause menu, and UI navigation stays fixed (arrows / D-pad, Enter / South, Esc / Back).

ROM browser: arrows/mouse select, Enter (or click selected row) opens directories/chooses a file, Backspace goes to parent directory, Esc closes.

## Netplay

1. Both players select the **same ROM revision**.
2. One player selects **JOIN**, enters the host IP and UDP port (default 7777), and presses
   **LAUNCH GAME**.
3. The host selects **HOST**, chooses the same port, and presses **LAUNCH GAME** (share your IP).
4. Both sides start a fresh game at frame 0 in deterministic rollback mode. Host input is Player 1, join input is Player 2.
5. Leave **NETPLAY SPLIT-SCREEN** off (the default) for per-player full-screen views with the combined two-player HUD, or turn it on for the conventional mirrored shared/split screen. The host's choice is negotiated in the handshake and adopted by the joiner.

The native core advances exactly one deterministic video frame per host frame: input polling, VBlank/HBlank callbacks, RNG use in wait loops, and gameplay updates are all frame-locked. The network layer sends only:

- `HELLO` / `HELLO_ACK`: ROM SHA-1 verification, session id, and the host's widescreen setting (byte 6 bit 0), side-by-side split-screen setting (byte 6 bit 1) and netplay split-screen toggle (byte 6 bit 2) in the ACK flags;
- `INPUT`: a 64-frame sliding bundle of the sender's 16-bit controller masks (one new frame per tick, plus unused history slots); missing remote inputs are predicted locally and corrected by rollback when the sender's bundle arrives;
- `PONG`: RTT timestamp reply;
- `BYE`: graceful close.

No work-RAM data, RAM hash, or game-state snapshot is transmitted. Rollback snapshots stay entirely inside each local 32-bit helper process (64 slots captured at the cooperative `wait_frame` checkpoint, including work RAM, converted data, VDP, audio and game-thread stack).
If a misprediction is older than the snapshot window or a snapshot fails, the session reports an error. A timeout (8 s without peer traffic) pauses the session and reports the lost connection. The UDP port (default 7777, or the chosen port) must be reachable by the host.

## Native architecture summary

- The decompiled game C code is compiled to native 32-bit code and linked with a native hardware layer under `src/native/src/` in the `tje_core32` helper process. Work RAM is mapped at the original 68K address window (`0xFF0000`), converted ROM tables live at `0x00200000 + cartridge offset`, and static RAM/data symbols resolve to those addresses through generated linker symbols. The 64-bit frontend receives frames, audio, work RAM and status from the helper over shared memory and sends input via pipe RPC.
- `tje_native_vdp.c` and the hardware hooks in `tje_native_asm.c` implement VDP control/data ports, VRAM/CRAM/VSRAM, register  state, DMA/upload helpers, sprite-table serialization, and a native software Mode 5 renderer  (planes A/B, window, HScroll/VScroll, sprites, priority, shadow/highlight).
- `tje_native_runtime.c` converts and relocates ROM data (endianness and absolute pointers), manages the cooperative frame boundary, runs a game thread synchronized with the host's `run_frame` calls, and pumps audio frames.
- `tje_native_asm.c` contains native C replacements for all non-C game routines: collision queries, controller reads, VDP upload helpers, DMA, RLE sprite unpackers, interrupt wrappers, and MCC runtime math helpers.
- `tje_native_sound.c` ports the game's 68000 sound sequencer and request handling to C.
- `tje_native_audio.c` is the native audio driver: SN76489 PSG model, transcription of the Z80 driver's PSG effect timing/sequences, and PCM sample streaming into the YM2612 DAC. FM and DAC synthesis use `third_party/ymfm` (`tje_native_ymfm.cpp` adapter).
- `tje_native_vdp.c` also implements the native widescreen name-table fill, restating the decompiled `BuildCameraTileRow`/`BuildCameraTileColumn`, `GetLevelMetatileTile`, `GetOverlayMetatileTile`, map-cell decode, wrap rules and camera/VRAM tile mapping. Its side-by-side split-screen path composes two full-height virtual viewports, repositions the per-player HUD and sprites, draws the vertical 8px divider from the original divider tile palette, masks the vertical entry wipe, and renders narrow 27-column inventory panels inside each player's own half-width viewport (scaled horizontally for 4:3) with the divider kept on top while each player's world sprites stay alive underneath. Its netplay single-view path renders the local player's full-screen viewport from split-screen camera/plane data with the shared two-player HUD, and falls back to the ordinary two-player screen for modal/global states; `tools/prepare_native_game.py` injects the matching split-view/visibility/HUD/modal hooks into the decompiled game sources.
- Save states (`tje_native_state.c`, `src/tje_core.c` IPC commands) serialize work RAM, the converted data window, `TjeVdp`, the native audio driver (including ymfm's `save_restore`), the audio accumulator and the game thread's stack/ucontext while preserving the live IPC synchronization/TLS state. The 32-bit helper snapshots at its cooperative `wait_frame` checkpoint; loading restores memory and switches back into the saved cooperative context.
The file header carries a ROM SHA-1 and core code tag to reject incompatible states.

See `docs/ARCHITECTURE.md` for details, including the compiler/endianness/portability rules and
the sound driver boundary.

## Project layout

```
src/                       Modern C11 SDL3 frontend
  main.c                   App states, launcher/lobby/game loops, CLI, widescreen gating
  launcher.c, ui.c         Launcher UI, file browser, help, procedural background, bitmap font
  overlay.c                In-game pause/settings overlay
  controls.c               Shared controls viewer/rebinder screen (launcher + overlay)
  render.c                 Software scalers + CRT/LCD effects + fast full-window presentation
  input.c                  SDL3 gamepad + keyboard actions (configurable) and UI events
  netplay.c                UDP handshake, input-only rollback, timeout reporting
  tje_core.c               64-bit IPC core wrapper, audio ring, RAM helpers, frame/input API
  tje_core_ipc.h           Shared 32/64-bit helper request/response/shared-memory layout
  tje_core_service.c       32-bit native game-core helper process entry point
  rom.c, assets.c, sha1.c  ROM validation and asset extraction
  config.c                 Persistent options and keyboard/gamepad bindings
  tje_core_win32.c         Direct in-process Windows core wrapper
  generated/               Generated decomp metadata (no ROM assets)
  assets/                  Text icon set: small `TE`, medium `T&E`, large `TJ&E` (`.png`, multi-size `.ico`, window BMP)
  native/
    game/                  Vendored decompiled C sources + headers (REV 02, no assets)
    src/                   Native runtime, hardware/VDP, audio driver, asm ports, sound port,
                           save-state serialization (`tje_native_state.c`)
    generated/             Generated symbol/data-unit metadata and linker symbols
third_party/
  font8x8/                 Public-domain 8x8 bitmap font
  ymfm/                    BSD-3-Clause YM2612/OPN2 chip synthesis core
.sdk/i686/                 32-bit i686 headers/linker/runtime bundle for tje_core32
.sdk/x86_64/               64-bit SDL3 headers/library for the frontend
.sdk/i686-mingw/           MinGW-w64 + SDL3 cross-build toolchain for the Windows build
tools/
  prepare_native_game.py   Rewrites/injects native hardware calls and cooperative waits
  gen_native_meta.py       Generates native data-unit/code-pointer/REV00 mapping metadata
  gen_decomp_tables.py     Generates frontend ROM/asset metadata (src/generated)
  build_win32.sh           MinGW-w64 Windows cross-build + zip packager
  build_appimage.sh        AppImage builder (bundled SDL3 + 32-bit runtime)
  build_flatpak.sh         Freedesktop Flatpak bundle builder
  build_linux_packages.sh  Builds both Linux packages
  smoke_test.sh            Launcher/controls/gameplay/filter/REV00/netplay smoke test
packaging/                  Desktop entry, AppStream metainfo and AppRun launcher
docs/                      Architecture and third-party/license notes
```

## Testing

```sh
tools/smoke_test.sh /path/to/tje-rev02.md [port]
# optionally also test a REV 00 ROM:
TJE_REV00_ROM=/path/to/tje-rev00.bin tools/smoke_test.sh /path/to/tje-rev02.md
```

The smoke test runs with SDL's offscreen video driver and software renderer for CI determinism. It checks the launcher render, the controls screens in the launcher and pause overlay, 424×224 widescreen scenes including the Sega logo/title/intro, Who/What/Jam Out menus, Jam Out dancing and ship-status screen, side-by-side split-screen rendering in both 424×224 widescreen and 320×224 4:3 (and that it differs from the default top/bottom split), all nine scaler modes, REV 00 data translation when a REV 00 ROM is supplied, and local host/join rollback netplay sessions with no loss/desync: split-screen ON mirrors both screens byte-for-byte, default per-player views render distinct host/join frames, and a joiner adopts the host's widescreen, side-by-side and netplay split-screen settings.
No work-RAM hash is computed or sent by the netplay protocol.

## Decompilation

The decompiled game source is from [mooki000/toejam-earl-decomp](https://github.com/mooki000/toejam-earl-decomp). I beat them to discovering the compiler on [March 8, 2026](https://github.com/bstreiff/tje-disasm/issues/2), since they say they figured it out on [October 21, 2026](https://github.com/mooki000/toejam-earl-decomp/blob/main/docs/COMPILER.md), but I sat on this project for a while and they beat me to the decompile.

## Recompilation

The game's decompiled C code is compiled to native host code, together with a native VDP-style renderer, frame loop, and audio driver. There is no Genesis, 68000, or Z80 emulator core in the build; gameplay and rendering are native host code.

The game code model is based on **REV 02**. Assets are never shipped in this repository: they are read at runtime from a user-supplied **REV 00 or REV 02** ROM image (REV 00 data is translated to the REV 02 runtime layout at load time).

The frontend is a native 64-bit C11 SDL3 application with a launcher UI, ROM browser, in-game pause/settings overlay, remappable keyboard and gamepad controls, gamepad support with hot-plugging, true in-game widescreen, pixel-art scalers/CRT/LCD filters, volume control, and two-player rollback UDP netplay. The decompiled game code runs natively in a bundled 32-bit helper process (its RAM and ROM layouts use 4-byte pointers and `long`), exchanging frames, audio, input and work RAM with the 64-bit frontend through shared memory and pipes.

## FAQ

- Is this AI slop?
  - It could have been, for sure. However, I am a big fan of the TJ&E franchise, and also a software developer by profession, so I knew how the game was supposed to play, specifically how I wanted it to be implemented, and how to test the implementation. There was AI assistance, but there was also a lot of human-directed design and human testing. I am confident in saying that the end result is not slop.

## License / credits

Original frontend/native-port code in this folder is MIT-licensed (see `LICENSE`). SDL3 is zlib-licensed. The 8×8 font is public domain. Bundled runtime libraries under `.sdk/i686/runtime` and `.sdk/x86_64` come from Fedora packages and retain their respective licenses. *ToeJam & Earl* is © Sega / its respective rights holders; this project distributes no ROM, graphics, audio, maps, text, or other game assets.
