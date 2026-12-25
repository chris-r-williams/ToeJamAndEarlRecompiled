# ToeJam & Earl Recompiled — Initial Release

A native PC source port of *ToeJam & Earl* (Sega Genesis, 1991) built from the REV 02 decompilation with REV 00 and REV 02 ROM support. Game logic, rendering, rendering extensions, audio driver and save/rollback systems run natively; no Genesis/68000/Z80 emulator core is used. No game assets are included — the port loads assets from a ROM you already own.

## Highlights

- **Native game core without an emulator core**: 109 decompiled C translation units (598 functions) plus native C implementations of the remaining 68000 assembly routines. The 64-bit SDL3 frontend launches a private 32-bit native game-core helper because the decompiled ABI uses 4-byte pointers/longs.
- **True in-game widescreen**: 424×224 gameplay and full-width support across the Sega logo, title, intro, menus, Jam Out, ship screens, ending and widescreen transition scenes, with screen-by-screen artwork/tile fixes and no stretching.
- **Side-by-side split-screen option**: In addition to the original top/bottom split (still the default), the launcher, pause overlay and `--side-by-side 0|1` option can arrange the two players' views left/right. Both halves render full-height views with separate HUDs and a vertical 8px purple divider using the original divider palette/tile pattern; the split-screen entry wipe runs inward from the side edges. Side-by-side applies during normal split-level gameplay and automatically uses the original layout for map/inventory windows, elevators, cutscenes and the final level.
- **Rollback netplay (experimental)**: Host/join over UDP with SHA-1 ROM verification, redundant 64-frame input bundles, input prediction and a local 64-slot in-memory snapshot ring for rollback. The host's widescreen ratio and side-by-side split-screen setting are negotiated in the handshake and adopted by the joiner. No RAM dumps, state hashes or save states are exchanged over the network.
- **Save states**: Quick-save `F5` / quick-load `F9` and pause-overlay save/load rows, serializing work RAM, converted ROM data, VDP, native audio/ymfm state and the cooperative game thread context. Save states are validated against the ROM SHA-1 and core build, and are disabled during netplay.
- **Controls and remapping**: Keyboard Player 1 (`WASD` + `C/V/B` + Enter), keyboard Player 2 (`IJKL` + `.`/`/`/Right Shift` + Left Shift) and SDL3 gamepads (Controller 1 = Player 1, Controller 2 = Player 2). View and rebind every action from the launcher or pause overlay; bindings persist in `config.ini`.
- **Display options**: Nearest (default), Bilinear, Sharp Bilinear, Scale2x, Scale3x, Eagle 2x, CRT Scanlines, LCD Grid and SDL Pixel Art modes, plus integer scaling, VSync, fullscreen and live pause-overlay changes.
- **Audio**: Native transcription of the 68000 sound sequencer and Z80 PSG effect driver, YM2612 FM/DAC synthesis via `ymfm`, SN76489-compatible PSG and original-rate PCM playback. Optional PSG driver snippets are synthesized natively; no Z80 interpreter or CPU ROM executes.
- **Launcher and pause overlay**: ROM browser, revision/status display, all display/audio options, controls screen, save/load, screenshots, netplay host/join fields and recent-ROM handling.

## Downloads

### Linux x86_64

- **AppImage**: `ToeJamAndEarlRecompiled-x86_64.AppImage`
  - Bundles the frontend, SDL3, the private 32-bit core runtime, desktop entry, AppStream metadata, icons and licenses.
  - Run `chmod +x ToeJamAndEarlRecompiled-x86_64.AppImage && ./ToeJamAndEarlRecompiled-x86_64.AppImage`.
  - If FUSE is unavailable, run with `APPIMAGE_EXTRACT_AND_RUN=1 ./ToeJamAndEarlRecompiled-x86_64.AppImage`.
- **Flatpak bundle**: `ToeJamAndEarlRecompiled-x86_64.flatpak`
  - App ID: `io.github.chris_r_williams.ToeJamAndEarlRecompiled`
  - Target runtime/SDK: Freedesktop `org.freedesktop.Platform` / `org.freedesktop.Sdk`, branch `26.08` by default.
  - Install and run:

    ```sh
    flatpak install --user ./ToeJamAndEarlRecompiled-x86_64.flatpak
    flatpak run io.github.chris_r_williams.ToeJamAndEarlRecompiled
    ```

  - The bundle includes the private 32-bit runtime and 64-bit SDL3. It requests network access for experimental netplay, X11/Wayland/PulseAudio/DRI access and read-only host filesystem access so you can choose your ROM in the launcher.

### Windows (32-bit)

- **Zip**: `ToeJamAndEarlRecompiled-win32.zip`
  - Contains `ToeJamAndEarlRecompiled.exe`, `SDL3.dll` and `SDL3-LICENSE.txt`.
  - Extract the archive and run `ToeJamAndEarlRecompiled.exe`. The game core runs in-process in the same 32-bit executable, with the same widescreen, save-state, rollback snapshot and netplay features.

## Quick Start

1. Obtain a plain, non-interleaved 1 MiB Genesis/Mega Drive ROM dump you own.
2. Launch the app (or run `./tje_recompiled --rom /path/to/game.md --launch` on Linux).
3. In the launcher, select **BROWSE...** and choose the ROM, or pass `--rom PATH`.
4. Choose options such as **WIDESCREEN (IN-GAME)** (on by default) and **SIDE-BY-SIDE SPLIT-SCREEN** (off by default), then select **LAUNCH GAME**.
5. Press `Esc` (or gamepad Back/Guide) in-game for the pause/settings overlay.

Supported ROM revisions (SHA-1 / CRC-32):

| Revision | SHA-1 | CRC-32 |
|---|---|---|
| REV 00 | `7f82d8b57fff88bdca5d8aff85b01e231dc1239a` | `d1b36786` |
| REV 02 | `85e8d0a4fac591b25b77c35680ac4175976f251b` | `7a588f4b` |

Both revisions run REV 02 game logic. For REV 00, data units are translated into the REV 02 layout at load time.

## Default Controls

| Action | Player 1 keyboard | Player 2 keyboard | Gamepad (both players) |
|---|---|---|---|
| Move | `W` / `A` / `S` / `D` | `I` / `J` / `K` / `L` | D-pad or left stick |
| A | `C` | `.` | West (Xbox X) |
| B | `V` | `/` | South (Xbox A) |
| C | `B` | Right Shift | East (Xbox B) |
| Start | Enter | Left Shift | Start |
| Pause/settings | `Esc` | — | Back / Guide |
| Save state | `F5` | | |
| Load state | `F9` | | |
| FPS counter | `F3` | | |
| Fullscreen | `F11` | | |
| Screenshot | `F12` | | |
| Quit | `Ctrl+Q` / close window | | |

All bindings except the fixed UI/pause shortcuts can be changed in the **CONTROLS...** screen. The launcher and pause overlay provide live toggles; settings are saved to `config.ini`.

## Experimental — Netplay

Netplay is available from the launcher (**NETPLAY MODE: HOST/JOIN**) and is labelled experimental.

- Both players must supply the **same ROM revision**.
- One player selects **HOST**, sets a reachable UDP port (default `7777`), and starts the lobby; the other selects **JOIN**, enters the host IP and port, and starts the lobby.
- The host plays Player 1 and the joiner plays Player 2. A fresh game starts at frame 0 in deterministic rollback mode.
- The handshake transfers the host's widescreen and side-by-side split-screen settings (handshake byte 6 bits 0 and 1); the joiner adopts and saves them before the first session frame.
- The protocol sends only ROM SHA-1 handshake packets, redundant per-player input bundles, RTT pings and close packets. Rollback snapshots stay local in each 32-bit core process.
- The pause/settings overlay is disabled during netplay: `Esc` shows an on-screen notice and pressing it again ends the session and returns to the launcher. `F11` still toggles fullscreen.
- Eight seconds without peer traffic reports a lost connection.
- Netplay requires network access; for Flatpak, network permission is already included in the bundle.

## Platform Notes

- **Linux x86_64**: Primary/tested platform. Both the AppImage and Flatpak bundle include the private 32-bit helper runtime and SDL3 so a system SDL3 or 32-bit glibc installation is not required for the game itself, although SDL3 still loads the host's desktop/audio libraries at runtime.
- **Windows 32-bit**: Cross-built as a single-process 32-bit executable using MinGW-w64 and bundled SDL3. Save states, rollback snapshots and netplay are implemented for Windows with a native i686 context-switch restore path. It was built and checked statically; there was no Wine or Windows runtime available for interactive validation in this environment.
- **macOS**: Not built or tested. The user does not own a Mac; the native sources will probably build on macOS with some minimal platform adjustments, but no macOS binary is included and it should be treated as untested.

## Known Notes

- No game assets are included or redistributed. The port validates your ROM and extracts/loads assets from it at runtime; the ROM itself is never modified.
- Side-by-side split-screen is a display layout option and does not alter gameplay rules or PRNG draws; the default remains the original top/bottom split. It falls back to the top/bottom renderer for windows such as the map/inventory, non-gameplay scenes and the final level.
- Save states are tied to the ROM SHA-1 and a core build fingerprint; states created by a different build or ROM revision are rejected.
- Final-level/endgame and long-play state behavior can be sensitive to build changes; keep backups of your `saves/` directory if you rely on long-lived quicksaves.

## Verification

The source tree includes `tools/smoke_test.sh`, which runs headlessly with SDL's offscreen video driver and software renderer. It verifies the launcher and controls screens, widescreen title/intro/menu/Jam Out/ship screens, widescreen gameplay, side-by-side split-screen in widescreen and 4:3, all nine scaler modes, optional REV 00 data translation, and host/join rollback netplay determinism including adoption of the host's widescreen and split-screen layout.

## Third-Party Notices and Credits

- **mooki000/toejam-earl-decomp** (mschienbein) — source of the bundled decompiled game source and metadata: <https://github.com/mooki000/toejam-earl-decomp> (snapshot commit `57fc83fc54781af8e992bbc3b32afe788c1dbd01`). The upstream project credits [bstreiff/tje-disasm](https://github.com/bstreiff/tje-disasm) and [RyanFaeScotland's ToeJam & Earl disassembly](https://bitbucket.org/RyanFaeScotland/toejamandearldisassembly) for prior disassembly work. No explicit license file was present in the upstream snapshot when checked.
- **SDL 3** — zlib license; notice included in the AppImage/Flatpak/Windows packages.
- **ymfm** — BSD-3-Clause YM2612/OPN2 chip synthesis core; license included in the source tree and Linux packages.
- **font8x8** — public-domain 8×8 bitmap font.
