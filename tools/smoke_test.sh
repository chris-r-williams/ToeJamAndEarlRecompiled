#!/bin/bash
# Local smoke test for the native ToeJam & Earl source port.
# Usage: tools/smoke_test.sh /path/to/rom.bin [port]
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="$ROOT/build/tje_recompiled"
ROM="${1:?usage: smoke_test.sh /path/to/rom.bin [port]}"
PORT="${2:-18777}"
TMP=$(mktemp -d /tmp/tje-smoke.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

# Headless SDL video/software renderer makes the test deterministic on CI
# machines without a live display server. Audio stays enabled by default.
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-offscreen}"
export SDL_RENDER_DRIVER="${SDL_RENDER_DRIVER:-software}"

SCHED=$(python3 -c "print(','.join(f'{x}-{x}:start' for x in range(560,700,15)))")
GAMEPLAY_SCHED="${SCHED},800-900:right"

echo "[1/7] launcher render"
"$BIN" --rom "$ROM" --launcher-shot "$TMP/launcher.bmp" 2>"$TMP/launcher.log"
test -s "$TMP/launcher.bmp"

echo "[2/7] Sega logo, title, intro, menus, Jam Out and ship-status screen are widescreen"
for FR in 240 1600 1800; do
  "$BIN" --rom "$ROM" --frames "$FR" --widescreen 1 --raw-screenshot "$TMP/pre_$FR.bmp" 2>"$TMP/pre_$FR.log"
  grep -q "core_w=424 core_h=224" "$TMP/pre_$FR.log"
  grep -q "widescreen_render=1" "$TMP/pre_$FR.log"
  test -s "$TMP/pre_$FR.bmp"
done
MENU_SCHED="700-702:start,720-722:start,760-762:a,790-792:down,810-812:a,840-842:down,860-862:a"
for FR in 745 775 830 900; do
  "$BIN" --rom "$ROM" --frames "$FR" --widescreen 1 --scale nearest \
    --input-script "$MENU_SCHED" --raw-screenshot "$TMP/menu_$FR.bmp" 2>"$TMP/menu_$FR.log"
  grep -q "core_w=424 core_h=224" "$TMP/menu_$FR.log"
  grep -q "widescreen_render=1" "$TMP/menu_$FR.log"
  test -s "$TMP/menu_$FR.bmp"
done
SHIP_WIDE_SCHED="${SCHED},1020-1030:c,1100-1110:a"
"$BIN" --rom "$ROM" --frames 1140 --widescreen 1 --scale nearest --input-script "$SHIP_WIDE_SCHED" \
  --raw-screenshot "$TMP/ship_wide.bmp" 2>"$TMP/ship_wide.log"
grep -q "core_w=424 core_h=224" "$TMP/ship_wide.log"
grep -q "widescreen_render=1" "$TMP/ship_wide.log"
test -s "$TMP/ship_wide.bmp"
"$BIN" --rom "$ROM" --frames 1140 --widescreen 0 --scale nearest --input-script "$SHIP_WIDE_SCHED" \
  --raw-screenshot "$TMP/ship_43.bmp" 2>"$TMP/ship_43.log"
grep -q "core_w=320 core_h=224" "$TMP/ship_43.log"
grep -q "widescreen_render=0" "$TMP/ship_43.log"
test -s "$TMP/ship_43.bmp"

echo "[3/7] in-game widescreen renders 424x224 with pixel-art scaling"
"$BIN" --rom "$ROM" --frames 1001 --widescreen 1 --scale scale2x --input-script "$GAMEPLAY_SCHED" \
  --raw-screenshot "$TMP/game.bmp" --screenshot "$TMP/game_full.bmp" 2>"$TMP/game.log"
grep -q "core_w=424 core_h=224" "$TMP/game.log"
grep -q "lvl=1/1" "$TMP/game.log"
grep -q "widescreen_render=1" "$TMP/game.log"
test -s "$TMP/game.bmp"
test -s "$TMP/game_full.bmp"

echo "[4/7] filters render"
# One startup schedule is enough to reach gameplay; test each filter.
for M in nearest bilinear sharp scale2x scale3x eagle2x crt lcd pixelart; do
  "$BIN" --rom "$ROM" --frames 760 --widescreen 1 --scale "$M" --input-script "$SCHED" \
    --screenshot "$TMP/filter_$M.bmp" 2>"$TMP/filter_$M.log"
  test -s "$TMP/filter_$M.bmp"
  grep -q "lvl=1/1" "$TMP/filter_$M.log"
done

echo "[5/7] REV 00 canonical data translation (if a REV 00 ROM is supplied as second arg)"
if [ -n "${TJE_REV00_ROM:-}" ] && [ -f "${TJE_REV00_ROM:-}" ]; then
  "$BIN" --rom "$TJE_REV00_ROM" --frames 1001 --widescreen 1 --input-script "$GAMEPLAY_SCHED" \
    --raw-screenshot "$TMP/rev00.bmp" 2>"$TMP/rev00.log"
  grep -q "core_w=424 core_h=224" "$TMP/rev00.log"
  grep -q "lvl=1/1" "$TMP/rev00.log"
  test -s "$TMP/rev00.bmp"
fi

echo "[6/7] input-only rollback netplay (host + join) stays deterministic"
( "$BIN" --rom "$ROM" --netplay host --port "$PORT" --frames 1001 --widescreen 1 \
    --input-script "$GAMEPLAY_SCHED" --raw-screenshot "$TMP/host.bmp" 2>"$TMP/host.log" ) &
sleep 0.5
"$BIN" --rom "$ROM" --netplay join --connect 127.0.0.1 --port "$PORT" --frames 1001 \
  --widescreen 1 --input-script "$GAMEPLAY_SCHED" --raw-screenshot "$TMP/join.bmp" 2>"$TMP/join.log"
wait
grep -q "core_w=424 core_h=224" "$TMP/host.log"
grep -q "lvl=1/1" "$TMP/join.log"
! grep -q "LOST\|DESYNC" "$TMP/host.log"
! grep -q "LOST\|DESYNC" "$TMP/join.log"
cmp -s "$TMP/host.bmp" "$TMP/join.bmp"
test -s "$TMP/host.bmp"
# Joiner adopts the host's screen ratio (widescreen 1 vs joiner 4:3).
( "$BIN" --rom "$ROM" --netplay host --port "$((PORT + 1))" --frames 1001 --widescreen 1 \
    --input-script "$GAMEPLAY_SCHED" --raw-screenshot "$TMP/host_ratio.bmp" 2>"$TMP/host_ratio.log" ) &
sleep 0.5
"$BIN" --rom "$ROM" --netplay join --connect 127.0.0.1 --port "$((PORT + 1))" --frames 1001 \
  --widescreen 0 --input-script "$GAMEPLAY_SCHED" --raw-screenshot "$TMP/join_ratio.bmp" 2>"$TMP/join_ratio.log"
wait
grep -q "core_w=424 core_h=224" "$TMP/host_ratio.log"
grep -q "core_w=424 core_h=224" "$TMP/join_ratio.log"
grep -q "widescreen_render=1" "$TMP/join_ratio.log"
! grep -q "LOST\|DESYNC" "$TMP/host_ratio.log"
! grep -q "LOST\|DESYNC" "$TMP/join_ratio.log"
cmp -s "$TMP/host_ratio.bmp" "$TMP/join_ratio.bmp"

echo "[7/7] controls screen renders in launcher and in-game overlay"
TJE_TEST_CONTROLS=1 "$BIN" --rom "$ROM" --launcher-shot "$TMP/launcher_controls.bmp" \
  2>"$TMP/launcher_controls.log"
test -s "$TMP/launcher_controls.bmp"
TJE_TEST_OVERLAY_CONTROLS=1 "$BIN" --rom "$ROM" --frames 1001 --widescreen 1 \
  --input-script "$GAMEPLAY_SCHED" --screenshot "$TMP/overlay_controls.bmp" \
  2>"$TMP/overlay_controls.log"
grep -q "lvl=1/1" "$TMP/overlay_controls.log"
test -s "$TMP/overlay_controls.bmp"

echo "ALL NATIVE SMOKE TESTS PASSED"
