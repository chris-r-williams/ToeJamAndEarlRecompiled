#!/usr/bin/env python3
"""Generate the ToeJam & Earl Recompiled text icon set.

Original procedural pixel art (no ROM assets), using bold pixel letters on a
funkadelic purple/gold badge:
  small icons  (16/24/32)  -> "TE"
  medium icons (48/64)     -> "T&E"
  large icons  (128/256/512) -> "TJ&E"
Outputs sized PNGs, a multi-image .ico with the same size-dependent art, and
an embedded 64x64 BMP header (medium art) for the SDL window icon.
"""
from __future__ import annotations
import struct
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"
SRC_H = ROOT / "src" / "tje_icon_data.h"

OUTLINE = (18, 8, 30, 255)
DEEP = (22, 12, 52, 255)
PURPLE = (52, 22, 104, 255)
VIOLET = (93, 39, 160, 255)
GOLD = (255, 204, 58, 255)
YELLOW = (255, 244, 156, 255)
CYAN = (70, 244, 226, 255)
PINK = (255, 92, 190, 255)
ORANGE = (255, 148, 54, 255)
WHITE = (255, 250, 244, 255)

# 5x7 pixel glyphs.
FONT = {
    "T": [
        "11111",
        "11111",
        "00100",
        "00100",
        "00100",
        "00100",
        "00100",
    ],
    "E": [
        "11111",
        "11111",
        "10000",
        "11110",
        "11110",
        "10000",
        "11111",
    ],
    "J": [
        "00111",
        "00001",
        "00001",
        "00001",
        "10001",
        "10001",
        "01110",
    ],
    "&": [
        "01100",
        "10010",
        "10010",
        "01100",
        "10101",
        "10010",
        "01101",
    ],
}
COLORS = {"T": CYAN, "J": GOLD, "&": PINK, "E": ORANGE}


def tier_for_size(size: int) -> str:
    if size <= 32:
        return "TE"
    if size <= 64:
        return "T&E"
    return "TJ&E"


def make_icon(size: int, text: str) -> Image.Image:
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    border = max(1, size // 32)
    radius = max(2, size // 5)

    # Badge.
    d.rounded_rectangle((0, 0, size - 1, size - 1), radius=radius, fill=DEEP, outline=OUTLINE, width=border)
    inner = border + max(1, size // 40)
    d.rounded_rectangle((inner, inner, size - 1 - inner, size - 1 - inner), radius=max(1, radius - 1),
                        fill=PURPLE, outline=GOLD, width=border)
    inset = inner + border
    d.rounded_rectangle((inset, inset, size - 1 - inset, size - 1 - inset),
                        radius=max(1, radius - 2), fill=(31, 17, 70, 255))
    # Subtle vertical purple glow bands inside the badge.
    if size >= 24:
        for y in range(inset + 1, size - inset - 1):
            t = (y - inset) / max(1, size - 2 * inset - 1)
            c = (int(31 + 25 * t), int(17 + 8 * t), int(70 + 40 * t), 255)
            if abs(y - (inset + 1)) > 1:
                d.line((inset + 1, y, size - inset - 2, y), fill=c)
    # A few pixel sparkles.
    if size >= 32:
        stars = [(0.17, 0.22, CYAN), (0.82, 0.18, GOLD), (0.12, 0.78, PINK),
                 (0.86, 0.76, CYAN), (0.50, 0.13, YELLOW)]
        for fx, fy, col in stars:
            x, y = int(size * fx), int(size * fy)
            d.point((x, y), fill=col)
            if size >= 96:
                d.rectangle((x - 1, y, x + 1, y), fill=col)
                d.rectangle((x, y - 1, x, y + 1), fill=col)
                d.point((x, y), fill=WHITE)

    # Lay out the pixel font.
    gap = 1
    text_w = sum(len(FONT[ch][0]) for ch in text) + gap * (len(text) - 1)
    text_h = 7
    margin = border + max(1, size // 40)
    avail = size - 2 * margin
    scale = max(1, min(avail // text_w, avail // text_h))
    # Allow the text to use the full badge interior on tight small sizes.
    if scale == 1 and size <= 24:
        avail2 = size - 2 * border
        scale = max(1, min(avail2 // text_w, avail2 // text_h))
    shadow_off = max(1, scale // 2) if size >= 32 else 0
    out_t = max(1, scale // 4)
    total_w = text_w * scale + shadow_off
    total_h = text_h * scale + shadow_off
    x0 = (size - total_w) // 2
    y0 = (size - total_h) // 2

    # Build pixel list first; shadow then outline then colored glyph pixels.
    cells = []
    cx = x0
    for ch in text:
        glyph = FONT[ch]
        for gy, row in enumerate(glyph):
            for gx, bit in enumerate(row):
                if bit == "1":
                    px = cx + gx * scale
                    py = y0 + gy * scale
                    cells.append((px, py, COLORS[ch]))
        cx += len(glyph[0]) * scale + gap * scale

    if shadow_off:
        for px, py, _ in cells:
            d.rectangle((px + shadow_off - out_t, py + shadow_off - out_t,
                         px + scale - 1 + shadow_off + out_t,
                         py + scale - 1 + shadow_off + out_t), fill=OUTLINE)
    for px, py, _ in cells:
        d.rectangle((px - out_t, py - out_t, px + scale - 1 + out_t,
                     py + scale - 1 + out_t), fill=OUTLINE)
    for px, py, col in cells:
        d.rectangle((px, py, px + scale - 1, py + scale - 1), fill=col)
        # Small highlight on the upper-left of large pixels.
        if scale >= 4:
            d.rectangle((px, py, px + max(1, scale // 3), py + max(1, scale // 4)), fill=WHITE)

    return img


def write_ico(path: Path, images: list[Image.Image]) -> None:
    """Write a multi-image ICO with PNG entries for 256 and BMP entries below."""
    entries = []
    payloads = []
    offset = 6 + 16 * len(images)
    for im in images:
        w, h = im.size
        if w >= 256:
            import io
            buf = io.BytesIO()
            im.save(buf, format="PNG")
            data = buf.getvalue()
        else:
            rgba = im.convert("RGBA")
            px = rgba.load()
            xor = bytearray()
            for y in range(h - 1, -1, -1):
                for x in range(w):
                    r, g, b, a = px[x, y]
                    xor.extend((b, g, r, a))
            mask_row = ((w + 31) // 32) * 4
            and_mask = bytes(mask_row * h)
            header = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0,
                                 len(xor) + len(and_mask), 0, 0, 0, 0)
            data = header + bytes(xor) + and_mask
        payloads.append(data)
        entries.append(struct.pack("<BBBBHHII", 0 if w >= 256 else w,
                                   0 if h >= 256 else h, 0, 0, 1, 32,
                                   len(data), offset))
        offset += len(data)
    out = bytearray(struct.pack("<HHH", 0, 1, len(images)))
    for e in entries:
        out.extend(e)
    for p in payloads:
        out.extend(p)
    path.write_bytes(out)


def main() -> None:
    ASSETS.mkdir(parents=True, exist_ok=True)
    # Per-size artwork: small TE, medium T&E, large TJ&E.
    images = {sz: make_icon(sz, tier_for_size(sz))
              for sz in (16, 24, 32, 48, 64, 128, 256, 512)}
    for sz, im in images.items():
        im.save(ASSETS / f"tje_icon_{sz}.png")
    images[256].save(ASSETS / "tje_icon.png")
    # ICO entries cover the desktop sizes with the size-dependent lettering.
    write_ico(ASSETS / "tje_icon.ico", [images[s] for s in (16, 24, 32, 48, 64, 128, 256)])

    # Embedded 64x64 BMP for SDL_SetWindowIcon (medium T&E artwork).
    bmp_path = ASSETS / "tje_icon_window.bmp"
    images[64].convert("RGB").save(bmp_path, format="BMP")
    bmp = bmp_path.read_bytes()
    lines = [
        "/* Generated by tools/make_icons.py (original TE / T&E / TJ&E icon set). */",
        "#ifndef TJE_ICON_DATA_H",
        "#define TJE_ICON_DATA_H",
        "#include <stddef.h>",
        "static const unsigned char tje_icon_bmp[] = {",
    ]
    for i in range(0, len(bmp), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in bmp[i:i + 16]) + ",")
    lines += ["};", "static const size_t tje_icon_bmp_size = sizeof(tje_icon_bmp);", "#endif"]
    SRC_H.write_text("\n".join(lines) + "\n")
    print(f"wrote text icon set to {ASSETS} and {SRC_H} ({len(bmp)}-byte embedded BMP)")


if __name__ == "__main__":
    main()
