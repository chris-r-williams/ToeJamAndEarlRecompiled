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
SIDE_SCHED="${SCHED},800-1050:left"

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

echo "[3/7] in-game widescreen and side-by-side split-screen render"
"$BIN" --rom "$ROM" --frames 1001 --widescreen 1 --scale scale2x --input-script "$GAMEPLAY_SCHED" \
  --raw-screenshot "$TMP/game.bmp" --screenshot "$TMP/game_full.bmp" 2>"$TMP/game.log"
grep -q "core_w=424 core_h=224" "$TMP/game.log"
grep -q "lvl=1/1" "$TMP/game.log"
grep -q "widescreen_render=1" "$TMP/game.log"
test -s "$TMP/game.bmp"
test -s "$TMP/game_full.bmp"
# Both split layouts must render, and the side-by-side option must change the
# split-screen output in both widescreen (424x224) and 4:3 (320x224) modes.
for SIDE_PAIR in "1:424" "0:320"; do
  WIDE=${SIDE_PAIR%%:*}
  EXPECT_W=${SIDE_PAIR##*:}
  for SIDE in 0 1; do
    "$BIN" --rom "$ROM" --frames 1300 --widescreen "$WIDE" --side-by-side "$SIDE" \
      --input-script "$SIDE_SCHED" --raw-screenshot "$TMP/split_${WIDE}_${SIDE}.bmp" \
      2>"$TMP/split_${WIDE}_${SIDE}.log"
    grep -q "core_w=$EXPECT_W core_h=224" "$TMP/split_${WIDE}_${SIDE}.log"
    grep -q "lvl=1/1" "$TMP/split_${WIDE}_${SIDE}.log"
    test -s "$TMP/split_${WIDE}_${SIDE}.bmp"
  done
  if cmp -s "$TMP/split_${WIDE}_0.bmp" "$TMP/split_${WIDE}_1.bmp"; then
    echo "side-by-side split render did not differ (widescreen=$WIDE)" >&2
    exit 1
  fi
done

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

echo "[6/7] input-only rollback netplay (host + join), split-screen toggle and handshake"
JOIN_SCHED="850-900:right"
# Split-screen ON keeps the ordinary mirrored two-player screen.
( "$BIN" --rom "$ROM" --netplay host --port "$PORT" --netplay-split 1 --frames 1001 \
    --widescreen 1 --input-script "$GAMEPLAY_SCHED" --raw-screenshot "$TMP/host.bmp" 2>"$TMP/host.log" ) &
sleep 0.5
"$BIN" --rom "$ROM" --netplay join --connect 127.0.0.1 --port "$PORT" --netplay-split 1 \
  --frames 1001 --widescreen 1 --input-script "$JOIN_SCHED" --raw-screenshot "$TMP/join.bmp" 2>"$TMP/join.log"
wait
grep -q "core_w=424 core_h=224" "$TMP/host.log"
grep -q "lvl=1/1" "$TMP/join.log"
! grep -q "LOST\|DESYNC" "$TMP/host.log"
! grep -q "LOST\|DESYNC" "$TMP/join.log"
grep -q "netplay=host split=1" "$TMP/host.log"
grep -q "netplay=join split=1" "$TMP/join.log"
cmp -s "$TMP/host.bmp" "$TMP/join.bmp"
test -s "$TMP/host.bmp"
# Default solo views: each peer sees its own centered viewport, so the two
# final frames must differ while the session stays deterministic.
( "$BIN" --rom "$ROM" --netplay host --port "$((PORT + 1))" --netplay-split 0 --frames 1001 \
    --widescreen 1 --input-script "$GAMEPLAY_SCHED" --raw-screenshot "$TMP/host_solo.bmp" 2>"$TMP/host_solo.log" ) &
sleep 0.5
"$BIN" --rom "$ROM" --netplay join --connect 127.0.0.1 --port "$((PORT + 1))" --netplay-split 0 \
  --frames 1001 --widescreen 1 --input-script "$JOIN_SCHED" --raw-screenshot "$TMP/join_solo.bmp" 2>"$TMP/join_solo.log"
wait
grep -q "core_w=424 core_h=224" "$TMP/host_solo.log"
grep -q "lvl=1/1" "$TMP/join_solo.log"
! grep -q "LOST\|DESYNC" "$TMP/host_solo.log"
! grep -q "LOST\|DESYNC" "$TMP/join_solo.log"
grep -q "netplay=host split=0" "$TMP/host_solo.log"
grep -q "netplay=join split=0" "$TMP/join_solo.log"
test -s "$TMP/host_solo.bmp"
test -s "$TMP/join_solo.bmp"
if cmp -s "$TMP/host_solo.bmp" "$TMP/join_solo.bmp"; then
  echo "netplay solo views unexpectedly identical" >&2
  exit 1
fi
# Joiner adopts the host's screen ratio, side-by-side layout and netplay
# split-screen toggle (widescreen 1 + side-by-side + split 1 vs joiner 4:3 +
# top/bottom + solo view); both screens then match.
( "$BIN" --rom "$ROM" --netplay host --port "$((PORT + 2))" --netplay-split 1 --frames 1300 --widescreen 1 \
    --side-by-side 1 --input-script "$GAMEPLAY_SCHED" \
    --raw-screenshot "$TMP/host_ratio.bmp" 2>"$TMP/host_ratio.log" ) &
sleep 0.5
"$BIN" --rom "$ROM" --netplay join --connect 127.0.0.1 --port "$((PORT + 2))" --netplay-split 0 --frames 1300 \
  --widescreen 0 --side-by-side 0 --input-script "$JOIN_SCHED" \
  --raw-screenshot "$TMP/join_ratio.bmp" 2>"$TMP/join_ratio.log"
wait
grep -q "core_w=424 core_h=224" "$TMP/host_ratio.log"
grep -q "core_w=424 core_h=224" "$TMP/join_ratio.log"
grep -q "widescreen_render=1" "$TMP/join_ratio.log"
grep -q "netplay=join split=1" "$TMP/join_ratio.log"
! grep -q "LOST\|DESYNC" "$TMP/host_ratio.log"
! grep -q "LOST\|DESYNC" "$TMP/join_ratio.log"
cmp -s "$TMP/host_ratio.bmp" "$TMP/join_ratio.bmp"
if cmp -s "$TMP/host_ratio.bmp" "$TMP/split_1_0.bmp"; then
  echo "netplay side-by-side layout did not take effect" >&2
  exit 1
fi
# Reverse handshake: joiner starts with split-screen ON but adopts host's
# default solo view (split 0).
( "$BIN" --rom "$ROM" --netplay host --port "$((PORT + 3))" --netplay-split 0 --frames 1001 --widescreen 1 \
    --side-by-side 0 --input-script "$GAMEPLAY_SCHED" \
    --raw-screenshot "$TMP/host_rev.bmp" 2>"$TMP/host_rev.log" ) &
sleep 0.5
"$BIN" --rom "$ROM" --netplay join --connect 127.0.0.1 --port "$((PORT + 3))" --netplay-split 1 --frames 1001 \
  --widescreen 0 --side-by-side 0 --input-script "$JOIN_SCHED" \
  --raw-screenshot "$TMP/join_rev.bmp" 2>"$TMP/join_rev.log"
wait
grep -q "core_w=424 core_h=224" "$TMP/join_rev.log"
grep -q "netplay=join split=0" "$TMP/join_rev.log"
! grep -q "LOST\|DESYNC" "$TMP/host_rev.log"
! grep -q "LOST\|DESYNC" "$TMP/join_rev.log"
test -s "$TMP/host_rev.bmp"
test -s "$TMP/join_rev.bmp"
if cmp -s "$TMP/host_rev.bmp" "$TMP/join_rev.bmp"; then
  echo "netplay solo view handshake did not take effect" >&2
  exit 1
fi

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
