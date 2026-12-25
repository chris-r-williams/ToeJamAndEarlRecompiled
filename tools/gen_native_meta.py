#!/usr/bin/env python3
"""Generate native-port metadata from an external mooki000/toejam-earl-decomp checkout.

Outputs (under src/native/generated):
  - native_symbols.S : absolute linker symbols for work RAM (0xFF0000 page) and
                       converted ROM data (mapped at DATA_BASE + cartridge offset);
  - native_meta.h/.c : typed data-unit conversion/relocation descriptors for
                       REV 00 and REV 02, plus pointer-target code symbols.

No game assets are emitted: only addresses, sizes and layout metadata.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

KINDS = [
    "RAW", "VALUES16", "VALUES32", "POINTER_TABLE", "RECORDS",
    "METASPRITE", "MUSIC", "PCM", "PALETTE",
]

DATA_BASE = 0x00200000
RAM_BASE = 0xFF0000


def load_json(path: Path):
    return json.loads(path.read_text())


def unit_kind(u: dict) -> str:
    k = u["kind"]
    p = u.get("params") or {}
    if k == "values":
        w = p.get("width", 1)
        if w == 1:
            return "RAW"
        if w == 2:
            return "VALUES16"
        if w == 4:
            return "VALUES32"
        raise SystemExit(f"unsupported values width {w} in {u['name']}")
    if k == "palette":
        return "PALETTE"
    if k == "pointer_table":
        return "POINTER_TABLE"
    if k == "records":
        return "RECORDS"
    if k == "metasprite":
        return "METASPRITE"
    if k == "sprite_header":
        return "METASPRITE"
    if k == "music":
        return "MUSIC"
    if k == "pcm":
        return "PCM"
    return "RAW"


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--decomp", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--target", choices=("linux", "windows"), default="linux",
                    help="Output fixed bases/symbol decorations for the target ABI")
    args = ap.parse_args()
    decomp = Path(args.decomp)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    target_windows = args.target == "windows"
    data_base = 0x20000000 if target_windows else DATA_BASE
    ram_base = 0x30000000 if target_windows else RAM_BASE
    ext_base = 0x40000000 if target_windows else 0x30000000
    asm_prefix = "_" if target_windows else ""

    revisions = ["rev00", "rev02"]
    names = {r: load_json(decomp / "config" / r / "names.json")["symbols"] for r in revisions}
    units = {r: load_json(decomp / "config" / r / "data_units.json")["units"] for r in revisions}

    # Code pointer targets (verified against the decompiled ROM layout).
    known_pointer_targets = [
        "AI_BoogieTouch", "AI_GenericEnemyThink", "AI_MailboxTouch",
        "AI_OperaSingerTouch", "AI_WisemanTouch", "AI_WizardTouch",
        "ChickenAbility", "CupidAbility", "DropPresentsAbility",
        "EarthlingAdvanceHorizontalTurnAnimation", "EarthlingMoveOnAllowedTerrain",
        "EarthlingMoveWithinMapBounds", "EarthlingThinkHorizontalReversal",
        "EarthlingThinkHorizontalWander", "EarthlingThinkTargetedResetCycle",
        "EarthlingThinkTimedMovement", "HottubAbility", "HulaAbility",
        "LemonadeAbility", "MoleAbility", "Player_Squish", "Player_Youch",
        "SantaLogic", "ShipPieceAbility", "WhirlWindAbility",
        "MusicProcessTemplateRestartHook",
    ]
    # Look up addresses in each revision. REV 00 names some functions only
    # through the revision correspondence table; translate from REV 02.
    amaps: dict[str, dict[str, int]] = {}
    for r in revisions:
        amap = {}
        for s in names[r]:
            a = int(s["address"], 16)
            amap[s["name"]] = a
            for al in s.get("aliases", []):
                amap[al["name"] if isinstance(al, dict) else al] = a
        amaps[r] = amap
    corr_file = decomp / "config" / "rev00" / "correspondence.json"
    rev00_from_rev02 = {}
    if corr_file.is_file():
        for pair in load_json(corr_file)["functions"]:
            rev00_from_rev02[int(pair["rev02"], 16)] = int(pair["rev00"], 16)
    target_addrs: dict[str, dict[str, int]] = {}
    for r in revisions:
        target_addrs[r] = {}
        for t in known_pointer_targets:
            if t in amaps[r]:
                target_addrs[r][t] = amaps[r][t]
            elif r == "rev00" and t in amaps["rev02"]:
                a2 = amaps["rev02"][t]
                if a2 not in rev00_from_rev02:
                    raise SystemExit(f"missing rev00 correspondence for {t} at {a2:#x}")
                target_addrs[r][t] = rev00_from_rev02[a2]
            else:
                raise SystemExit(f"missing pointer target symbol {t} in {r}")

    # ---- native_symbols.S : canonical REV 02 data + common RAM symbols ----
    syms: dict[str, int] = {}
    # Big-endian sub-word aliases name the low byte/halfword at +1/+2 in the
    # 68000 address map; on the little-endian host those live at offset 0.
    LE_ALIAS_TO_CANONICAL = {
        "gFrameCounterLowByte": "gFrameCounter",
        "gCameraColumnUploadHeightLowByte": "gCameraColumnUploadHeight",
        "gElevatorRideScrollYLowWord": "gElevatorRideScrollYFixed",
        "gTerrainQueryMetatileLowByte": "gTerrainQueryMetatileWord",
        "gNextSpeechLifetimeOverrideLowByte": "gNextSpeechLifetimeOverride",
    }
    ram_addr_by_name = {}
    for s in names["rev02"]:
        if s.get("kind") == "ram":
            a = ram_base + (int(s["address"], 16) - 0xFF0000)
            ram_addr_by_name[s["name"]] = a
            for al in s.get("aliases", []):
                ram_addr_by_name[al["name"] if isinstance(al, dict) else al] = a
    for s in names["rev02"]:
        if s.get("kind") == "ram":
            a = ram_base + (int(s["address"], 16) - 0xFF0000)
            syms[s["name"]] = a
            for al in s.get("aliases", []):
                syms[al["name"] if isinstance(al, dict) else al] = a
        elif s.get("kind") == "rom_data":
            a = data_base + int(s["address"], 16)
            syms[s["name"]] = a
            for al in s.get("aliases", []):
                syms[al["name"] if isinstance(al, dict) else al] = a
    for alias, canonical in LE_ALIAS_TO_CANONICAL.items():
        if canonical not in ram_addr_by_name:
            raise SystemExit(f"missing canonical symbol {canonical} for {alias}")
        syms[alias] = ram_addr_by_name[canonical]
    for u in units["rev02"]:
        a = data_base + int(u["address"], 16)
        # unit names are C-usable identifiers (normalized by the decomp tool)
        if u["name"] in syms and syms[u["name"]] != a:
            raise SystemExit(f"symbol collision {u['name']}: {syms[u['name']]:#x} vs {a:#x}")
        syms[u["name"]] = a
    # PC-port relocated expanded sprite state, mapped in the helper's native
    # extension RAM region at 0x30000000 (sizes live in ram_sprites.h and
    # tje_native_internal.h). The old work-RAM slots remain untouched.
    for name, offset in {
        "gHardwareSpriteTable": 0x000000,
        "gHardwareSpriteRootLink": 0x000003,
        "gHudHardwareSpriteBytes": 0x000058,
        "gPrimaryViewportSentinelLink": 0x0000BB,
        "gViewportSpriteSlotFlags": 0x000400,
        "gSpriteTileGroupAllocated": 0x000500,
        "gSpriteTileUploadRuns": 0x000600,
        "gSpriteTileBufferOffset": 0x000E00,
        "gSpriteTileUploadQueueWordCount": 0x000E04,
        "gSpriteTileUploadBuffer": 0x001000,
    }.items():
        syms[name] = ext_base + offset
    lines = [
        "/* Generated by tools/gen_native_meta.py - absolute game memory symbols. */",
        "/* Work RAM lives at original 68000 addresses; ROM data is relocated. */",
    ]
    for n in sorted(syms):
        lines.append(f".globl {asm_prefix}{n}")
        lines.append(f".set {asm_prefix}{n}, 0x{syms[n]:08x}")
    (out / "native_symbols.S").write_text("\n".join(lines) + "\n")

    # ---- metadata ----
    field_table: list[tuple[int, int]] = []  # (width, flags=1 pointer)
    field_index: dict[tuple[int, int], int] = {}

    def intern_field(width: int, is_ptr: bool) -> int:
        key = (width, 1 if is_ptr else 0)
        if key not in field_index:
            field_index[key] = len(field_table)
            field_table.append(key)
        return field_index[key]

    def emit_unit_arrays(rev: str):
        us = sorted(units[rev], key=lambda u: int(u["address"], 16))
        entries = []
        meta = []
        for u in us:
            kind = unit_kind(u)
            p = u.get("params") or {}
            fields = p.get("fields") or []
            stride = 0
            fstart = 0
            fcount = 0
            prefix = 0
            if kind == "RECORDS":
                stride = sum(f["width"] for f in fields)
                if not stride or u["size"] % stride != 0:
                    raise SystemExit(f"record stride mismatch {u['name']}")
                # Intern fields in order, descriptors are (offset,width,flags).
                desc = []
                o = 0
                for f in fields:
                    w = f["width"]
                    isp = f.get("type") == "pointer"
                    fi = intern_field(w, isp)
                    desc.append((o, w, 1 if isp else 0, fi))
                    o += w
                # Field ordering is per-unit: append descriptors for this unit
                # into a separate descriptor table to keep offsets.
                meta.append((u, kind, stride, desc))
                entries.append((int(u["address"], 16), u["size"], kind, fstart, fcount, stride, 0))
            elif kind == "METASPRITE":
                if u["kind"] == "metasprite":
                    prefix = p.get("prefix_bytes", 4)
                    stride = p.get("sprite_stride", 10)
                else:
                    prefix = 0
                    stride = p.get("stride", 10)
                meta.append((u, kind, stride, prefix))
                entries.append((int(u["address"], 16), u["size"], kind, 0, 0, stride, prefix))
            elif kind == "POINTER_TABLE":
                entries.append((int(u["address"], 16), u["size"], kind, 0, 0, p.get("entry_width", 4), 0))
            elif kind == "PALETTE":
                entries.append((int(u["address"], 16), u["size"], kind, 0, 0, 2, 0))
            elif kind in ("VALUES16",):
                entries.append((int(u["address"], 16), u["size"], kind, 0, 0, 2, 0))
            elif kind in ("VALUES32",):
                entries.append((int(u["address"], 16), u["size"], kind, 0, 0, 4, 0))
            else:
                entries.append((int(u["address"], 16), u["size"], kind, 0, 0, 0, 0))
        return entries, meta

    # Simpler generic descriptor format for runtime:
    # unit: addr,size,kind,aux0,aux1,aux2,aux3
    # RECORDS: unit has desc_start/count into record field desc array; fields
    # described with absolute record offset, width, flags.
    unit_arrays_cpp = []
    record_desc_cpp = []
    for r in ("rev00", "rev02"):
        us = sorted(units[r], key=lambda u: int(u["address"], 16))
        entries = []
        rdesc = []
        for u in us:
            kind = unit_kind(u)
            p = u.get("params") or {}
            au0 = au1 = au2 = au3 = 0
            if kind == "RECORDS":
                fields = p.get("fields") or []
                stride = sum(f["width"] for f in fields)
                if not stride or u["size"] % stride != 0:
                    raise SystemExit(f"record stride mismatch {u['name']}")
                au0 = len(rdesc)
                au1 = len(fields)
                au2 = stride
                o = 0
                for f in fields:
                    w = f["width"]
                    isp = 1 if f.get("type") == "pointer" else 0
                    # offset within record, width, flags
                    rdesc.append((o, w, isp))
                    o += w

                def recdesc_list(desc):
                    return desc
                # store per unit inline below via rdesc
            elif kind == "METASPRITE":
                if u["kind"] == "metasprite":
                    au0 = p.get("prefix_bytes", 4)
                    au1 = p.get("sprite_stride", 10)
                else:
                    au0 = 0
                    au1 = p.get("stride", 10)
            elif kind == "POINTER_TABLE":
                au0 = p.get("entry_width", 4)
            elif kind in ("VALUES16", "PALETTE"):
                au0 = 2
            elif kind == "VALUES32":
                au0 = 4
            entries.append((int(u["address"], 16), u["size"], KINDS.index(kind), au0, au1, au2, au3))
        unit_arrays_cpp.append((r, entries))
        record_desc_cpp.append((r, rdesc))

    # Code targets table
    def emit_code_targets():
        cpp = []
        for r in ("rev00", "rev02"):
            for t in known_pointer_targets:
                cpp.append((target_addrs[r][t], t))
        return cpp

    # Canonical REV 00 -> REV 02 unit translation table (unit names match).
    u0 = sorted(units["rev00"], key=lambda u: int(u["address"], 16))
    u2 = sorted(units["rev02"], key=lambda u: int(u["address"], 16))
    idx2 = {u["name"]: i for i, u in enumerate(u2)}
    rev00_map = []
    for u in u0:
        if u["name"] not in idx2:
            raise SystemExit(f"rev00 unit {u['name']} missing in rev02")
        rev00_map.append(idx2[u["name"]])
    if len(set(rev00_map)) != len(rev00_map):
        raise SystemExit("rev00 unit mapping is not injective")

    # Write C header/source
    h = []
    h.append("/* Generated by tools/gen_native_meta.py - do not edit. */")
    h.append("#ifndef TJE_NATIVE_META_H")
    h.append("#define TJE_NATIVE_META_H")
    h.append("#include <stdint.h>")
    h.append(f"#define TJE_DATA_BASE 0x{data_base:08X}u")
    h.append(f"#define TJE_RAM_BASE 0x{ram_base:08X}u")
    h.append("enum {")
    for i, k in enumerate(KINDS):
        h.append(f"    TJE_UNIT_{k} = {i},")
    h.append("};")
    h.append("typedef struct {")
    h.append("    uint32_t addr;")
    h.append("    uint32_t size;")
    h.append("    uint8_t kind;")
    h.append("    uint8_t aux0, aux1;")
    h.append("    uint16_t aux2;")
    h.append("} TjeDataUnit;")
    h.append("typedef struct {")
    h.append("    uint8_t offset, width, is_pointer;")
    h.append("} TjeRecordField;")
    h.append("typedef struct {")
    h.append("    uint32_t orig_addr;")
    h.append("    void *host_ptr;")
    h.append("} TjeCodeSymbol;")
    h.append("typedef struct {")
    h.append("    const TjeDataUnit *units;")
    h.append("    uint32_t unit_count;")
    h.append("    const TjeRecordField *fields;")
    h.append("    uint32_t field_count;")
    h.append("    const TjeCodeSymbol *code;")
    h.append("    uint32_t code_count;")
    h.append("} TjeRevisionMeta;")
    h.append("extern TjeRevisionMeta tje_revision_meta[2];")
    h.append("extern const uint16_t tje_rev00_to_rev02[];")
    h.append("extern const uint32_t tje_rev00_to_rev02_count;")
    h.append("extern const unsigned char *const tje_rom_data_base;")
    h.append("void tje_native_meta_code_init(void);")
    h.append("#endif")
    (out / "native_meta.h").write_text("\n".join(h) + "\n")

    c = []
    c.append("/* Generated by tools/gen_native_meta.py - do not edit. */")
    c.append('#include "native_meta.h"')
    c.append("")
    for (r, entries) in unit_arrays_cpp:
        c.append(f"static const TjeDataUnit tje_units_{r}[] = {{")
        for (a, s, k, a0, a1, a2, a3) in entries:
            c.append(f"    {{ 0x{a:06X}u, {s}u, {k}, {a0}, {a1}, {a2} }},")
        c.append("};")
    for (r, desc) in record_desc_cpp:
        c.append(f"static const TjeRecordField tje_rfields_{r}[] = {{")
        for (o, w, isp) in desc:
            c.append(f"    {{ {o}, {w}, {isp} }},")
        if not desc:
            c.append("    { 0, 0, 0 },")
        c.append("};")
    c.append("")
    c.append("TjeRevisionMeta tje_revision_meta[2] = {")
    for idx, (r, desc) in enumerate(record_desc_cpp):
        c.append(f"    {{ tje_units_{r}, sizeof(tje_units_{r}) / sizeof(tje_units_{r}[0]), "
                 f"tje_rfields_{r}, {len(desc)}, 0, 0 }},")
    c.append("};")
    c.append("")
    # Code symbol table: extern declarations + table. The function addresses
    # are resolved by the linker; orig_addr maps the 68000 ROM address.
    targets = known_pointer_targets
    for t in targets:
        c.append(f"extern void {t}(void);")
    c.append("")
    c.append("static TjeCodeSymbol tje_code_symbols[2][%d];" % len(targets))
    c.append("const uint16_t tje_rev00_to_rev02[] = {")
    for i in range(0, len(rev00_map), 16):
        c.append("    " + ", ".join(str(x) for x in rev00_map[i:i+16]) + ",")
    c.append("};")
    c.append("const uint32_t tje_rev00_to_rev02_count = %d;" % len(rev00_map))
    c.append("const unsigned char *const tje_rom_data_base = (const unsigned char *)(uintptr_t)TJE_DATA_BASE;")
    c.append("void tje_native_meta_code_init(void) {")
    for ridx, r in enumerate(("rev00", "rev02")):
        for i, t in enumerate(targets):
            c.append(f"    tje_code_symbols[{ridx}][{i}].orig_addr = 0x{target_addrs[r][t]:06X}u;")
            c.append(f"    tje_code_symbols[{ridx}][{i}].host_ptr = (void *){t};")
    # patch runtime metadata code pointers
    c.append("    tje_revision_meta[0].code = tje_code_symbols[0];")
    c.append(f"    tje_revision_meta[0].code_count = {len(targets)};")
    c.append("    tje_revision_meta[1].code = tje_code_symbols[1];")
    c.append(f"    tje_revision_meta[1].code_count = {len(targets)};")
    c.append("}")
    (out / "native_meta.c").write_text("\n".join(c) + "\n")

    print(f"wrote {out}/native_symbols.S ({len(syms)} symbols)")
    print(f"wrote {out}/native_meta.c/.h")


def rom_path_for(*_):
    return ""


class RawRom:
    def __init__(self, p):
        self.p = p
    def read(self, *_):
        return b""


if __name__ == "__main__":
    main()
