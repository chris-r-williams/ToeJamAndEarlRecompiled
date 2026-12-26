#!/usr/bin/env python3
"""Prepare the decompiled game C sources for the native host build.

- Replaces absolute-address VDP/Z80/controller register accesses with calls into
  the native hardware layer (assignment forms and the few read forms).
- Rewrites original 68000 interrupt busy-waits into cooperative frame waits.
- Routes raw tile byte uploads to byte-order-aware helpers.
- Applies the few compiler-only / uninitialised-local fixes needed on the host.

The checked-in decompiled sources under src/native/game stay untouched; output
goes to the build directory.
"""
from __future__ import annotations

import argparse
import re
from pathlib import Path

ASSIGN_FUNCS = {
    "VDP_CONTROL_WORD": ("tje_hw_vdp_ctrl_word", ""),
    "VDP_COMMAND": ("tje_hw_vdp_cmd", ""),
    "VDP_DATA": ("tje_hw_vdp_data", ""),
    "Z80_RESET": ("tje_hw_z80_reset", ""),
    "Z80_BUS_REQUEST": ("tje_hw_z80_bus", ""),
    "CONTROL_1_DIRECTION": ("tje_hw_ctrl_dir", "1, "),
    "CONTROL_2_DIRECTION": ("tje_hw_ctrl_dir", "2, "),
    "CONTROL_1_DATA": ("tje_hw_ctrl_data_write", "1, "),
    "CONTROL_2_DATA": ("tje_hw_ctrl_data_write", "2, "),
}
READ_FUNCS = {
    "VDP_DATA": "tje_hw_vdp_data_read()",
    "Z80_RAM": "tje_hw_z80_ram()",
    "CONTROL_1_DATA": "tje_hw_ctrl_data_read(1)",
    "CONTROL_2_DATA": "tje_hw_ctrl_data_read(2)",
}
HW_TOKENS = set(ASSIGN_FUNCS) | set(READ_FUNCS)


def make_masks(src: str):
    """Return (code, comments/strings replaced by spaces) preserving indices."""
    out = list(src)
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            j = src.find("\n", i)
            if j < 0:
                j = n
            for k in range(i, j):
                out[k] = " "
            i = j
        elif c == "/" and i + 1 < n and src[i + 1] == "*":
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if out[k] != "\n":
                    out[k] = " "
            i = j
        elif c in ('"', "'"):
            q = c
            j = i + 1
            while j < n:
                if src[j] == "\\":
                    j += 2
                    continue
                if src[j] == q:
                    j += 1
                    break
                j += 1
            for k in range(i, j):
                if out[k] != "\n":
                    out[k] = " "
            i = j
        else:
            i += 1
    return "".join(out)


def transform_hw(src: str) -> str:
    # Repeatedly find assignments to hardware registers in code-only view and
    # replace the statement with a function call.
    while True:
        code = make_masks(src)
        m = None
        for tok in HW_TOKENS:
            pat = re.compile(r"\b" + tok + r"\b\s*=(?!=)")
            mm = pat.search(code)
            if mm and (m is None or mm.start() < m.start()):
                m = mm
        if not m:
            break
        tok = m.group(0).split("=")[0].strip()
        if tok not in ASSIGN_FUNCS:
            raise RuntimeError(f"read-only hardware token assigned: {tok}")
        i = m.start()
        j = m.end()
        depth = 0
        while j < len(code):
            ch = code[j]
            if ch in "([{":
                depth += 1
            elif ch in ")]}":
                depth -= 1
            elif ch == ";" and depth == 0:
                break
            j += 1
        if j >= len(code):
            raise RuntimeError(f"unterminated hardware assignment near {src[i:i+80]!r}")
        expr = src[m.end():j].strip()
        fn, prefix = ASSIGN_FUNCS[tok]
        src = src[:i] + f"{fn}({prefix}{expr});" + src[j + 1:]
    # Remaining tokens must be the known read forms.
    code = make_masks(src)
    for tok in sorted(HW_TOKENS, key=len, reverse=True):
        pat = re.compile(r"\b" + tok + r"\b")
        while True:
            code = make_masks(src)
            m = pat.search(code)
            if not m:
                break
            if tok not in READ_FUNCS:
                raise RuntimeError(f"unexpected remaining hardware token {tok}: {src[max(0,m.start()-80):m.start()+80]!r}")
            src = src[:m.start()] + READ_FUNCS[tok] + src[m.end():]
    # Sanity: no raw hardware tokens left in code.
    code = make_masks(src)
    for tok in ("VDP_CONTROL_WORD", "VDP_COMMAND", "VDP_DATA", "Z80_RESET",
                "Z80_BUS_REQUEST", "Z80_RAM", "CONTROL_1_DIRECTION",
                "CONTROL_2_DIRECTION", "CONTROL_1_DATA", "CONTROL_2_DATA"):
        if re.search(r"\b" + tok + r"\b", code):
            raise RuntimeError(f"leftover hardware token {tok}")
    return src


WAIT_PATTERNS = [
    (r"while\s*\(\s*gSpriteGraphicsUploadPending\s*\)\s*;",
     "while (gSpriteGraphicsUploadPending) tje_native_wait_frame();"),
    (r"while\s*\(\s*gCameraRowUploadPending\s*\[\s*camera\s*\]\s*\)\s*;",
     "while (gCameraRowUploadPending[camera]) tje_native_wait_frame();"),
    (r"while\s*\(\s*gCameraColumnUploadPending\s*\[\s*camera\s*\]\s*\)\s*;",
     "while (gCameraColumnUploadPending[camera]) tje_native_wait_frame();"),
    (r"while\s*\(\s*gCameraRowUploadPending\s*\[\s*camera\s*\]\s*\|\|\s*gCameraColumnUploadPending\s*\[\s*camera\s*\]\s*\)\s*;",
     "while (gCameraRowUploadPending[camera] || gCameraColumnUploadPending[camera]) tje_native_wait_frame();"),
    (r"while\s*\(\s*gInventoryRedrawPhase\s*\)\s*;",
     "while (gInventoryRedrawPhase) tje_native_wait_frame();"),
    (r"while\s*\(\s*gElevatorRideScrollVelocity\s*<\s*2048\s*\)\s*;",
     "while (gElevatorRideScrollVelocity < 2048) tje_native_wait_frame();"),
    (r"while\s*\(\s*gElevatorRideScrollVelocity\s*>\s*0\s*\)\s*;",
     "while (gElevatorRideScrollVelocity > 0) tje_native_wait_frame();"),
    (r"while\s*\(\s*gCurrentMusicSelection\s*!=\s*gRequestedMusicSelection\s*\)\s*;",
     "while (gCurrentMusicSelection != gRequestedMusicSelection) tje_native_wait_frame();"),
    (r"while\s*\(\s*gTerrainPriorityUpdatePending\s*\)\s*;",
     "while (gTerrainPriorityUpdatePending) tje_native_wait_frame();"),
    (r"while\s*\(\s*frame\s*==\s*gFrameCounter\s*\)\s*;",
     "while (frame == gFrameCounter) tje_native_wait_frame();"),
    (r"while\s*\(\s*time\s*==\s*gFrameCounter\s*\)\s*;",
     "tje_native_wait_frame();"),
    (r"while\s*\(\s*ReadMappedPlayerInput\s*\(\s*player_number\s*\)\s*&\s*INPUT_START\s*\)\s*;",
     "while (ReadMappedPlayerInput(player_number) & INPUT_START) tje_native_wait_frame();"),
    (r"while\s*\(\s*ReadMappedPlayerInput\s*\(\s*player_number\s*\)\s*&\s*\(\s*INPUT_START\s*\|\s*INPUT_BUTTON_A\s*\)\s*\)\s*;",
     "while (ReadMappedPlayerInput(player_number) & (INPUT_START | INPUT_BUTTON_A)) tje_native_wait_frame();"),
    (r"while\s*\(\s*\(\s*ReadMappedPlayerInput\s*\(\s*PLAYER_TOEJAM\s*\)\s*\|\s*ReadMappedPlayerInput\s*\(\s*PLAYER_EARL\s*\)\s*\)\s*&\s*INPUT_START\s*\)\s*;",
     "while ((ReadMappedPlayerInput(PLAYER_TOEJAM) | ReadMappedPlayerInput(PLAYER_EARL)) & INPUT_START) tje_native_wait_frame();"),
]


def patch_common(rel: str, src: str) -> str:
    for pat, rep in WAIT_PATTERNS:
        src = re.sub(pat, rep, src)

    if rel == "src/core/startup_and_main_loop.c":
        src = src.replace("    short frame;\n    unsigned short time;\n",
                          "    short frame = 0;\n    unsigned short time;\n", 1)
        old = ("void HandleVBlank()\n"
               "{\n"
               "    if (gVBlankFunc)\n"
               "        (*gVBlankFunc)();")
        new = ("void HandleVBlank()\n"
               "{\n"
               "    TjeNetplayHudTick();\n"
               "    if (gVBlankFunc)\n"
               "        (*gVBlankFunc)();")
        if old not in src:
            raise RuntimeError("HandleVBlank entry pattern not found")
        src = src.replace(old, new, 1)
        old = ("void UpdateScreenSplitMode(force)\n"
               "char force;\n"
               "{\n"
               "    short handled, distance_y, distance_x;\n"
               "    if (force) {")
        new = ("void UpdateScreenSplitMode(force)\n"
               "char force;\n"
               "{\n"
               "    short handled, distance_y, distance_x;\n"
               "    if (tje_hw_netplay_solo_view() &&\n"
               "        gPlayerLives[PLAYER_TOEJAM] >= 0 && gPlayer2Lives >= 0 &&\n"
               "        gPlayer1MapLevel < LEVEL_FINAL && gPlayer2MapLevel < LEVEL_FINAL) {\n"
               "        if (!gSplitScreenEnabled || force)\n"
               "            EnterSplitScreen(0);\n"
               "        return;\n"
               "    }\n"
               "    if (force) {")
        if old not in src:
            raise RuntimeError("UpdateScreenSplitMode entry pattern not found")
        src = src.replace(old, new, 1)
        old = "        while (time == gFrameCounter)\n            GetRandomNumber();"
        new = ("        while (time == gFrameCounter) {\n"
               "            GetRandomNumber();\n"
               "            tje_native_wait_frame();\n"
               "        }")
        if old not in src:
            raise RuntimeError("main loop wait pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/camera/split_screen_wipe.c":
        old = ("    WaitForNextVBlank(1);\n"
               "    LinkPlayerSpritesForSplitWipe();\n")
        new = ("    WaitForNextVBlank(1);\n"
               "    if (tje_hw_side_by_side_split()) {\n"
               "        short side_steps;\n"
               "        LinkPlayerSpritesForSplitWipe();\n"
               "        side_steps = (short)((tje_hw_split_view_width() + 7) / 8);\n"
               "        for (step = 0; step < side_steps; ++step) {\n"
               "            TjeSetSideSplitWipeInset((int)(step + 1) * 8);\n"
               "            WaitForNextVBlank(1);\n"
               "        }\n"
               "        TjeSetSideSplitWipeInset(0);\n"
               "        SelectSpriteChainStart(1);\n"
               "        tje_hw_vdp_ctrl_word(0x9200);\n"
               "        return;\n"
               "    }\n"
               "    LinkPlayerSpritesForSplitWipe();\n")
        if old not in src:
            raise RuntimeError("split wipe entry pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/camera/split_views.c":
        old = ("    primary_target_x = (long)(gCamera1PendingX + 160);\n"
               "    primary_target_x *= 64;\n"
               "    primary_target_y = (long)((gCamera1PendingY + 56) +\n"
               "        gPlayerInfo[PLAYER_TOEJAM].height_pixels / 2 + gPlayerInfo[PLAYER_TOEJAM].height / 2);\n"
               "    primary_target_y *= 64;\n"
               "    secondary_target_x = (long)(gCamera1PendingX + 160);\n"
               "    secondary_target_x *= 64;\n"
               "    secondary_target_y = (long)((gCamera1PendingY + 168) +\n"
               "        gPlayerInfo[PLAYER_EARL].height_pixels / 2 + gPlayerInfo[PLAYER_EARL].height / 2);\n"
               "    secondary_target_y *= 64;\n")
        new = ("    if (tje_hw_side_by_side_split()) {\n"
               "        primary_target_x = (long)(gCamera1PendingX + tje_hw_split_transition_center_x(PLAYER_TOEJAM));\n"
               "        primary_target_x *= 64;\n"
               "        primary_target_y = (long)((gCamera1PendingY + 112) +\n"
               "            gPlayerInfo[PLAYER_TOEJAM].height_pixels / 2 + gPlayerInfo[PLAYER_TOEJAM].height / 2);\n"
               "        primary_target_y *= 64;\n"
               "        secondary_target_x = (long)(gCamera1PendingX + tje_hw_split_transition_center_x(PLAYER_EARL));\n"
               "        secondary_target_x *= 64;\n"
               "        secondary_target_y = (long)((gCamera1PendingY + 112) +\n"
               "            gPlayerInfo[PLAYER_EARL].height_pixels / 2 + gPlayerInfo[PLAYER_EARL].height / 2);\n"
               "        secondary_target_y *= 64;\n"
               "    } else {\n"
               "        primary_target_x = (long)(gCamera1PendingX + 160);\n"
               "        primary_target_x *= 64;\n"
               "        primary_target_y = (long)((gCamera1PendingY + 56) +\n"
               "            gPlayerInfo[PLAYER_TOEJAM].height_pixels / 2 + gPlayerInfo[PLAYER_TOEJAM].height / 2);\n"
               "        primary_target_y *= 64;\n"
               "        secondary_target_x = (long)(gCamera1PendingX + 160);\n"
               "        secondary_target_x *= 64;\n"
               "        secondary_target_y = (long)((gCamera1PendingY + 168) +\n"
               "            gPlayerInfo[PLAYER_EARL].height_pixels / 2 + gPlayerInfo[PLAYER_EARL].height / 2);\n"
               "        secondary_target_y *= 64;\n"
               "    }\n")
        if old not in src:
            raise RuntimeError("split view target pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/ui/inventory.c":
        side_helpers = r"""/* Side-by-side narrow inventory window helpers. The window is 27 tile
 * columns by 15 tile rows (216x120 virtual pixels); the native renderer maps
 * that panel into each player's own half of the split screen (scaled
 * horizontally for 4:3) so it never covers the other player's viewport. */
int TjeSideInventoryActive()
{
    return gSplitScreenEnabled && tje_hw_side_by_side_split();
}

short TjeSideWindowBaseRow(player)
short player;
{
    return player ? 16 : 0;
}

short TjeSideWindowScreenY(player)
short player;
{
    return player ? 104 : 0;
}

long TjeSideWindowCmd(row, column)
short row, column;
{
    return VRAM_WRITE(0xD000L + ((long)row << 7) + ((long)column << 1));
}

unsigned short TjeSideTemplateTile(row, col)
short row, col;
{
    unsigned short tile = FontBackgroundByteMap[row][col];
    if (tile & BYTEMAP_HORIZONTAL_FLIP)
        tile |= VDP_TILE_HORIZONTAL_FLIP;
    if (tile & BYTEMAP_VERTICAL_FLIP)
        tile |= VDP_TILE_VERTICAL_FLIP;
    tile &= BYTEMAP_FLIP_CLEAR_MASK;
    return tile + 0x8580;
}

short TjeSideInventorySlot(player)
short player;
{
    return gPlayerInventoryScrollRow[player] + gPlayerInventorySelectionRow[player];
}

short TjeSideTextTileCount(char *text)
{
    short count = 0;
    while (*text) {
        switch (*text++) {
        case 2:
        case 5:
            count += 3;
            break;
        case 3:
        case 4:
        case 6:
            count += 2;
            break;
        default:
            count += 1;
            break;
        }
    }
    return count;
}

short TjeSideDecimalDigits(short value)
{
    short digits = 1;
    if (value < 0)
        value = -value;
    while (value >= 10) {
        value /= 10;
        ++digits;
    }
    return digits;
}

void TjeSideDrawBackground(player)
short player;
{
    short r, c, src, base;
    unsigned short tile;

    base = TjeSideWindowBaseRow(player);
    for (r = 0; r < 15; ++r) {
        for (c = 0; c < 27; ++c) {
            tile = 0x8580;
            if (r == 0) {
                if (c == 26)
                    tile = TjeSideTemplateTile(0, 39);
                else
                    tile = TjeSideTemplateTile(0, c);
            } else if (r == 10) {
                if (c == 0)
                    src = 0;
                else if (c == 26)
                    src = 39;
                else
                    src = c;
                tile = TjeSideTemplateTile(10, src);
            } else if (r == 14) {
                if (c == 0)
                    src = 0;
                else if (c == 26)
                    src = 39;
                else
                    src = c;
                tile = TjeSideTemplateTile(26, src);
            } else if (c == 0) {
                tile = TjeSideTemplateTile(r, 0);
            } else if (c == 26) {
                tile = TjeSideTemplateTile(r, 39);
            } else if (r >= 11 && c == 9) {
                tile = TjeSideTemplateTile(r, 9);
            }
            if (r == 11) {
                if (player == 0 && c >= 12 && c <= 18)
                    tile = TjeSideTemplateTile(11, c);
                else if (player == 1 && c >= 13 && c <= 18)
                    tile = TjeSideTemplateTile(24, c);
            }
            if (r == 12 && c >= 1 && c <= 5)
                tile = TjeSideTemplateTile(12, c);
            tje_hw_vdp_cmd(TjeSideWindowCmd(base + r, c));
            tje_hw_vdp_data(tile);
        }
    }
}

void TjeSideDrawRank(player_number)
short player_number;
{
    short base = TjeSideWindowBaseRow(player_number);
    short i, start, tiles;
    char *text;

    if (player_number == PLAYER_TOEJAM)
        text = RankCharsTable[gPlayerRank[PLAYER_TOEJAM]];
    else
        text = RankCharsTable[gPlayer2Rank];
    tiles = TjeSideTextTileCount(text);
    start = 26 - tiles;
    if (start < 19)
        start = 19;
    tje_hw_vdp_cmd(TjeSideWindowCmd(base + 11, 19));
    for (i = 0; i < 7; ++i)
        tje_hw_vdp_data(0x8580);
    tje_hw_vdp_cmd(TjeSideWindowCmd(base + 11, start));
    TextWriteStringTiles(text);
}

void TjeSideDrawPoints(player_number)
short player_number;
{
    short base = TjeSideWindowBaseRow(player_number);
    short i, digits, label_col;
    short points;

    if (player_number == PLAYER_TOEJAM)
        points = gPlayerPoints[PLAYER_TOEJAM];
    else
        points = gPlayerPoints[PLAYER_EARL];
    digits = TjeSideDecimalDigits(points);
    tje_hw_vdp_cmd(TjeSideWindowCmd(base + 13, 1));
    for (i = 0; i < 8; ++i)
        tje_hw_vdp_data(0x8580);
    tje_hw_vdp_cmd(TjeSideWindowCmd(base + 13, 1));
    TextWriteDecimalTiles(points);
    if (digits <= 3) {
        label_col = (digits == 1) ? 3 : 4;
        tje_hw_vdp_cmd(TjeSideWindowCmd(base + 13, label_col));
        for (i = 0; i < 5; ++i)
            tje_hw_vdp_data(TjeSideTemplateTile(12, 34 + i));
    }
}
"""
        side_banner_helper = r"""void TjeSideDrawActionBanner(player_number, menu, already_blanked)
short player_number, menu, already_blanked;
{
    short row, column, width, start, base_row;
    unsigned short tile, base_tile;
    unsigned char *map;

    if (menu == INVENTORY_BANNER_OPEN) {
        map = &InventoryCompactMapA[0][0];
        width = 13;
        base_tile = 0x8233;
    } else if (menu == INVENTORY_BANNER_DROP) {
        map = &InventoryCompactMapB[0][0];
        width = 13;
        base_tile = 0xe24e;
    } else if (menu == INVENTORY_BANNER_MAIL_ORDER) {
        map = &InventoryCompactMapC[0][0];
        width = 11;
        base_tile = 0x8267;
    } else {
        map = &InventoryCompactMapD[0][0];
        width = 22;
        base_tile = 0xc1cd;
    }
    base_row = TjeSideWindowBaseRow(player_number) + 1;
    if (!already_blanked) {
        WaitForVBlankWithGraphicsPaused();
        DisableBlankingGraphics();
    }
    for (row = 0; row < 3; ++row) {
        tje_hw_vdp_cmd(TjeSideWindowCmd(base_row + row, 1));
        for (column = 1; column < 26; ++column)
            tje_hw_vdp_data(0x8580);
    }
    start = (27 - width) / 2;
    for (row = 0; row < 3; ++row) {
        tje_hw_vdp_cmd(TjeSideWindowCmd(base_row + row, start));
        for (column = 0; column < width; ++column) {
            tile = map[row * width + column];
            if (tile & BYTEMAP_HORIZONTAL_FLIP)
                tile |= VDP_TILE_HORIZONTAL_FLIP;
            tile &= ~(BYTEMAP_HORIZONTAL_FLIP | BYTEMAP_VERTICAL_FLIP);
            tje_hw_vdp_data(base_tile + tile);
        }
    }
    if (!already_blanked)
        EnableBlankingGraphics();
}

"""
        marker = "/* Select black or dark blue for the text background colour. */"
        if marker not in src:
            raise RuntimeError("inventory helper marker not found")
        src = src.replace(marker, side_helpers + "\n" + marker, 1)
        marker = "/* Draw one of four compact inventory banners and remember its selection. */"
        if marker not in src:
            raise RuntimeError("inventory banner marker not found")
        src = src.replace(marker, side_banner_helper + marker, 1)
        old = "    if (gInventoryRedrawPhase >= INVENTORY_REDRAW_BACKGROUND_LOWER) {\n        if (!gInventoryRedrawPlayer) {"
        new = ("    if (gInventoryRedrawPhase >= INVENTORY_REDRAW_BACKGROUND_LOWER) {\n"
               "        if (TjeSideInventoryActive()) {\n"
               "            if (gInventoryRedrawPhase == INVENTORY_REDRAW_BACKGROUND_UPPER)\n"
               "                TjeSideDrawBackground(gInventoryRedrawPlayer);\n"
               "        } else {\n"
               "        if (!gInventoryRedrawPlayer) {")
        if old not in src:
            raise RuntimeError("inventory background start pattern not found")
        src = src.replace(old, new, 1)
        old = "    } else if (gInventoryRedrawPhase == INVENTORY_REDRAW_STATS) {"
        new = "        }\n    } else if (gInventoryRedrawPhase == INVENTORY_REDRAW_STATS) {"
        if old not in src:
            raise RuntimeError("inventory background end pattern not found")
        src = src.replace(old, new, 1)
        old = ("    if (gSplitScreenEnabled) {\n"
               "        EntityClearViewportSprites(viewport);\n"
               "        player->behavior_flags |= ENTITY_PLAYER_SUPPRESSED;\n"
               "        player->frame_duration = 0;\n"
               "    }")
        new = ("    if (gSplitScreenEnabled && !tje_hw_side_by_side_split()) {\n"
               "        EntityClearViewportSprites(viewport);\n"
               "        player->behavior_flags |= ENTITY_PLAYER_SUPPRESSED;\n"
               "        player->frame_duration = 0;\n"
               "    }")
        if old not in src:
            raise RuntimeError("inventory split-screen enter pattern not found")
        src = src.replace(old, new, 1)
        old = ("void InventorySetCameraSuspension(suspend)\n"
               "int suspend;\n"
               "{\n")
        new = ("void InventorySetCameraSuspension(suspend)\n"
               "int suspend;\n"
               "{\n"
               "    if (tje_hw_side_by_side_split())\n"
               "        return;\n")
        if old not in src:
            raise RuntimeError("inventory camera suspension pattern not found")
        src = src.replace(old, new, 1)
        old = "    while (gInventoryRedrawPhase) {\n        if (!gPlayerInventoryOpen[player_number] && gInventoryRedrawPhase <= INVENTORY_REDRAW_STATS)"
        new = "    while (gInventoryRedrawPhase) {\n        tje_native_wait_frame();\n        if (!gPlayerInventoryOpen[player_number] && gInventoryRedrawPhase <= INVENTORY_REDRAW_STATS)"
        if old not in src:
            raise RuntimeError("inventory redraw loop pattern not found")
        src = src.replace(old, new, 1)
        # Raw byte buffer upload for animated font banks.
        old = "        DmaCopyWordsToVram(gTextFontBuffers[gTextFontBank], 0xb680, 944);"
        new = "        TjeDmaRawToVram(gTextFontBuffers[gTextFontBank], 0xb680, 944);"
        if old not in src:
            raise RuntimeError("inventory font DMA pattern not found")
        src = src.replace(old, new, 1)
        # Side-by-side window layout branches.
        old = ("    short column = 6;\n"
               "    if (player_number == PLAYER_TOEJAM) {\n"
               "        tje_hw_vdp_cmd(0x56000003L + (column << 17));")
        new = ("    short column = 6;\n"
               "    if (TjeSideInventoryActive()) {\n"
               "        short row = TjeSideWindowBaseRow(player_number) + 12;\n"
               "        tje_hw_vdp_cmd(TjeSideWindowCmd(row, 6));\n"
               "        if (player_number == PLAYER_TOEJAM) {\n"
               "            if (gPlayerBucks[PLAYER_TOEJAM] < 100)\n"
               "                tje_hw_vdp_data(0x85b4);\n"
               "            TextWriteDecimalTiles(gPlayerBucks[PLAYER_TOEJAM]);\n"
               "            if (gPlayerBucks[PLAYER_TOEJAM] < 10)\n"
               "                tje_hw_vdp_data(0x85b4);\n"
               "        } else {\n"
               "            if (gPlayerBucks[PLAYER_EARL] < 100)\n"
               "                tje_hw_vdp_data(0x85b4);\n"
               "            TextWriteDecimalTiles(gPlayerBucks[PLAYER_EARL]);\n"
               "            if (gPlayerBucks[PLAYER_EARL] < 10)\n"
               "                tje_hw_vdp_data(0x85b4);\n"
               "        }\n"
               "        return;\n"
               "    }\n"
               "    if (player_number == PLAYER_TOEJAM) {\n"
               "        tje_hw_vdp_cmd(0x56000003L + (column << 17));")
        if old not in src:
            raise RuntimeError("inventory bucks pattern not found")
        src = src.replace(old, new, 1)

        old = ("void InventoryDrawPlayerStats(player_number)\n"
               "short player_number;\n"
               "{\n"
               "    short column = 32;\n"
               "    InventoryDrawBucks(player_number);")
        new = ("void InventoryDrawPlayerStats(player_number)\n"
               "short player_number;\n"
               "{\n"
               "    short column = 32;\n"
               "    if (TjeSideInventoryActive()) {\n"
               "        TjeSideDrawRank(player_number);\n"
               "        InventoryDrawBucks(player_number);\n"
               "        TjeSideDrawPoints(player_number);\n"
               "        return;\n"
               "    }\n"
               "    InventoryDrawBucks(player_number);")
        if old not in src:
            raise RuntimeError("inventory stats pattern not found")
        src = src.replace(old, new, 1)

        old = ("    char exhausted = 0;\n"
               "    struct object_state *selector;\n\n"
               "    if (gPlayerInventoryOpen[player_number] != INVENTORY_MAIL_ORDER) {")
        new = ("    char exhausted = 0;\n"
               "    struct object_state *selector;\n\n"
               "    if (TjeSideInventoryActive()) {\n"
               "        if (gPlayerInventoryOpen[player_number] != INVENTORY_MAIL_ORDER) {\n"
               "            while (gPlayerInventory[player_number][TjeSideInventorySlot(player_number)] == PRESENT_NONE) {\n"
               "                if (gPlayerInventorySelectionRow[player_number] == 0) {\n"
               "                    exhausted = 1;\n"
               "                    break;\n"
               "                }\n"
               "                --gPlayerInventorySelectionRow[player_number];\n"
               "            }\n"
               "        }\n"
               "        if (player_number == PLAYER_TOEJAM)\n"
               "            selector = &gPlayer1InventorySelectorEntity;\n"
               "        else\n"
               "            selector = &gPlayer2InventorySelectorEntity;\n"
               "        if (!exhausted) {\n"
               "            selector->x = 7;\n"
               "            selector->y = gPlayerInventorySelectionRow[player_number] * 16 + 63 + TjeSideWindowScreenY(player_number);\n"
               "            selector->behavior_flags &= ~ENTITY_HIDDEN;\n"
               "        } else\n"
               "            selector->behavior_flags |= ENTITY_HIDDEN;\n"
               "        return;\n"
               "    }\n"
               "    if (gPlayerInventoryOpen[player_number] != INVENTORY_MAIL_ORDER) {")
        if old not in src:
            raise RuntimeError("inventory selector pattern not found")
        src = src.replace(old, new, 1)

        # Dynamic selection index: one present wide is scrollRow + selectionRow.
        old = ("    slot = (gPlayerInventoryScrollRow[player] + gPlayerInventorySelectionRow[player]) * 2 +\n"
               "           gPlayerInventorySelectionColumn[player];")
        new = ("    slot = TjeSideInventoryActive() ? TjeSideInventorySlot(player) :\n"
               "           (gPlayerInventoryScrollRow[player] + gPlayerInventorySelectionRow[player]) * 2 +\n"
               "           gPlayerInventorySelectionColumn[player];")
        if src.count(old) != 4:
            raise RuntimeError(f"inventory selection slot patterns found {src.count(old)}")
        src = src.replace(old, new)

        # Inventory movement: one column, taller scroll range and no left/right toggle in side mode.
        old = ("                } else if (gPlayerProcessedInput[player_number] & INPUT_DOWN) {\n"
               "                    if (gPlayerInventorySelectionRow[player_number] < 2)\n"
               "                        ++gPlayerInventorySelectionRow[player_number];\n"
               "                    else if (gPlayerInventoryOpen[player_number] != INVENTORY_MAIL_ORDER &&\n"
               "                             gPlayerInventoryScrollRow[player_number] < 5 &&\n"
               "                             gPlayerInventory[player_number][(gPlayerInventoryScrollRow[player_number] + 3) * 2] != PRESENT_NONE) {\n"
               "                        ++gPlayerInventoryScrollRow[player_number];\n"
               "                        InventoryRefreshContentsAndWait(player_number);\n"
               "                    }\n"
               "                } else if (gPlayerInventoryOpen[player_number] != INVENTORY_MAIL_ORDER)\n"
               "                    gPlayerInventorySelectionColumn[player_number] ^= 1;")
        new = ("                } else if (gPlayerProcessedInput[player_number] & INPUT_DOWN) {\n"
               "                    if (gPlayerInventorySelectionRow[player_number] < 2)\n"
               "                        ++gPlayerInventorySelectionRow[player_number];\n"
               "                    else if (gPlayerInventoryOpen[player_number] != INVENTORY_MAIL_ORDER) {\n"
               "                        if (TjeSideInventoryActive()) {\n"
               "                            if (gPlayerInventoryScrollRow[player_number] < 13 &&\n"
               "                                gPlayerInventory[player_number][gPlayerInventoryScrollRow[player_number] + 3] != PRESENT_NONE) {\n"
               "                                ++gPlayerInventoryScrollRow[player_number];\n"
               "                                InventoryRefreshContentsAndWait(player_number);\n"
               "                            }\n"
               "                        } else if (gPlayerInventoryScrollRow[player_number] < 5 &&\n"
               "                                   gPlayerInventory[player_number][(gPlayerInventoryScrollRow[player_number] + 3) * 2] != PRESENT_NONE) {\n"
               "                            ++gPlayerInventoryScrollRow[player_number];\n"
               "                            InventoryRefreshContentsAndWait(player_number);\n"
               "                        }\n"
               "                    }\n"
               "                } else if (gPlayerInventoryOpen[player_number] != INVENTORY_MAIL_ORDER &&\n"
               "                           !TjeSideInventoryActive())\n"
               "                    gPlayerInventorySelectionColumn[player_number] ^= 1;")
        if old not in src:
            raise RuntimeError("inventory movement pattern not found")
        src = src.replace(old, new, 1)

        # Side-by-side present list: one present wide, 3 visible rows, scrolls one slot at a time.
        old = ("    short row, column, base_row, character;\n"
               "    char present_number, present_sprite, *name;\n"
               "    struct object_state *object;\n\n"
               "    if (player_number == PLAYER_TOEJAM) {\n"
               "        base_row = 5;\n"
               "        object = gPlayer1InventoryItemEntities;")
        new = ("    short row, column, base_row, character;\n"
               "    char present_number, present_sprite, *name;\n"
               "    struct object_state *object;\n\n"
               "    if (TjeSideInventoryActive()) {\n"
               "        short screen_y_base = TjeSideWindowScreenY(player_number);\n"
               "        short base_tile_row = TjeSideWindowBaseRow(player_number) + 5;\n"
               "        object = player_number == PLAYER_TOEJAM ? gPlayer1InventoryItemEntities : gPlayer2InventoryItemEntities;\n"
               "        for (row = 0; row < 3; ++row) {\n"
               "            struct object_state *item = &object[row];\n"
               "            present_number = gPlayerInventory[player_number][gPlayerInventoryScrollRow[player_number] + row];\n"
               "            if (present_number != PRESENT_NONE) {\n"
               "                present_sprite = gPresentInfo[present_number].appearance;\n"
               "                item->frames = &PresentSpriteTable[present_sprite];\n"
               "                item->sprite_ready = 0;\n"
               "                item->y = (row * 2 + 6) * 8 + screen_y_base;\n"
               "                item->x = 21;\n"
               "                item->behavior_flags &= ~ENTITY_HIDDEN;\n"
               "                item->frame = 0;\n"
               "            }\n"
               "            if (!gInventoryLabelsSuppressed) {\n"
               "                tje_hw_vdp_cmd(TjeSideWindowCmd(base_tile_row + row * 2, 5));\n"
               "                if (present_number != PRESENT_NONE) {\n"
               "                    if (gPresentInfo[present_number].identified) {\n"
               "                        if (present_number == PRESENT_TOGETHERNESS && gPlayerLives[player_number ^ 1] < 0)\n"
               "                            name = InventoryCharsUnFall;\n"
               "                        else\n"
               "                            name = InventoryCharsTable[present_number];\n"
               "                        for (character = 0; character < 13; ++character)\n"
               "                            tje_hw_vdp_data(0x85b4 + *name++);\n"
               "                    } else {\n"
               "                        for (character = 0; character < 5; ++character)\n"
               "                            tje_hw_vdp_data(0x85b4 + (char)((gCachedRandomValues[\n"
               "                                gRandomCacheIndex == 58 ? (gRandomCacheIndex = 0) : ++gRandomCacheIndex] & 3) + 27));\n"
               "                        for (; character < 13; ++character)\n"
               "                            tje_hw_vdp_data(0x85b4);\n"
               "                    }\n"
               "                } else {\n"
               "                    item->behavior_flags |= ENTITY_HIDDEN;\n"
               "                    TextWriteStringTiles(\"             \");\n"
               "                }\n"
               "            } else if (present_number == PRESENT_NONE)\n"
               "                item->behavior_flags |= ENTITY_HIDDEN;\n"
               "        }\n"
               "        for (row = 3; row < 6; ++row)\n"
               "            object[row].behavior_flags |= ENTITY_HIDDEN;\n"
               "        return;\n"
               "    }\n"
               "    if (player_number == PLAYER_TOEJAM) {\n"
               "        base_row = 5;\n"
               "        object = gPlayer1InventoryItemEntities;")
        if src.count(old) != 1:
            raise RuntimeError(f"load presents pattern count {src.count(old)}")
        src = src.replace(old, new, 1)

        # Side-by-side mail order: same one-column rows, price fits beside the name.
        old = ("    short row, base_row;\n"
               "    char present_number, present_sprite;\n"
               "    struct object_state *object;\n\n"
               "    if (player_number == PLAYER_TOEJAM) {\n"
               "        base_row = 5;\n"
               "        object = gPlayer1InventoryItemEntities;")
        new = ("    short row, base_row;\n"
               "    char present_number, present_sprite;\n"
               "    struct object_state *object;\n\n"
               "    if (TjeSideInventoryActive()) {\n"
               "        short column;\n"
               "        short screen_y_base = TjeSideWindowScreenY(player_number);\n"
               "        short base_tile_row = TjeSideWindowBaseRow(player_number) + 5;\n"
               "        object = player_number == PLAYER_TOEJAM ? gPlayer1InventoryItemEntities : gPlayer2InventoryItemEntities;\n"
               "        for (row = 0; row < 3; ++row) {\n"
               "            struct object_state *item = &object[row];\n"
               "            present_number = gPlayerMailboxItems[player_number][row];\n"
               "            present_sprite = gPresentInfo[present_number].appearance;\n"
               "            item->frames = &PresentSpriteTable[present_sprite];\n"
               "            item->sprite_ready = 0;\n"
               "            item->y = (row * 2 + 6) * 8 + screen_y_base;\n"
               "            item->x = 21;\n"
               "            item->behavior_flags &= ~ENTITY_HIDDEN;\n"
               "            item->frame = 0;\n"
               "            if (!gInventoryLabelsSuppressed) {\n"
               "                tje_hw_vdp_cmd(TjeSideWindowCmd(base_tile_row + row * 2, 5));\n"
               "                for (column = 0; column < 21; ++column)\n"
               "                    tje_hw_vdp_data(0x8580);\n"
               "                tje_hw_vdp_cmd(TjeSideWindowCmd(base_tile_row + row * 2, 5));\n"
               "                if (gPresentInfo[present_number].identified) {\n"
               "                    if (present_number == PRESENT_TOGETHERNESS && gPlayerLives[player_number ^ 1] < 0)\n"
               "                        TextWriteStringTiles(\"un-fall .....\");\n"
               "                    else\n"
               "                        TextWriteStringTiles(InventoryNameStringTable[present_number]);\n"
               "                } else\n"
               "                    TextWriteStringTiles(\"????? .......\");\n"
               "                tje_hw_vdp_cmd(TjeSideWindowCmd(base_tile_row + row * 2, 19));\n"
               "                TextWriteDecimalTiles(gPlayerMailboxPrices[player_number][row]);\n"
               "            }\n"
               "        }\n"
               "        for (row = 3; row < 6; ++row)\n"
               "            object[row].behavior_flags |= ENTITY_HIDDEN;\n"
               "        return;\n"
               "    }\n"
               "    if (player_number == PLAYER_TOEJAM) {\n"
               "        base_row = 5;\n"
               "        object = gPlayer1InventoryItemEntities;")
        if old not in src:
            raise RuntimeError("mail order pattern not found")
        src = src.replace(old, new, 1)

        # Banner side path.
        old = ("    short row, column, base_row, character;\n"
               "    unsigned short tile;\n\n"
               "    base_row = player_number == PLAYER_TOEJAM ? 1 : 14;")
        new = ("    short row, column, base_row, character;\n"
               "    unsigned short tile;\n\n"
               "    if (TjeSideInventoryActive()) {\n"
               "        TjeSideDrawActionBanner(player_number, menu, already_blanked);\n"
               "        gInventoryBannerMode[player_number] = menu;\n"
               "        return;\n"
               "    }\n"
               "    base_row = player_number == PLAYER_TOEJAM ? 1 : 14;")
        if old not in src:
            raise RuntimeError("banner function pattern not found")
        src = src.replace(old, new, 1)

        old = ("void RandomizePresents(player_number)\n"
               "int player_number;\n"
               "{\n"
               "    short frame, close_other = 0;\n\n"
               "    SetupPresentIdentities();")
        new = ("void RandomizePresents(player_number)\n"
               "int player_number;\n"
               "{\n"
               "    short frame, close_other = 0;\n\n"
               "    TjeNetplayModalPush();\n"
               "    SetupPresentIdentities();")
        if old not in src:
            raise RuntimeError("randomizer entry pattern not found")
        src = src.replace(old, new, 1)
        old = ("    if (close_other)\n"
               "        ToggleInventory(player_number ^ 1);\n"
               "}")
        new = ("    if (close_other)\n"
               "        ToggleInventory(player_number ^ 1);\n"
               "    TjeNetplayModalPop();\n"
               "}")
        if old not in src:
            raise RuntimeError("randomizer exit pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/sprites/load_sprites.c":
        old = "        DmaCopyWordsToVram(tile_source, gSpriteTileUploadRuns[queue_index] << 5, word_count);"
        new = "        TjeDmaSpriteTilesToVram(tile_source, gSpriteTileUploadRuns[queue_index] << 5, word_count);"
        if old not in src:
            raise RuntimeError("sprite upload DMA pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/ui/hud.c":
        old = ("        DmaCopyWordsToVram(\n"
               "            &gSpriteTileUploadBuffer[(int)gSpriteTileBufferOffset],\n"
               "            tile_number << 5, HUD_HEALTH_BAR_TILES * (VDP_TILE_BYTES / 2));")
        new = ("        TjeDmaRawToVram(\n"
               "            &gSpriteTileUploadBuffer[(int)gSpriteTileBufferOffset],\n"
               "            tile_number << 5, HUD_HEALTH_BAR_TILES * (VDP_TILE_BYTES / 2));")
        if old not in src:
            raise RuntimeError("hud raw tile DMA pattern not found")
        src = src.replace(old, new, 1)
        src = src.replace('#include "ui_calls.h"',
                          '#include "ui_calls.h"\nextern int TjeSideInventoryActive();', 1)
        old = ("    } else {\n"
               "        sprite_number = HUD_SPRITE_EARL_LEVEL_UNITS;\n"
               "        tens_digit = gEarlLevel / 10;\n"
               "    }\n"
               "    if (gPlayerLives[player_number] < 0) {")
        new = ("    } else {\n"
               "        sprite_number = HUD_SPRITE_EARL_LEVEL_UNITS;\n"
               "        tens_digit = gEarlLevel / 10;\n"
               "    }\n"
               "    if (TjeSideInventoryActive() && gPlayerInventoryOpen[player_number]) {\n"
               "        gHardwareSpriteTable[sprite_number].y = 1;\n"
               "        gHardwareSpriteTable[sprite_number + 1].y = 1;\n"
               "        return;\n"
               "    }\n"
               "    if (gPlayerLives[player_number] < 0) {")
        if old not in src:
            raise RuntimeError("hud level side pattern not found")
        src = src.replace(old, new, 1)
        # Netplay solo view uses the combined shared-screen HUD while the
        # underlying two-player simulation stays in split-screen mode.
        old = "    if (!gSplitScreenEnabled && !gPlayerInventoryOpen[PLAYER_TOEJAM] && !gPlayerInventoryOpen[PLAYER_EARL]) {"
        new = "    if ((!gSplitScreenEnabled || tje_hw_netplay_solo_hud()) && !gPlayerInventoryOpen[PLAYER_TOEJAM] && !gPlayerInventoryOpen[PLAYER_EARL]) {"
        if old not in src:
            raise RuntimeError("HUD shared branch pattern not found")
        src = src.replace(old, new, 1)
        old = "else if (gSplitScreenEnabled || gPlayerInventoryOpen[player_number ^ 1]) {"
        new = "else if ((gSplitScreenEnabled && !tje_hw_netplay_solo_hud()) || gPlayerInventoryOpen[player_number ^ 1]) {"
        if src.count(old) != 3:
            raise RuntimeError("HUD split layout conditions not found")
        src = src.replace(old, new)
        old = "else if (gSplitScreenEnabled || gPlayerInventoryOpen[player ^ 1]) {"
        new = "else if ((gSplitScreenEnabled && !tje_hw_netplay_solo_hud()) || gPlayerInventoryOpen[player ^ 1]) {"
        if old not in src:
            raise RuntimeError("HUD lives layout condition not found")
        src = src.replace(old, new, 1)
        old = "        if (!gSplitScreenEnabled)\n            gHudRedrawPending = 1;"
        new = "        if (!gSplitScreenEnabled || tje_hw_netplay_solo_hud())\n            gHudRedrawPending = 1;"
        if old not in src:
            raise RuntimeError("HUD promotion redraw condition not found")
        src = src.replace(old, new, 1)

    if rel == "src/map/map_drawing_and_controller.c":
        old = ("void DrawGameMap(player)\n"
               "short player;\n"
               "{\n"
               "    struct hardware_sprite sprites[HARDWARE_SPRITE_COUNT];\n"
               "    short map_number, buttons;\n\n"
               "    map_number = 0;")
        new = ("void DrawGameMap(player)\n"
               "short player;\n"
               "{\n"
               "    struct hardware_sprite sprites[HARDWARE_SPRITE_COUNT];\n"
               "    short map_number, buttons;\n\n"
               "    TjeNetplayModalPush();\n"
               "    map_number = 0;")
        if old not in src:
            raise RuntimeError("map screen entry pattern not found")
        src = src.replace(old, new, 1)
        tail_old = ("    } else\n"
                    "        ShowShipPieces(-1, player);\n"
                    "    gMode2RegSoftcopy |= 0x40;\n"
                    "    tje_hw_vdp_ctrl_word(VDP_MODE2_REGISTER | gMode2RegSoftcopy);\n"
                    "    EnableBlankingGraphics();\n"
                    "}")
        tail_new = ("    } else\n"
                    "        ShowShipPieces(-1, player);\n"
                    "    gMode2RegSoftcopy |= 0x40;\n"
                    "    tje_hw_vdp_ctrl_word(VDP_MODE2_REGISTER | gMode2RegSoftcopy);\n"
                    "    EnableBlankingGraphics();\n"
                    "    TjeNetplayModalPop();\n"
                    "}")
        if tail_old not in src:
            raise RuntimeError("map screen exit pattern not found")
        src = src.replace(tail_old, tail_new, 1)
        old = ("    while (!((buttons = ReadMappedPlayerInput(player)) & INPUT_ACTION_MASK))\n"
               "        DrawMapCharacters(sprites);")
        new = ("    while (!((buttons = ReadMappedPlayerInput(player)) & INPUT_ACTION_MASK)) {\n"
               "        DrawMapCharacters(sprites);\n"
               "        tje_native_wait_frame();\n"
               "    }")
        if old not in src:
            raise RuntimeError("map input loop pattern not found")
        src = src.replace(old, new, 1)
        old = ("                tje_hw_vdp_cmd(VDP_WRITE_VRAM_BASE + (((tile << 5) & 0x3fff) << 16) + (((tile << 5) & 0xc000) >> 14));\n"
               "                MoveDataToVRAM(ToejamMapIcon, 16);")
        new = "                TjeUploadSpriteRawWordsToTile(ToejamMapIcon, (unsigned int)tile, 16);"
        if old not in src:
            raise RuntimeError("map toejam icon upload pattern not found")
        src = src.replace(old, new, 1)
        old = ("                tje_hw_vdp_cmd(VDP_WRITE_VRAM_BASE + (((tile << 5) & 0x3fff) << 16) + (((tile << 5) & 0xc000) >> 14));\n"
               "                MoveDataToVRAM(EarlMapIcon, 16);")
        new = "                TjeUploadSpriteRawWordsToTile(EarlMapIcon, (unsigned int)tile, 16);"
        if old not in src:
            raise RuntimeError("map earl icon upload pattern not found")
        src = src.replace(old, new, 1)
        old = ("        tje_hw_vdp_cmd(VDP_WRITE_VRAM_BASE + (((tile << 5) & 0x3fff) << 16) + (((tile << 5) & 0xc000) >> 14));\n"
               "        MoveDataToVRAM(ShipPieceMapIcon, 64);")
        new = "        TjeUploadSpriteRawWordsToTile(ShipPieceMapIcon, (unsigned int)tile, 64);"
        if old not in src:
            raise RuntimeError("map ship piece icon upload pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/map/elevator_icon.c":
        old = ("        tje_hw_vdp_cmd(VDP_WRITE_VRAM_BASE + (((tile << 5) & 0x3fff) << 16) +\n"
               "                      (((tile << 5) & 0xc000) >> 14));\n"
               "        MoveDataToVRAM(ElevatorMapIcon, 16);")
        new = "        TjeUploadSpriteRawWordsToTile(ElevatorMapIcon, (unsigned int)tile, 16);"
        if old not in src:
            raise RuntimeError("elevator map icon upload pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/sprites/hide_player_sprites.c":
        # Direct SAT writes beyond the legacy 80-record VRAM area must also
        # update the native SAT shadow used by the expanded renderer.
        old = "        tje_hw_vdp_data(1);"
        new = "        tje_hw_vdp_data(1);\n        TjeSetShadowSpriteY((int)sprite_number, 1);"
        if old not in src:
            raise RuntimeError("hide player sprite SAT write pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/ui/pause.c":
        # Both pause input polling loops are frame-driven on real hardware via VBlank.
        src = src.replace("    for (;;) {\n        if (!reset_selected",
                          "    for (;;) {\n        tje_native_wait_frame();\n        if (!reset_selected", 1)
        src = src.replace("        for (;;) {\n            first_input =",
                          "        for (;;) {\n            tje_native_wait_frame();\n            first_input =", 1)
        # In netplay single-view mode keep the gameplay view frame active and
        # draw the pause box in both viewport sprite chains (centered using the
        # primary camera in entity_sprite_rendering.c) instead of falling back
        # to the split-screen layout.
        old = ("        if (gSplitScreenEnabled) {\n"
               "            if (player_number == PLAYER_TOEJAM)\n"
               "                object->height = 168;\n"
               "            else {\n"
               "                object->height = 168;\n"
               "                object->level = gPlayer2MapLevel;\n"
               "                object->x = gCamera2PendingX + 160;\n"
               "                object->y = gCamera2PendingY + 225;\n"
               "                viewport = VIEWPORT_SECONDARY;\n"
               "                viewport_mask = ENTITY_SECONDARY_VIEW;\n"
               "            }\n"
               "        } else\n"
               "            object->height = 112;")
        new = ("        if (gSplitScreenEnabled && !tje_hw_netplay_full_view()) {\n"
               "            if (player_number == PLAYER_TOEJAM)\n"
               "                object->height = 168;\n"
               "            else {\n"
               "                object->height = 168;\n"
               "                object->level = gPlayer2MapLevel;\n"
               "                object->x = gCamera2PendingX + 160;\n"
               "                object->y = gCamera2PendingY + 225;\n"
               "                viewport = VIEWPORT_SECONDARY;\n"
               "                viewport_mask = ENTITY_SECONDARY_VIEW;\n"
               "            }\n"
               "        } else if (gSplitScreenEnabled) {\n"
               "            object->height = 168;\n"
               "            object->behavior_flags |= 0x02;\n"
               "        } else\n"
               "            object->height = 112;")
        if old not in src:
            raise RuntimeError("pause setup pattern not found")
        src = src.replace(old, new, 1)
        old = ("        AllocateEntityViewportSprites(object, viewport);\n"
               "        while (!(object->draw_flags & viewport_mask)) {\n"
               "            EntityReleaseOneByPriority();\n"
               "            AllocateEntityViewportSprites(object, viewport);\n"
               "        }")
        new = ("        AllocateEntityViewportSprites(object, viewport);\n"
               "        while (!(object->draw_flags & viewport_mask)) {\n"
               "            EntityReleaseOneByPriority();\n"
               "            AllocateEntityViewportSprites(object, viewport);\n"
               "        }\n"
               "        if (object->behavior_flags & 0x02) {\n"
               "            AllocateEntityViewportSprites(object, VIEWPORT_SECONDARY);\n"
               "            while (!(object->draw_flags & ENTITY_SECONDARY_VIEW)) {\n"
               "                EntityReleaseOneByPriority();\n"
               "                AllocateEntityViewportSprites(object, VIEWPORT_SECONDARY);\n"
               "            }\n"
               "        }")
        if old not in src:
            raise RuntimeError("pause sprite allocation pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/ship/ship_screen_and_collection.c":
        old = ("void ShowShipPieces(selected_piece, player_number)\n"
               "short selected_piece, player_number;\n"
               "{\n"
               "    unsigned short base_tile = 129;\n"
               "    short sprite_number = 0;\n"
               "    short ship_number, tile_offset, part_number;\n"
               "    short pass;\n"
               "    struct render_frame **frames;\n"
               "    struct hardware_sprite sprites[50];\n"
               "    struct render_piece *part;\n"
               "    char (*levels)[10];\n"
               "    struct render_frame *frame;\n"
               "    char format;\n"
               "    short tiles;\n"
               "    char sprite_size;\n\n"
               "    levels = &gShipPieceLevelAssignments;")
        new = ("void ShowShipPieces(selected_piece, player_number)\n"
               "short selected_piece, player_number;\n"
               "{\n"
               "    unsigned short base_tile = 129;\n"
               "    short sprite_number = 0;\n"
               "    short ship_number, tile_offset, part_number;\n"
               "    short pass;\n"
               "    struct render_frame **frames;\n"
               "    struct hardware_sprite sprites[50];\n"
               "    struct render_piece *part;\n"
               "    char (*levels)[10];\n"
               "    struct render_frame *frame;\n"
               "    char format;\n"
               "    short tiles;\n"
               "    char sprite_size;\n\n"
               "    TjeNetplayModalPush();\n"
               "    levels = &gShipPieceLevelAssignments;")
        if old not in src:
            raise RuntimeError("ship screen entry pattern not found")
        src = src.replace(old, new, 1)
        old = ("    } else\n"
               "        PlayShipCompletionSequence(player_number);\n"
               "}")
        new = ("    } else\n"
               "        PlayShipCompletionSequence(player_number);\n"
               "    TjeNetplayModalPop();\n"
               "}")
        if old not in src:
            raise RuntimeError("ship screen exit pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/sprites/entity_visibility.c":
        old = ("    short relative_x, relative_y, viewport_height, viewport_width;\n\n"
               "    viewport_height = 112;\n"
               "    viewport_width = 320;")
        new = ("    short relative_x, relative_y, viewport_height, viewport_width, extra_x;\n\n"
               "    viewport_height = 112;\n"
               "    viewport_width = 320;\n"
               "    extra_x = tje_hw_widescreen_active() ? 56 : 0;")
        if old not in src:
            raise RuntimeError("widescreen entity visibility setup not found")
        src = src.replace(old, new, 1)
        old = ("    if (entity->width + relative_x >= 0 &&\n"
               "        viewport_width >= relative_x - entity->width &&")
        new = ("    if (entity->width + relative_x + extra_x >= 0 &&\n"
               "        viewport_width + extra_x >= relative_x - entity->width &&")
        if old not in src:
            raise RuntimeError("widescreen entity visibility bounds not found")
        src = src.replace(old, new, 1)
        old = ("    if (entity->width + relative_x + extra_x >= 0 &&\n"
               "        viewport_width + extra_x >= relative_x - entity->width &&\n"
               "        relative_y + 10 > 0 &&")
        new = ("    if (gSplitScreenEnabled && (tje_hw_side_by_side_split() || tje_hw_netplay_full_view())) {\n"
               "        relative_y += 56;\n"
               "        viewport_height = 224;\n"
               "    }\n"
               "    if (entity->width + relative_x + extra_x >= 0 &&\n"
               "        viewport_width + extra_x >= relative_x - entity->width &&\n"
               "        relative_y + 10 > 0 &&")
        if old not in src:
            raise RuntimeError("side-by-side entity visibility setup not found")
        src = src.replace(old, new, 1)
        old = ("    if (viewport == VIEWPORT_PRIMARY) {\n"
               "        if (gPlayerInventoryOpen[PLAYER_TOEJAM] || entity->level != gPlayer1MapLevel)\n"
               "            return 0;")
        new = ("    if (viewport == VIEWPORT_PRIMARY) {\n"
               "        if ((gPlayerInventoryOpen[PLAYER_TOEJAM] && !(gSplitScreenEnabled && tje_hw_side_by_side_split())) || entity->level != gPlayer1MapLevel)\n"
               "            return 0;")
        if old not in src:
            raise RuntimeError("inventory primary visibility pattern not found")
        src = src.replace(old, new, 1)
        old = ("            if (gPlayer2InventoryOpen || entity->level != gPlayer2MapLevel)\n"
               "                return 0;")
        new = ("            if ((gPlayer2InventoryOpen && !(gSplitScreenEnabled && tje_hw_side_by_side_split())) || entity->level != gPlayer2MapLevel)\n"
               "                return 0;")
        if old not in src:
            raise RuntimeError("inventory secondary visibility pattern not found")
        src = src.replace(old, new, 1)
        # Solo netplay full-screen views show both player characters in either
        # player's viewport; normal split-screen keeps each player confined to
        # its own viewport chain.
        old = ("            if (entity_number == PLAYER_TOEJAM && (entity->draw_flags & ENTITY_SECONDARY_VIEW))\n"
               "                ReleaseEntityViewportSprites(entity, VIEWPORT_SECONDARY);\n"
               "            if (entity_number != PLAYER_EARL || !(entity->draw_flags & ENTITY_SECONDARY_VIEW)) {")
        new = ("            if (!tje_hw_netplay_full_view() && entity_number == PLAYER_TOEJAM && (entity->draw_flags & ENTITY_SECONDARY_VIEW))\n"
               "                ReleaseEntityViewportSprites(entity, VIEWPORT_SECONDARY);\n"
               "            if (tje_hw_netplay_full_view() || entity_number != PLAYER_EARL || !(entity->draw_flags & ENTITY_SECONDARY_VIEW)) {")
        if old not in src:
            raise RuntimeError("primary viewport player exclusion pattern not found")
        src = src.replace(old, new, 1)
        old = ("            if (entity_number == PLAYER_EARL && (entity->draw_flags & ENTITY_PRIMARY_VIEW))\n"
               "                ReleaseEntityViewportSprites(entity, VIEWPORT_PRIMARY);\n"
               "            if (entity_number != PLAYER_TOEJAM || !(entity->draw_flags & ENTITY_PRIMARY_VIEW)) {")
        new = ("            if (!tje_hw_netplay_full_view() && entity_number == PLAYER_EARL && (entity->draw_flags & ENTITY_PRIMARY_VIEW))\n"
               "                ReleaseEntityViewportSprites(entity, VIEWPORT_PRIMARY);\n"
               "            if (tje_hw_netplay_full_view() || entity_number != PLAYER_TOEJAM || !(entity->draw_flags & ENTITY_PRIMARY_VIEW)) {")
        if old not in src:
            raise RuntimeError("secondary viewport player exclusion pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/presents/item_updates.c":
        old = ("    short item_number, first_x, first_y, second_x, second_y;\n"
               "    struct level_item *item;\n\n"
               "    for (item_number = 0; item_number < count; ++item_number) {")
        new = ("    short item_number, first_x, first_y, second_x, second_y, extra_x, side_y;\n"
               "    struct level_item *item;\n\n"
               "    extra_x = tje_hw_widescreen_active() ? 56 : 0;\n"
               "    for (item_number = 0; item_number < count; ++item_number) {")
        if old not in src:
            raise RuntimeError("widescreen item visibility setup not found")
        src = src.replace(old, new, 1)
        old = ("              first_x + 20 > 0 && first_x < 340 && first_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && first_y < 244) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && first_y < 288))) ||")
        new = ("              first_x + 20 + extra_x > 0 && first_x < 340 + extra_x && first_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && first_y < 244) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && first_y < 288))) ||")
        if old not in src:
            raise RuntimeError("widescreen item visibility primary bounds not found")
        src = src.replace(old, new, 1)
        old = ("              second_x + 20 > 0 && second_x < 340 && second_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && second_y < 132) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && second_y < 176))))) {")
        new = ("              second_x + 20 + extra_x > 0 && second_x < 340 + extra_x && second_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && second_y < 132) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && second_y < 176))))) {")
        if old not in src:
            raise RuntimeError("widescreen item visibility secondary bounds not found")
        src = src.replace(old, new, 1)
        old = ("        second_y = item->y - gCamera2PendingY;\n"
               "        if (item->kind != ITEM_UNUSED &&\n")
        new = ("        second_y = item->y - gCamera2PendingY;\n"
               "        side_y = (gSplitScreenEnabled && (tje_hw_side_by_side_split() || tje_hw_netplay_full_view())) ? 56 : 0;\n"
               "        if (item->kind != ITEM_UNUSED &&\n")
        if old not in src:
            raise RuntimeError("side-by-side item visibility setup not found")
        src = src.replace(old, new, 1)
        old = ("              first_x + 20 + extra_x > 0 && first_x < 340 + extra_x && first_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && first_y < 244) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && first_y < 288))) ||")
        new = ("              first_x + 20 + extra_x > 0 && first_x < 340 + extra_x && first_y + side_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && first_y + side_y < 244) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && first_y + side_y < 288))) ||")
        if old not in src:
            raise RuntimeError("side-by-side item visibility primary bounds not found")
        src = src.replace(old, new, 1)
        old = ("              second_x + 20 + extra_x > 0 && second_x < 340 + extra_x && second_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && second_y < 132) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && second_y < 176))))) {")
        new = ("              second_x + 20 + extra_x > 0 && second_x < 340 + extra_x && second_y + side_y + 20 > 0 &&\n"
               "              ((item->kind < ITEM_LARGE_BASE && second_y + side_y < (side_y ? 244 : 132)) ||\n"
               "               (item->kind >= ITEM_LARGE_BASE && second_y + side_y < (side_y ? 288 : 176)))))) {")
        if old not in src:
            raise RuntimeError("side-by-side item visibility secondary bounds not found")
        src = src.replace(old, new, 1)

    if rel == "src/presents/telephone.c":
        old = ("    short player_number, screen_x, screen_y;\n"
               "    short earl_screen_x, earl_screen_y;\n\n"
               "    telephone = &gTelephoneStates[telephone_number];")
        new = ("    short player_number, screen_x, screen_y;\n"
               "    short earl_screen_x, earl_screen_y, extra_x, side_y;\n\n"
               "    extra_x = tje_hw_widescreen_active() ? 56 : 0;\n"
               "    telephone = &gTelephoneStates[telephone_number];")
        if old not in src:
            raise RuntimeError("widescreen telephone setup not found")
        src = src.replace(old, new, 1)
        old = ("    if ((telephone->level == gPlayer1MapLevel && screen_x + 20 > 0 &&\n"
               "         screen_x < 340 && screen_y + 20 > 0 && screen_y < 244) ||\n"
               "        (telephone->level == gPlayer2MapLevel && gSplitScreenEnabled &&\n"
               "         earl_screen_x + 20 > 0 && earl_screen_x < 340 &&\n"
               "         earl_screen_y + 20 > 0 && earl_screen_y < 132)) {")
        new = ("    if ((telephone->level == gPlayer1MapLevel && screen_x + 20 + extra_x > 0 &&\n"
               "         screen_x < 340 + extra_x && screen_y + 20 > 0 && screen_y < 244) ||\n"
               "        (telephone->level == gPlayer2MapLevel && gSplitScreenEnabled &&\n"
               "         earl_screen_x + 20 + extra_x > 0 && earl_screen_x < 340 + extra_x &&\n"
               "         earl_screen_y + 20 > 0 && earl_screen_y < 132)) {")
        if old not in src:
            raise RuntimeError("widescreen telephone visibility bounds not found")
        src = src.replace(old, new, 1)
        old = ("    earl_screen_y = telephone->y - gCamera2PendingY;\n"
               "    if ((telephone->level == gPlayer1MapLevel && screen_x + 20 + extra_x > 0 &&\n"
               "         screen_x < 340 + extra_x && screen_y + 20 > 0 && screen_y < 244) ||\n"
               "        (telephone->level == gPlayer2MapLevel && gSplitScreenEnabled &&\n"
               "         earl_screen_x + 20 + extra_x > 0 && earl_screen_x < 340 + extra_x &&\n"
               "         earl_screen_y + 20 > 0 && earl_screen_y < 132)) {")
        new = ("    earl_screen_y = telephone->y - gCamera2PendingY;\n"
               "    side_y = (gSplitScreenEnabled && (tje_hw_side_by_side_split() || tje_hw_netplay_full_view())) ? 56 : 0;\n"
               "    if ((telephone->level == gPlayer1MapLevel && screen_x + 20 + extra_x > 0 &&\n"
               "         screen_x < 340 + extra_x && screen_y + side_y + 20 > 0 && screen_y + side_y < 244) ||\n"
               "        (telephone->level == gPlayer2MapLevel && gSplitScreenEnabled &&\n"
               "         earl_screen_x + 20 + extra_x > 0 && earl_screen_x < 340 + extra_x &&\n"
               "         earl_screen_y + side_y + 20 > 0 && earl_screen_y + side_y < (side_y ? 244 : 132))) {")
        if old not in src:
            raise RuntimeError("side-by-side telephone visibility setup not found")
        src = src.replace(old, new, 1)

    if rel == "src/sprites/entity_sprite_rendering.c":
        # Unpositioned cutscene parts are allocated ACTIVE with NULL sequence
        # and frames; the 68000 read address 0 (ROM vectors) harmlessly, but
        # the host must not dereference NULL. Skip them until positioned.
        old = "            IsSpeechBubbleEntity(entity_number) || (!entity->frame_duration && entity->sprite_ready))\n            continue;"
        new = "            IsSpeechBubbleEntity(entity_number) || (!entity->frame_duration && entity->sprite_ready) ||\n            !entity->sequence || !entity->frames)\n            continue;"
        if old not in src:
            raise RuntimeError("UpdateAndQueueEntitySprites skip condition not found")
        src = src.replace(old, new, 1)
        old = "    short primary_sprites[54], secondary_sprites[54];"
        new = "    short primary_sprites[VIEWPORT_SPRITE_SLOT_COUNT], secondary_sprites[VIEWPORT_SPRITE_SLOT_COUNT];"
        if old not in src:
            raise RuntimeError("viewport sprite link arrays pattern not found")
        src = src.replace(old, new, 1)
        old = ("    SortEntitiesForSpriteDraw();\n"
               "    PositionEntitySprites(gEntityDrawListHead);\n"
               "    if (gPlayerInventoryOpen[PLAYER_TOEJAM] || gPlayerInventoryOpen[PLAYER_EARL]) {\n"
               "        PositionEntitySprites(gInventoryDrawListHead);\n"
               "        InventorySetCameraSuspension(0);\n"
               "    }\n")
        new = ("    SortEntitiesForSpriteDraw();\n"
               "    PositionEntitySprites(gEntityDrawListHead);\n"
               "    if (gPlayerInventoryOpen[PLAYER_TOEJAM] || gPlayerInventoryOpen[PLAYER_EARL]) {\n"
               "        if (tje_hw_side_by_side_split()) {\n"
               "            short saved_cam1_x = gCamera1PendingX;\n"
               "            short saved_cam1_y = gCamera1PendingY;\n"
               "            short saved_cam2_x = gCamera2PendingX;\n"
               "            short saved_cam2_y = gCamera2PendingY;\n"
               "            if (gPlayerInventoryOpen[PLAYER_TOEJAM]) {\n"
               "                gCamera1PendingX = 0;\n"
               "                gCamera1PendingY = 0;\n"
               "            }\n"
               "            if (gPlayerInventoryOpen[PLAYER_EARL]) {\n"
               "                gCamera2PendingX = 0;\n"
               "                gCamera2PendingY = 112;\n"
               "            }\n"
               "            PositionEntitySprites(gInventoryDrawListHead);\n"
               "            gCamera1PendingX = saved_cam1_x;\n"
               "            gCamera1PendingY = saved_cam1_y;\n"
               "            gCamera2PendingX = saved_cam2_x;\n"
               "            gCamera2PendingY = saved_cam2_y;\n"
               "        } else {\n"
               "            PositionEntitySprites(gInventoryDrawListHead);\n"
               "            InventorySetCameraSuspension(0);\n"
               "        }\n"
               "    }\n")
        if old not in src:
            raise RuntimeError("inventory sprite positioning pattern not found")
        src = src.replace(old, new, 1)
        # Netplay solo pause boxes share one entity across both viewports and
        # stay centered in each peer's local view relative to the primary camera.
        old = ("        if (entity->draw_flags & ENTITY_SECONDARY_VIEW) {\n"
               "            screen_x = entity->x + 128 - gCamera2PendingX;\n"
               "            screen_y = entity->y + 240 - gCamera2PendingY;")
        new = ("        if (entity->draw_flags & ENTITY_SECONDARY_VIEW) {\n"
               "            if (entity->behavior_flags & 0x02) {\n"
               "                screen_x = entity->x + 128 - gCamera1PendingX;\n"
               "                screen_y = entity->y + 240 - gCamera1PendingY;\n"
               "            } else {\n"
               "                screen_x = entity->x + 128 - gCamera2PendingX;\n"
               "                screen_y = entity->y + 240 - gCamera2PendingY;\n"
               "            }")
        if old not in src:
            raise RuntimeError("secondary sprite position pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/cutscenes/sega_logo.c":
        # Widescreen Sega logo: enter from the right edge and leave past the
        # left margin; keep the original 4:3 path when widescreen is inactive.
        old = "    gSegaPaletteUploadPending = 0;\n    gSegaVBlankSpriteUpdatesEnabled = 0;\n    gVBlankFunc = SegaLogoVBlank;"
        new = "    tje_hw_set_scene_widescreen(1);\n    gSegaPaletteUploadPending = 0;\n    gSegaVBlankSpriteUpdatesEnabled = 0;\n    gVBlankFunc = SegaLogoVBlank;"
        if old not in src:
            raise RuntimeError("sega logo widescreen start pattern not found")
        src = src.replace(old, new, 1)
        old = "        character_x = 280;\n        character_y = 150;"
        new = "        character_x = tje_hw_scene_widescreen_enabled() ? 384 : 280;\n        character_y = 150;"
        if old not in src:
            raise RuntimeError("sega logo ship start pattern not found")
        src = src.replace(old, new, 1)
        old = "        while (character_x > -50) {"
        new = "        while (character_x > (tje_hw_scene_widescreen_enabled() ? -84 : -50)) {"
        if old not in src:
            raise RuntimeError("sega logo ship end pattern not found")
        src = src.replace(old, new, 1)
        old = "    gVBlankFunc = 0;\n}"
        new = "    gVBlankFunc = 0;\n    tje_hw_set_scene_widescreen(0);\n}"
        if old not in src:
            raise RuntimeError("sega logo widescreen end pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/cutscenes/title_and_transition.c":
        old = "    short random_word;\n    WaitForNextVBlank(1);"
        new = "    short random_word;\n    tje_hw_set_scene_widescreen(3);\n    WaitForNextVBlank(1);"
        if old not in src:
            raise RuntimeError("title widescreen start pattern not found")
        src = src.replace(old, new, 1)
        old = "    VDP_CONTROL_WORD = VDP_MODE2_REGISTER | gMode2RegSoftcopy;\n    return start_pressed;\n}"
        new = "    tje_hw_vdp_ctrl_word(VDP_MODE2_REGISTER | gMode2RegSoftcopy);\n    tje_hw_set_scene_widescreen(0);\n    return start_pressed;\n}"
        # The earlier hardware transform has already rewritten the control write;
        # match either the transformed or original spelling.
        if old in src:
            src = src.replace(old, new, 1)
        else:
            old2 = "    VDP_CONTROL_WORD = VDP_MODE2_REGISTER | gMode2RegSoftcopy;\n    return start_pressed;\n}"
            # fall back is handled by transformed pattern below
            old_t = "    tje_hw_vdp_ctrl_word(VDP_MODE2_REGISTER | gMode2RegSoftcopy);\n    return start_pressed;\n}"
            new_t = "    tje_hw_vdp_ctrl_word(VDP_MODE2_REGISTER | gMode2RegSoftcopy);\n    tje_hw_set_scene_widescreen(0);\n    return start_pressed;\n}"
            if old_t not in src:
                raise RuntimeError("title widescreen end pattern not found")
            src = src.replace(old_t, new_t, 1)

    if rel == "src/cutscenes/intro.c":
        old = "    short interrupted;\n\n    gRequestedMusicSelection = MUSIC_SCENE_DEFAULT;"
        new = "    short interrupted;\n\n    tje_hw_set_scene_widescreen(2);\n    gRequestedMusicSelection = MUSIC_SCENE_DEFAULT;"
        if old not in src:
            raise RuntimeError("intro widescreen start pattern not found")
        src = src.replace(old, new, 1)
        old = "    tje_hw_vdp_data(gCamera1PendingX);\n    return interrupted;\n}"
        new = "    tje_hw_vdp_data(gCamera1PendingX);\n    tje_hw_set_scene_widescreen(0);\n    return interrupted;\n}"
        if old not in src:
            raise RuntimeError("intro widescreen end pattern not found")
        src = src.replace(old, new, 1)
        # Crash-screen widescreen background: repeat the packed 20x14 blocks
        # through the right-hand margin (columns 40..63).
        old = ("    JamOutDrawPackedBackgroundBlock(20, 14);\n"
               "    WaitForNextVBlank(1);")
        new = ("    JamOutDrawPackedBackgroundBlock(20, 14);\n"
               "    if (tje_hw_scene_widescreen_enabled()) {\n"
               "        JamOutDrawPackedBackgroundBlock(40, 0);\n"
               "        JamOutDrawPackedBackgroundBlock(60, 0);\n"
               "        JamOutDrawPackedBackgroundBlock(40, 14);\n"
               "        JamOutDrawPackedBackgroundBlock(60, 14);\n"
               "    }\n"
               "    WaitForNextVBlank(1);")
        if old not in src:
            raise RuntimeError("intro crash widescreen pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/ui/main_menu.c":
        # Widescreen menu scenes: full-width starfield plus window border
        # extension for the Who / What / Jam Out / controller menus.
        old = ("    struct menu_item *selected;\n\n"
               "    WaitForNextVBlank(1);")
        new = ("    struct menu_item *selected;\n\n"
               "    tje_hw_set_scene_widescreen(5);\n"
               "    WaitForNextVBlank(1);")
        if old not in src:
            raise RuntimeError("menu widescreen start pattern not found")
        src = src.replace(old, new, 1)
        old = ("    tje_hw_vdp_ctrl_word(0x9100);\n"
               "    tje_hw_vdp_ctrl_word(0x9200);\n"
               "    return selected->selection;\n"
               "}")
        new = ("    tje_hw_vdp_ctrl_word(0x9100);\n"
               "    tje_hw_vdp_ctrl_word(0x9200);\n"
               "    tje_hw_set_scene_widescreen(0);\n"
               "    return selected->selection;\n"
               "}")
        if old not in src:
            raise RuntimeError("menu widescreen end pattern not found")
        src = src.replace(old, new, 1)

        # Game-over screen: use the same full-width starfield/window scene as
        # the menus so its purple border and starry backdrop extend across the
        # entire 424px view instead of only the centered 320px region.
        old = ("void ShowGameOverAndReset()\n"
               "{\n"
               "    DrawMenuWindowFrame(0);\n")
        new = ("void ShowGameOverAndReset()\n"
               "{\n"
               "    tje_hw_set_scene_widescreen(5);\n"
               "    DrawMenuWindowFrame(0);\n")
        if old not in src:
            raise RuntimeError("game over widescreen start pattern not found")
        src = src.replace(old, new, 1)
        old = ("        ClearVideoRAM();\n"
               "        RestartFromResetEntry();\n")
        new = ("        ClearVideoRAM();\n"
               "        tje_hw_set_scene_widescreen(0);\n"
               "        RestartFromResetEntry();\n")
        if old not in src:
            raise RuntimeError("game over widescreen end pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/ui/window_panels.c":
        # Extend the 40x28 menu window border across the 64-column plane for
        # the 424px view (visible columns 58..63 and 0..46). The extra border
        # tiles are deterministic so the PRNG sequence stays identical to 4:3.
        old = ("        }\n"
               "    }\n"
               "    tje_hw_vdp_ctrl_word(0x911e);\n"
               "    tje_hw_vdp_ctrl_word(0x921c);\n"
               "}")
        new = ("        }\n"
               "    }\n"
               "    if (tje_hw_scene_widescreen_enabled()) {\n"
               "        for (row = 1; row < 27; ++row) {\n"
               "            tje_hw_vdp_cmd(VDP_WRITE_WINDOW + ((long)row << 23));\n"
               "            tje_hw_vdp_data(filled ? 0x85b4 : VDP_TILE_PRIORITY);\n"
               "            tje_hw_vdp_cmd(VDP_WRITE_WINDOW + ((long)row << 23) + (39 << 17));\n"
               "            tje_hw_vdp_data(filled ? 0x85b4 : VDP_TILE_PRIORITY);\n"
               "        }\n"
               "        for (row = 0; row < 28; ++row) {\n"
               "            tje_hw_vdp_cmd(VDP_WRITE_WINDOW + ((long)row << 23) + (40 << 17));\n"
               "            for (column = 40; column < 64; ++column) {\n"
               "                if (row == 0 || row == 27 || column == 46 || column == 58) {\n"
               "                    tile = 41 + ((row * 3 + column) & 3);\n"
               "                    if ((row + column) & 1)\n"
               "                        tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
               "                    if ((row * 3 + column) & 1)\n"
               "                        tile |= VDP_TILE_VERTICAL_FLIP;\n"
               "                    tje_hw_vdp_data(0x8580 + tile);\n"
               "                } else if (filled)\n"
               "                    tje_hw_vdp_data(0x85b4);\n"
               "                else\n"
               "                    tje_hw_vdp_data(VDP_TILE_PRIORITY);\n"
               "            }\n"
               "        }\n"
               "    }\n"
               "    tje_hw_vdp_ctrl_word(0x911e);\n"
               "    tje_hw_vdp_ctrl_word(0x921c);\n"
               "}")
        if src.count(old) != 1:
            raise RuntimeError("menu window widescreen pattern not unique")
        src = src.replace(old, new, 1)

        # Final-level Funkotron nested border is on the fixed plane B; extend
        # the double border around the 53-column (424px) tile-aligned view.
        nested_marker = "/* Upload auxiliary tiles and draw a nested border. */"
        nested_helper = (
            "void TjeDrawNestedWindowWidescreen()\n"
            "{\n"
            "    short row, column, pass, screen_column, base_column, count;\n"
            "    unsigned short tile;\n"
            "    for (row = 0; row < 28; ++row) {\n"
            "        for (pass = 0; pass < 2; ++pass) {\n"
            "            if (pass == 0) { count = 6; base_column = 58; screen_column = 0; }\n"
            "            else { count = 47; base_column = 0; screen_column = 6; }\n"
            "            tje_hw_vdp_cmd(VDP_WRITE_PLANE_B + ((long)row << 23) +\n"
            "                           ((long)base_column << 17));\n"
            "            for (column = 0; column < count; ++column) {\n"
            "                short s = screen_column + column;\n"
            "                if (row == 0 || row == 27 || s == 0 || s == 52)\n"
            "                    tile = 0xe1d1;\n"
            "                else if (row == 1 || row == 26 || s == 1 || s == 51)\n"
            "                    tile = 0xe1cd;\n"
            "                else if ((s == 2 || s == 50) && row > 2 && row < 25) {\n"
            "                    tile = 0xe1ce;\n"
            "                    if (s != 2)\n"
            "                        tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "                } else if ((row == 2 || row == 25) && s > 2 && s < 50) {\n"
            "                    tile = 0xe1cf;\n"
            "                    if (row != 2)\n"
            "                        tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "                } else if (row == 2 && s == 2)\n"
            "                    tile = 0xe1d0;\n"
            "                else if (row == 25 && s == 2)\n"
            "                    tile = 0xf1d0;\n"
            "                else if (row == 2 && s == 50)\n"
            "                    tile = 0xe9d0;\n"
            "                else if (row == 25 && s == 50)\n"
            "                    tile = 0xf9d0;\n"
            "                else\n"
            "                    tile = VDP_TILE_PRIORITY;\n"
            "                tje_hw_vdp_data(tile);\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n\n"
        )
        if nested_marker not in src:
            raise RuntimeError("nested window marker not found")
        src = src.replace(nested_marker, nested_helper + nested_marker, 1)
        old = ("    for (row = 0; row < 28; ++row) {\n"
               "        tje_hw_vdp_cmd(VDP_WRITE_PLANE_B + ((long)row << 23));\n"
               "        for (column = 0; column < 40; ++column) {\n"
               "            if (row == 0 || row == 27 || column == 0 || column == 39)\n"
               "                tile = 0xe1d1;")
        new = ("    if (tje_hw_scene_widescreen_enabled()) {\n"
               "        TjeDrawNestedWindowWidescreen();\n"
               "        return;\n"
               "    }\n"
               "    for (row = 0; row < 28; ++row) {\n"
               "        tje_hw_vdp_cmd(VDP_WRITE_PLANE_B + ((long)row << 23));\n"
               "        for (column = 0; column < 40; ++column) {\n"
               "            if (row == 0 || row == 27 || column == 0 || column == 39)\n"
               "                tile = 0xe1d1;")
        if src.count(old) != 1:
            raise RuntimeError("nested window loop pattern not unique")
        src = src.replace(old, new, 1)

    if rel == "src/cutscenes/funkotron_scene.c":
        # Widescreen final-level scene sprites: create flowers/characters just
        # outside the 424px view instead of the old 320px bounds.
        old = ("    short descriptor_number = 0;\n"
               "    short placement_number, screen_x, maximum_y, half_width;\n"
               "    short screen_y;\n"
               "    short object_number, player_number, interaction;\n"
               "    struct scene_descriptor *descriptor;\n"
               "    struct object_state *object;\n\n"
               "    descriptor = FunkatronSceneDescriptors;")
        new = ("    short descriptor_number = 0;\n"
               "    short placement_number, screen_x, maximum_y, half_width, extra_x;\n"
               "    short screen_y;\n"
               "    short object_number, player_number, interaction;\n"
               "    struct scene_descriptor *descriptor;\n"
               "    struct object_state *object;\n\n"
               "    extra_x = tje_hw_widescreen_active() ? 56 : 0;\n"
               "    descriptor = FunkatronSceneDescriptors;")
        if old not in src:
            raise RuntimeError("funkotron scene setup pattern not found")
        src = src.replace(old, new, 1)
        old = "        if (screen_x + half_width > 0 && screen_x < half_width + 320 &&\n"
        new = "        if (screen_x + half_width + extra_x > 0 && screen_x < half_width + 320 + extra_x &&\n"
        if old not in src:
            raise RuntimeError("funkotron scene bounds pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/jamout/jamout.c":
        # Helper for drawing a partial packed-background block on the plane.
        marker = "/* Upload the 14 by 20 packed background at a tile coordinate. */"
        helper = (
            "/* Draw columns [first, first + count) of a packed background block. */\n"
            "void TjeJamOutDrawPackedBackgroundRange(x, y, first, count)\n"
            "short x, y, first, count;\n"
            "{\n"
            "    short row, column, tile;\n"
            "    for (row = 0; row < 14; ++row) {\n"
            "        tje_hw_vdp_cmd((((y + row) << 23) + VDP_WRITE_PLANE_B) + (x << 17));\n"
            "        for (column = 0; column < count; ++column) {\n"
            "            tile = CrashPackedTilemapB[row][first + column];\n"
            "            if (tile & BYTEMAP_HORIZONTAL_FLIP)\n"
            "                tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "            if (tile & BYTEMAP_VERTICAL_FLIP)\n"
            "                tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "            tile &= BYTEMAP_FLIP_CLEAR_MASK;\n"
            "            tje_hw_vdp_data(tile + 0xa233);\n"
            "        }\n"
            "    }\n"
            "}\n\n"
        )
        if marker not in src:
            raise RuntimeError("jamout packed block marker not found")
        src = src.replace(marker, helper + marker, 1)

        # The Jam Out menu returns with blanking disabled, so WaitForNextVBlank
        # is a no-op while waiting for the initiating button to be released.
        # Yield explicitly instead of spinning on this frame's input snapshot.
        old = ("    while (GetCtrl1Input() | GetCtrl2Input())\n"
               "        WaitForNextVBlank(1);")
        new = ("    while (GetCtrl1Input() | GetCtrl2Input())\n"
               "        tje_native_wait_frame();")
        if old not in src:
            raise RuntimeError("jamout input-release wait pattern not found")
        src = src.replace(old, new, 1)

        # Widescreen Jam Out: the lead-pair background already spans the full
        # 64-column plane; also extend the four-pair packed background into
        # the right-hand margin and enter/leave the widescreen scene.
        old = ("    while (GetCtrl1Input() | GetCtrl2Input())\n"
               "        tje_native_wait_frame();\n"
               "    gMode2RegSoftcopy &= 0x3c;")
        new = ("    while (GetCtrl1Input() | GetCtrl2Input())\n"
               "        tje_native_wait_frame();\n"
               "    tje_hw_set_scene_widescreen(6);\n"
               "    gMode2RegSoftcopy &= 0x3c;")
        if old not in src:
            raise RuntimeError("jamout widescreen start pattern not found")
        src = src.replace(old, new, 1)
        old = ("    gSharedTileSpriteCopiesEnabled = 0;\n"
               "    CutsceneReleaseFlaggedEntityRange();\n"
               "}")
        new = ("    gSharedTileSpriteCopiesEnabled = 0;\n"
               "    CutsceneReleaseFlaggedEntityRange();\n"
               "    tje_hw_set_scene_widescreen(0);\n"
               "}")
        if old not in src:
            raise RuntimeError("jamout widescreen end pattern not found")
        src = src.replace(old, new, 1)
        old = ("    JamOutDrawPackedBackgroundBlock(0, 0);\n"
               "    JamOutDrawPackedBackgroundBlock(20, 0);\n"
               "    JamOutDrawPackedBackgroundBlock(0, 14);\n"
               "    JamOutDrawPackedBackgroundBlock(20, 14);")
        new = (old + "\n"
               "    if (tje_hw_scene_widescreen_enabled()) {\n"
               "        JamOutDrawPackedBackgroundBlock(40, 0);\n"
               "        JamOutDrawPackedBackgroundBlock(40, 14);\n"
               "        TjeJamOutDrawPackedBackgroundRange(57, 0, 13, 7);\n"
               "        TjeJamOutDrawPackedBackgroundRange(57, 14, 13, 7);\n"
               "    }")
        if old not in src:
            raise RuntimeError("jamout four-pair widescreen pattern not found")
        src = src.replace(old, new, 1)

        old = ("    short row, column, tile;\n"
               "    for (row = 0; row < 14; ++row) {\n"
               "        tje_hw_vdp_cmd((((y + row) << 23) + VDP_WRITE_PLANE_B) + (x << 17));\n"
               "        for (column = 0; column < 20; ++column) {")
        new = ("    short row, column, tile, columns = 20;\n"
               "    if (x + columns > 64) columns = 64 - x;\n"
               "    for (row = 0; row < 14; ++row) {\n"
               "        tje_hw_vdp_cmd((((y + row) << 23) + VDP_WRITE_PLANE_B) + (x << 17));\n"
               "        for (column = 0; column < columns; ++column) {")
        if old not in src:
            raise RuntimeError("jamout packed block widescreen pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/ship/ship_screen_and_collection.c":
        # Widescreen ship status / piece-found screens. Ship screens draw a
        # full-screen window plane: repeat the 8-column background blocks to
        # all 64 columns and frame the visible 53-column (424px) view with the
        # randomized border. The 4:3 path keeps the original 40-column layout.
        ship_helper = (
            "void TjeConsumeShipBorderRandom()\n"
            "{\n"
            "    unsigned short tile;\n"
            "    short column, row;\n"
            "    for (row = 0; row < 28; ++row) {\n"
            "        for (column = 0; column < 40; ++column) {\n"
            "            if (row == 0 || row == 27 || column == 0 || column == 39) {\n"
            "                tile = GetRandomNumber() & 3;\n"
            "                tile += 41;\n"
            "                if (GetRandomNumber() & 1) {\n"
            "                    tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "                    tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "                }\n"
            "                (void)tile;\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n\n"
            "void TjeDrawShipWidescreenBorder()\n"
            "{\n"
            "    unsigned short tile;\n"
            "    short column, row;\n"
            "    for (row = 0; row < 28; ++row) {\n"
            "        for (column = 0; column < 64; ++column) {\n"
            "            if (row != 0 && row != 27 && column != 58 && column != 46)\n"
            "                continue;\n"
            "            tje_hw_vdp_cmd((VDP_WRITE_WINDOW + (row << 23)) + (column << 17));\n"
            "            tile = 41 + ((row * 3 + column) & 3);\n"
            "            if ((row + column) & 1)\n"
            "                tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "            if ((row * 3 + column) & 1)\n"
            "                tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "            tje_hw_vdp_data(tile + 0x8580L);\n"
            "        }\n"
            "    }\n"
            "}\n\n"
        )
        ship_marker = "/* Fill the ship-screen plane and random star border, then install palettes. */"
        if ship_marker not in src:
            raise RuntimeError("ship screen marker not found")
        src = src.replace(ship_marker, ship_helper + ship_marker, 1)

        old = ("    short first_tile, column, row, page;\n"
               "    register short repeat;\n"
               "    unsigned short tile;\n\n"
               "    for (page = 0; page < 4; ++page) {")
        new = ("    short first_tile, column, row, page;\n"
               "    register short repeat;\n"
               "    unsigned short tile;\n\n"
               "    tje_hw_set_scene_widescreen(4);\n"
               "    for (page = 0; page < 4; ++page) {")
        if old not in src:
            raise RuntimeError("ship screen init start not found")
        src = src.replace(old, new, 1)

        old = ("            for (repeat = 0; repeat < 5; ++repeat) {\n"
               "                first_tile = ((page ^ repeat) & 1) << 6;")
        new = ("            for (repeat = 0; repeat < (tje_hw_scene_widescreen_enabled() ? 8 : 5); ++repeat) {\n"
               "                first_tile = ((page ^ repeat) & 1) << 6;")
        if old not in src:
            raise RuntimeError("ship screen background repeat not found")
        src = src.replace(old, new, 1)

        border_old = (
            "    for (row = 0; row < 28; ++row) {\n"
            "        for (column = 0; column < 40; ++column) {\n"
            "            if (row == 0 || row == 27 || column == 0 || column == 39) {\n"
            "                tile = GetRandomNumber() & 3;\n"
            "                tile += 41;\n"
            "                if (GetRandomNumber() & 1) {\n"
            "                    tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "                    tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "                }\n"
            "                tje_hw_vdp_cmd((VDP_WRITE_WINDOW + (row << 23)) + (column << 17));\n"
            "                tje_hw_vdp_data(tile + 0x8580L);\n"
            "            }\n"
            "        }\n"
            "    }\n"
        )
        border_new = (
            "    if (tje_hw_scene_widescreen_enabled()) {\n"
            "        TjeConsumeShipBorderRandom();\n"
            "        TjeDrawShipWidescreenBorder();\n"
            "    } else\n"
            "        for (row = 0; row < 28; ++row) {\n"
            "            for (column = 0; column < 40; ++column) {\n"
            "                if (row == 0 || row == 27 || column == 0 || column == 39) {\n"
            "                    tile = GetRandomNumber() & 3;\n"
            "                    tile += 41;\n"
            "                    if (GetRandomNumber() & 1) {\n"
            "                        tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "                        tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "                    }\n"
            "                    tje_hw_vdp_cmd((VDP_WRITE_WINDOW + (row << 23)) + (column << 17));\n"
            "                    tje_hw_vdp_data(tile + 0x8580L);\n"
            "                }\n"
            "            }\n"
            "        }\n"
        )
        init_pos = src.index("void InitializeShipScreenTilemapAndPalettes()")
        bpos = src.find(border_old, init_pos)
        if bpos < 0:
            raise RuntimeError("ship screen border loop not found")
        src = src[:bpos] + border_new + src[bpos + len(border_old):]

        old = ("        WaitForShipScreenAcknowledgement(player_number);\n"
               "        gMode2RegSoftcopy &= 0x3c;")
        new = ("        WaitForShipScreenAcknowledgement(player_number);\n"
               "        tje_hw_set_scene_widescreen(0);\n"
               "        gMode2RegSoftcopy &= 0x3c;")
        if old not in src:
            raise RuntimeError("ship acknowledgement return pattern not found")
        src = src.replace(old, new, 1)

        old = ("    } else\n"
               "        PlayShipCompletionSequence(player_number);")
        new = ("    } else {\n"
               "        tje_hw_set_scene_widescreen(0);\n"
               "        PlayShipCompletionSequence(player_number);\n"
               "    }")
        if old not in src:
            raise RuntimeError("ship completion handoff not found")
        src = src.replace(old, new, 1)

        # Completed-ship sequence uses the full-screen window plane with a
        # checkerboard transition background and random border.
        comp_helper = (
            "void TjeDrawShipCompletionWidescreen()\n"
            "{\n"
            "    short row, column;\n"
            "    unsigned short tile;\n"
            "    /* Restore the old 4:3 vertical border columns to the background. */\n"
            "    for (row = 1; row < 27; ++row) {\n"
            "        tje_hw_vdp_cmd((VDP_WRITE_WINDOW + (row << 23)) + (0 << 17));\n"
            "        tile = TransitionBackgroundTileOffsets[row & 7][0] + 1;\n"
            "        tje_hw_vdp_data(tile + 0xa000L);\n"
            "        tje_hw_vdp_cmd((VDP_WRITE_WINDOW + (row << 23)) + (39 << 17));\n"
            "        tile = TransitionBackgroundTileOffsets[row & 7][7] + 1;\n"
            "        tje_hw_vdp_data(tile + 0xa000L);\n"
            "    }\n"
            "    /* Extend top/bottom border through column 63. */\n"
            "    for (row = 0; row < 28; row += 27) {\n"
            "        tje_hw_vdp_cmd(VDP_WRITE_WINDOW + ((long)row << 23) + (40 << 17));\n"
            "        for (column = 40; column < 64; ++column) {\n"
            "            tile = 41 + ((row * 3 + column) & 3);\n"
            "            if ((row + column) & 1)\n"
            "                tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "            if ((row * 3 + column) & 1)\n"
            "                tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "            tje_hw_vdp_data(tile + 0x8580L);\n"
            "        }\n"
            "    }\n"
            "    /* Outer vertical border at visible widescreen edges (columns 58/46). */\n"
            "    for (row = 1; row < 27; ++row) {\n"
            "        column = 58;\n"
            "        tile = 41 + ((row * 3 + column) & 3);\n"
            "        if ((row + column) & 1) tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "        if ((row * 3 + column) & 1) tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "        tje_hw_vdp_cmd((VDP_WRITE_WINDOW + (row << 23)) + (column << 17));\n"
            "        tje_hw_vdp_data(tile + 0x8580L);\n"
            "        column = 46;\n"
            "        tile = 41 + ((row * 3 + column) & 3);\n"
            "        if ((row + column) & 1) tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "        if ((row * 3 + column) & 1) tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "        tje_hw_vdp_cmd((VDP_WRITE_WINDOW + (row << 23)) + (column << 17));\n"
            "        tje_hw_vdp_data(tile + 0x8580L);\n"
            "    }\n"
            "}\n\n"
        )
        comp_marker = "/* Run the 480-tick ship completion sequence and restore the game scene. */"
        if comp_marker not in src:
            raise RuntimeError("ship completion marker not found")
        src = src.replace(comp_marker, comp_helper + comp_marker, 1)
        old = ("    short repeat, column, row, page;\n"
               "    unsigned short tile;\n"
               "    short sound_stage = 1;\n\n"
               "    WaitForNextVBlank(1);")
        new = ("    short repeat, column, row, page;\n"
               "    unsigned short tile;\n"
               "    short sound_stage = 1;\n\n"
               "    tje_hw_set_scene_widescreen(4);\n"
               "    WaitForNextVBlank(1);")
        if old not in src:
            raise RuntimeError("ship completion start pattern not found")
        src = src.replace(old, new, 1)
        old = ("            for (repeat = 0; repeat < 6; ++repeat) {\n"
               "                for (column = 0; column < 8; ++column) {\n"
               "                    tile = TransitionBackgroundTileOffsets[row][column] + 1;")
        new = ("            for (repeat = 0; repeat < (tje_hw_scene_widescreen_enabled() ? 8 : 6); ++repeat) {\n"
               "                for (column = 0; column < 8; ++column) {\n"
               "                    tile = TransitionBackgroundTileOffsets[row][column] + 1;")
        if old not in src:
            raise RuntimeError("ship completion background pattern not found")
        src = src.replace(old, new, 1)
        old = ("    gFrameCounter = 0;\n"
               "    gShipBackgroundAnimationTimer = 0;")
        new = ("    if (tje_hw_scene_widescreen_enabled())\n"
               "        TjeDrawShipCompletionWidescreen();\n"
               "    gFrameCounter = 0;\n"
               "    gShipBackgroundAnimationTimer = 0;")
        if old not in src:
            raise RuntimeError("ship completion border follow pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/cutscenes/ending.c":
        # Ending cutscenes own full-width starfield/metatile/border planes.
        old = ("void PlayEndingSequence()\n"
               "{\n"
               "    gRequestedMusicSelection = MUSIC_SCENE_DEFAULT;")
        new = ("void PlayEndingSequence()\n"
               "{\n"
               "    tje_hw_set_scene_widescreen(7);\n"
               "    gRequestedMusicSelection = MUSIC_SCENE_DEFAULT;")
        if old not in src:
            raise RuntimeError("ending start pattern not found")
        src = src.replace(old, new, 1)
        old = ("    CutsceneReleaseTextEntities();\n"
               "    ClearLowerVramTilemap();\n"
               "    CutsceneReleaseFlaggedEntityRange();\n"
               "}")
        new = ("    CutsceneReleaseTextEntities();\n"
               "    ClearLowerVramTilemap();\n"
               "    CutsceneReleaseFlaggedEntityRange();\n"
               "    tje_hw_set_scene_widescreen(0);\n"
               "}")
        if old not in src:
            raise RuntimeError("ending end pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/elevator/elevator_scene.c":
        # Final level (Funkotron): scene mode 8 keeps the scrolling map fill
        # while shifting to a tile-aligned widescreen view whose fixed plane-B
        # nested border wraps around the full 424px frame.
        old = ("    gMode2RegSoftcopy &= 0x3c;\n"
               "    tje_hw_vdp_ctrl_word(VDP_MODE2_REGISTER | gMode2RegSoftcopy);\n"
               "    LoadFinalLevelMap();")
        new = ("    gMode2RegSoftcopy &= 0x3c;\n"
               "    tje_hw_vdp_ctrl_word(VDP_MODE2_REGISTER | gMode2RegSoftcopy);\n"
               "    tje_hw_set_scene_widescreen(8);\n"
               "    LoadFinalLevelMap();")
        if old not in src:
            raise RuntimeError("final level load pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/cutscenes/title_and_transition.c":
        # Widescreen intro border: draw the full outer frame around the 424px
        # view. Intro scenes use a 48px left / 56px right tile-aligned view.
        helper = (
            "void TjeConsumeCutsceneBorderRandom()\n"
            "{\n"
            "    unsigned short tile;\n"
            "    short column, row;\n"
            "    for (row = 0; row < 28; ++row) {\n"
            "        for (column = 0; column < 40; ++column) {\n"
            "            if (row == 0 || row == 27 || column == 0 || column == 39) {\n"
            "                tile = (GetRandomNumber() & 3) + 41;\n"
            "                if ((int)GetRandomNumber() & 1) {\n"
            "                    tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "                    tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "                }\n"
            "                (void)tile;\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n\n"
            "void TjeCutsceneDrawWidescreenBorder()\n"
            "{\n"
            "    unsigned short tile;\n"
            "    short column, row;\n"
            "    for (row = 0; row < 28; ++row) {\n"
            "        for (column = 0; column < 64; ++column) {\n"
            "            if (row != 0 && row != 27 && column != 58 && column != 46)\n"
            "                continue;\n"
            "            tje_hw_vdp_cmd(VDP_WRITE_PLANE_A + (row << 23) + (column << 17));\n"
            "            tile = 41 + ((row * 3 + column) & 3);\n"
            "            if ((row + column) & 1)\n"
            "                tile |= VDP_TILE_HORIZONTAL_FLIP;\n"
            "            if ((row * 3 + column) & 1)\n"
            "                tile |= VDP_TILE_VERTICAL_FLIP;\n"
            "            tje_hw_vdp_data(0x8580 + tile);\n"
            "        }\n"
            "    }\n"
            "}\n\n"
        )
        marker = "/* Draw randomized edge tiles, optionally clearing the interior as well. */"
        if marker not in src:
            raise RuntimeError("cutscene border marker not found")
        src = src.replace(marker, helper + marker, 1)
        # Inject the widescreen path right after the initial VBlank wait so the
        # original K&R declarations and 4:3 fallback remain untouched.
        fstart = src.index("void CutsceneDrawRandomizedScreenBorder")
        fend = src.index("/* Draw the same randomized border around an inclusive tile rectangle. */", fstart)
        orig = src[fstart:fend]
        wait = "    WaitForNextVBlank(1);\n"
        if wait not in orig:
            raise RuntimeError("cutscene border wait pattern not found")
        wide_branch = (
            "    if (tje_hw_scene_widescreen_enabled()) {\n"
            "        TjeConsumeCutsceneBorderRandom();\n"
            "        if (clear_interior) {\n"
            "            for (row = 0; row < 28; ++row) {\n"
            "                tje_hw_vdp_cmd(VDP_WRITE_PLANE_A + (row << 23));\n"
            "                for (column = 0; column < 64; ++column)\n"
            "                    tje_hw_vdp_data(VDP_TILE_PRIORITY);\n"
            "            }\n"
            "        }\n"
            "        TjeCutsceneDrawWidescreenBorder();\n"
            "        return;\n"
            "    }\n"
        )
        orig = orig.replace(wait, wait + wide_branch, 1)
        src = src[:fstart] + orig + src[fend:]
        # Inner rectangle borders (driving / falling scenes) also get the full
        # widescreen outer frame.
        old = ("                tje_hw_vdp_data(0x8580 + tile);\n"
               "            } else\n"
               "                tje_hw_vdp_data(0x8244);\n"
               "    }\n"
               "}")
        new = ("                tje_hw_vdp_data(0x8580 + tile);\n"
               "            } else\n"
               "                tje_hw_vdp_data(0x8244);\n"
               "    }\n"
               "    if (tje_hw_scene_widescreen_enabled())\n"
               "        TjeCutsceneDrawWidescreenBorder();\n"
               "}")
        if old not in src:
            raise RuntimeError("cutscene rectangle border pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/cutscenes/sega_logo.c":
        old = "    while (gFrameCounter < start_time + 120) {\n"
        new = "    while (gFrameCounter < start_time + 120) {\n        tje_native_wait_frame();\n"
        if old not in src:
            raise RuntimeError("sega palette wait loop not found")
        src = src.replace(old, new, 1)

    if rel == "src/core/startup_and_main_loop.c":
        # Signal the native renderer during the split-screen transition so the
        # widescreen display can extend the wipe and black background full-width.
        old = ("        if (animate) {\n"
               "            AnimateSplitScreenWipe();\n"
               "            AnimatePlayersIntoSplitViews();\n"
               "        }")
        new = ("        if (animate) {\n"
               "            TjeSetSplitTransition(1);\n"
               "            AnimateSplitScreenWipe();\n"
               "            TjeSetSplitTransition(2);\n"
               "            AnimatePlayersIntoSplitViews();\n"
               "            TjeSetSplitTransition(0);\n"
               "        }")
        if old not in src:
            raise RuntimeError("split transition hook pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/sprites/sprite_slots.c":
        # Do not allocate the extended tile group whose index range contains
        # the static split-screen divider tile (0x5a9, in group 101).
        old = ("    for (index = 0; index < SPRITE_TILE_GROUP_COUNT; ++index) {\n"
               "        if (!gSpriteTileGroupAllocated[index]) {")
        new = ("    for (index = 0; index < SPRITE_TILE_GROUP_COUNT; ++index) {\n"
               "        if (index == SPRITE_TILE_RESERVED_GROUP) {\n"
               "            run = 0;\n"
               "            continue;\n"
               "        }\n"
               "        if (!gSpriteTileGroupAllocated[index]) {")
        if old not in src:
            raise RuntimeError("reserved sprite tile group pattern not found")
        src = src.replace(old, new, 1)

    if rel == "src/map/land_processing.c":
        # Uninitialised unused coordinates: initialize for deterministic host behaviour.
        src = src.replace("    short current_row, current_column, object_number, bank_count;\n",
                          "    short current_row = 0, current_column = 0, object_number, bank_count;\n", 1)

    # Hardware-sprite tables contain mixed byte and word fields, so DMA them
    # through the struct-aware serializer instead of a generic word copy.
    src = src.replace("DmaCopyWordsToVram(gHardwareSpriteTable,", "TjeDmaHardwareSpritesToVram(gHardwareSpriteTable,")
    src = src.replace("DmaCopyWordsToVram(&sprites[0],", "TjeDmaHardwareSpritesToVram(&sprites[0],")
    src = src.replace("DmaCopyWordsToVram(sprites,", "TjeDmaHardwareSpritesToVram(sprites,")
    src = src.replace("DmaCopyWordsToVram(gHudHardwareSpriteBytes,", "TjeDmaHardwareSpritesToVram(gHudHardwareSpriteBytes,")
    # The expanded hardware sprite table uploads all records to the native SAT
    # shadow; the map-screen local tables still use their 80-record count.
    src = src.replace("TjeDmaHardwareSpritesToVram(gHardwareSpriteTable, 0xf800, 320)",
                      "TjeDmaHardwareSpritesToVram(gHardwareSpriteTable, 0xf800, HARDWARE_SPRITE_COUNT * 4)")
    src = src.replace("TjeDmaHardwareSpritesToVram(gHardwareSpriteTable, 0xf800L, 320)",
                      "TjeDmaHardwareSpritesToVram(gHardwareSpriteTable, 0xf800L, HARDWARE_SPRITE_COUNT * 4)")

    # Route raw tile-data MoveDataToVRAM calls through the byte-order-aware helper.
    if rel != "src/camera/camera_tiles_and_scroll.c":
        src = src.replace("MoveDataToVRAM(", "TjeUploadRawWordsToVram(")

    return src


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default="src/native/game/src")
    ap.add_argument("--out", default="build/native/game")
    args = ap.parse_args()
    src_root = Path(args.src)
    out_root = Path(args.out)
    for p in sorted(src_root.rglob("*.c")):
        rel = p.relative_to(src_root.parent).as_posix()
        text = p.read_text()
        text = transform_hw(text)
        text = patch_common(rel, text)
        dst = out_root / p.relative_to(src_root)
        dst.parent.mkdir(parents=True, exist_ok=True)
        if not dst.exists() or dst.read_text() != text:
            dst.write_text(text)
    print(f"prepared {len(list(out_root.rglob('*.c')))} sources into {out_root}")


if __name__ == "__main__":
    main()
