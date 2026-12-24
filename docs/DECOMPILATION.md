# Decompilation process

This document describes how the original *ToeJam & Earl* disassembly was turned into a
matching C source tree, and how the original Microtec build tools were ported to Linux so the
recovered code could be verified against the retail ROMs byte-for-byte.

## Goal

The decompilation had two goals:

1. Recover all game logic as ordinary C source that can be rebuilt with the same compiler
   options the original developers used.
2. Prove the recovery is exact: every compiled translation unit and the final 1 MiB ROM image
   must match a retail ROM dump byte-for-byte.

Two retail revisions were used as reference targets:

| Revision | SHA-1 | CRC-32 |
|---|---|---|
| REV 00 | `7f82d8b57fff88bdca5d8aff85b01e231dc1239a` | `0xd1b36786` |
| REV 02 | `85e8d0a4fac591b25b77c35680ac4175976f251b` | `0x7a588f4b` |

No graphics, maps, music, text, or other ROM-derived data are part of the decompilation.
The checked-in result contains only code, layout declarations, assembly placeholders and
address/unit metadata. All non-code bytes are supplied by the user's ROM during a rebuild.

## Recovering the game code

The game code was split into code and data using the cartridge image and symbol/unit metadata:

- `src/decompile/decomp/src/` contains C sources for 598 functions grouped into 109
  translation units.
- `src/decompile/asm/rev00.S` and `rev02.S` contain the remaining non-C routines as 68000
  assembly, with `DS.B` placeholders for non-code data.
- `src/decompile/decomp/include/` contains the reconstructed shared headers and type/layout
  declarations.
- `src/decompile/decomp/config/` contains the symbol tables, data-unit catalogue, unit
  definitions and REV 00/REV 02 correspondence metadata. This is also the metadata consumed
  by `tools/gen_decomp_tables.py` and `tools/gen_native_meta.py` when generating this port.

The recovery was written to produce the original instruction selection and register patterns,
not just equivalent C. Recovered types, signedness, structure packing, statement order and
expression shapes matter because they affect what MCC68K emits. The eight behaviour changes
between REV 00 and REV 02, plus the address shifts they caused, are represented by revision
conditionals and correspondence metadata rather than separate forks of the source tree.

## Rebuilding with the original compiler

Byte-for-byte verification required running the original DOS-era Microtec toolchain:

- **MCC68K 3.3K** — C compiler
- **ASM68K 6.6A** — assembler
- **LNK68K 6.6A** — linker

The rebuild pipeline works in stages:

1. Validate the supplied ROM and identify REV 00 or REV 02.
2. Compile each of the 109 C translation units with MCC68K using the recorded flags
   (including `/STRINTEXT`).
3. Assemble/verify each compiled unit with ASM68K and compare its bytes against the
   corresponding code range in the retail ROM.
4. Assemble the remaining assembly baseline, fill every `DS.B` non-code gap from the supplied
   ROM, and link the C objects and remaining assembly with LNK68K.
5. Verify the complete 1 MiB output image against the expected SHA-1 and CRC-32.

The generated images (`tje/build/.../TJE.BIN`) are ROM-derived build products and are not
source.

## Porting the Microtec tools to Linux

The original Microtec tools are copyrighted DOS binaries and are not distributed in this
repository. To make the matching rebuild reproducible on Linux, the tools were ported instead
of running them under a DOS emulator at build time.

### 1. Inspecting and snapshotting the DOS executables

A small Unicorn-based DOS harness was used to explore the original executables, observe their
DOS interrupt services, trace execution and capture the loaded memory layouts. MCC68K uses
overlay banks, so memory snapshots and entry-point metadata were extracted for its main image
and each overlay. The resulting memory images and metadata describe the guest code and data
address space without needing the original DOS environment at rebuild time.

### 2. Translating x86 tool code with spinball-research's lifter

The x86-to-C translation used the **lifter** from
[jnmartin84/spinball-research](https://github.com/jnmartin84/spinball-research)
([lifter directory](https://github.com/jnmartin84/spinball-research/tree/main/lifter)).
That project recovered Sonic Spinball's C source and translated Microtec's compiler from x86
to portable C; its lifter is licensed CC BY-NC-SA 4.0.

The lifter (`lifter/lift.py`) is a static translator:

- It disassembles reachable x86 instructions with Capstone and emits standalone C99/POSIX
  functions with an explicit guest register/flag/memory state.
- It has no runtime x86 instruction decoder and does not execute x86 host code in the rebuilt
  tools. Unsupported instructions or undiscovered control-flow targets fail explicitly.
- Memory-image loaders feed the peeled executable and overlay snapshots into the translator.
- A small runtime (`runtime.h`, `unix_runtime.c`) provides guest memory access, x86 flag and
  arithmetic helper functions, DOS `INT 21` file/console/overlay services, and a POSIX host
  bridge for the translated tools.

The lifter was applied to the main image and overlay images for each Microtec tool separately.
The generated C pages, overlay bank images and native runtime were then compiled into small
standalone Linux executables for MCC68K, ASM68K and LNK68K, with wrapper scripts presenting
the same command-line/file interface expected by the rebuild driver.

Because these translated binaries are derived from the original Microtec tool code, the
tool-port sources, compiled programs and generated memory images were removed from this
repository. The lifter itself and the decompiled game C do not include those binaries. Anyone
reconstructing the tools can do so from their own legally obtained originals using the
spinball-research lifter.

## Relationship to this native recompilation port

The decompilation produced a matching 68000 source tree; this port then took a different
runtime path:

- The decompiled C in `src/native/game/` is compiled as native 32-bit i386 host code using
  the decompiled ABI (4-byte pointers/longs, `-fpack-struct=2`), not as 68000 code.
- `tools/prepare_native_game.py` rewrites hardware register access, DMA/tile uploads, interrupt
  waits and a few host-safety cases into calls to the native runtime in `src/native/src/`.
- Generated metadata describes ROM data units, pointers, work-RAM symbols and revision
  mapping. The actual game assets remain in the user's ROM and are read only at runtime.
- No Genesis/68000/Z80 emulator core is present; the VDP-style renderer, audio synthesis and
  input handling are native host implementations.

## Attribution and licensing

- **spinball-research lifter**: Copyright 2026 jnmartin84, CC BY-NC-SA 4.0
  (<https://creativecommons.org/licenses/by-nc-sa/4.0/>). Used as a build-time tool to port
  the Microtec executables; the lifter and translated tool binaries are not bundled here.
- **Microtec MCC68K/ASM68K/LNK68K**: original proprietary/copyrighted tools; not distributed.
- **ToeJam & Earl**: © Sega and its respective rights holders. The decompilation and this
  repository distribute no ROM, graphics, audio, maps, text or other game assets.
