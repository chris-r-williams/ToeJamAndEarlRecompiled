# Third-party components and licenses

## SDL3

Location: `.sdk/x86_64/` (`include/SDL3` headers and 64-bit `libSDL3.so.0.4.22`, copied to
`build/lib64/`). The 64-bit frontend uses SDL3 dynamically for video, audio, gamepads, events,
filesystem and threads. The Windows build packages `SDL3.dll` together with a copy of the license
(`SDL3-LICENSE.txt`); the repository copy lives at `third_party/SDL3-LICENSE.txt`.

SDL is Copyright (c) 1997-2026 Sam Lantinga and contributors, distributed under the zlib license.
The bundled 64-bit SDL3 file comes from Fedora 44 packages; SDL3 loads the system's 64-bit
X11/Wayland/audio libraries at runtime. The `.sdk/i686/runtime` bundle still contains 32-bit
libraries (including X11/Wayland/audio support) from Fedora packages retained for the i686 core
helper/runtime, under their own upstream licenses.

## font8x8

Location: `third_party/font8x8/font8x8_basic.h`

8×8 monochrome bitmap font by Daniel Hepper, based on Marcel Sondaar / IBM public-domain VGA
fonts. Released into the public domain by its author (header states "License: Public Domain").

## ymfm

Location: `third_party/ymfm/`

BSD 3-Clause License, Copyright (c) 2021 Aaron Giles. The YM2612/OPN2 chip core from
https://github.com/aaronsgiles/ymfm is compiled as C++17 into the native audio path to render
the register stream produced by the ported game sequencer. The full license text is in
`third_party/ymfm/LICENSE`. Only the OPN2/ADPCM/SSG support files needed by the YM2612 core are
vendored.

## Decompiled game sources

Location: `src/native/game/`

The decompiled C sources and headers are taken from the matching decompilation workspace copy
at `src/decompile/decomp`. They contain only code and layout declarations for the game's
functions, structures, RAM symbols and ROM symbol interfaces; no graphics, maps, music, text, or
other game assets are embedded. The REV 02 code is the primary model; assembly routines under
`src/native/game/src/asm/` and `src/native/game/src/z80/` are kept as documentation for the
native C ports in `src/native/src/tje_native_asm.c`, `tje_native_sound.c` and
`tje_native_audio.c`. The bundled `src/decompile` copy contains the decompilation
source, metadata and assembly reference; generated build output/work caches and tool-port
binaries are intentionally not included.

## Generated metadata

`tools/gen_decomp_tables.py` and `tools/gen_native_meta.py` read metadata from the bundled
`src/decompile` workspace (`decomp/config/{rev00,rev02}`). Only addresses, sizes, layout
descriptors, unit names, pointers-to-symbol mappings and symbol offsets are emitted into
`src/generated/` and `src/native/generated/`. Game assets are always read from the user's ROM at
runtime.

## 32-bit i686 SDK / runtime bundle

Location: `.sdk/i686/`

The 64-bit frontend spawns the native game-core helper `build/lib32/tje_core32` as a 32-bit i386
executable because the decompiled ABI uses 4-byte pointers/longs. `.sdk/i686/include` and
`.sdk/i686/lib` hold the i686 glibc headers and linker inputs; `.sdk/i686/runtime` holds the
bundled dynamic loader and runtime shared libraries copied into `build/lib32/` (glibc, libgcc,
libstdc++, and supporting libraries). The project compiles `third_party/ymfm` with the system
`g++ -m32` using the 32-bit libstdc++ headers. These files are unmodified upstream components
from Fedora 44 RPMs and remain under their respective licenses. They are not game assets.

## ToeJam & Earl game

*ToeJam & Earl* is © Sega / its respective rights holders. No ROM, graphics, audio, maps, text or
other game assets are distributed in this repository. A legally obtained retail ROM (REV 00 or
REV 02) is required to play.
