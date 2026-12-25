#!/bin/bash
# Build the standalone 32-bit Windows release and package it with SDL3.dll.
#
# The build uses the 32-bit MinGW-w64 toolchain + SDL3 development files from
# .sdk/i686-mingw (or MINGW_ROOT=... pointing at an unpacked copy of the same
# layout). The result is build/windows/ToeJamAndEarlRecompiled.exe plus
# build/ToeJamAndEarlRecompiled-win32.zip.
# Set TJE_DECOMP_DIR to a checkout of mooki000/toejam-earl-decomp to
# regenerate the Windows metadata; otherwise the checked-in generated
# metadata under src/native/generated/win32 is used.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

if [ -z "${MINGW_ROOT:-}" ]; then
  for cand in "$ROOT/.sdk/i686-mingw" "/tmp/opencode/wintool"; do
    if [ -d "$cand/usr/i686-w64-mingw32/sys-root/mingw" ]; then
      MINGW_ROOT="$cand"
      break
    fi
  done
fi
if [ -z "${MINGW_ROOT:-}" ] || [ ! -d "$MINGW_ROOT/usr/i686-w64-mingw32/sys-root/mingw" ]; then
  echo "error: MinGW-w64/SDL3 root not found (set MINGW_ROOT to an unpacked toolchain)" >&2
  exit 1
fi

SYSROOT="$MINGW_ROOT/usr/i686-w64-mingw32/sys-root"
MINGW="$SYSROOT/mingw"
if [ ! -x "$MINGW_ROOT/usr/bin/i686-w64-mingw32-gcc" ]; then
  echo "error: missing $MINGW_ROOT/usr/bin/i686-w64-mingw32-gcc" >&2
  exit 1
fi
GCC_VER=$(basename "$(find "$MINGW_ROOT/usr/libexec/gcc/i686-w64-mingw32" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -1)")
CC=("$MINGW_ROOT/usr/bin/i686-w64-mingw32-gcc"
    -B"$MINGW_ROOT/usr/libexec/gcc/i686-w64-mingw32/$GCC_VER/"
    -B"$MINGW_ROOT/usr/lib/gcc/i686-w64-mingw32/$GCC_VER/"
    -B"$MINGW_ROOT/usr/bin/"
    --sysroot="$SYSROOT")
CXX=("$MINGW_ROOT/usr/bin/i686-w64-mingw32-g++"
     -B"$MINGW_ROOT/usr/libexec/gcc/i686-w64-mingw32/$GCC_VER/"
     -B"$MINGW_ROOT/usr/lib/gcc/i686-w64-mingw32/$GCC_VER/"
     -B"$MINGW_ROOT/usr/bin/"
     --sysroot="$SYSROOT")

if [ ! -f "$MINGW/bin/SDL3.dll" ] || [ ! -f "$MINGW/lib/libSDL3.dll.a" ]; then
  echo "error: MinGW SDL3 headers/library/DLL not found under $MINGW" >&2
  exit 1
fi

echo "[0/6] prepare game sources and Windows metadata"
python3 tools/prepare_native_game.py
WIN_META="$ROOT/build/win_meta"
OBJ="$ROOT/build/win_obj"
OUT="$ROOT/build/windows"
ZIP="$ROOT/build/ToeJamAndEarlRecompiled-win32.zip"
rm -rf "$WIN_META" "$OBJ" "$OUT"
mkdir -p "$WIN_META" "$OBJ/front" "$OBJ/core" "$OBJ/game" "$OBJ/ymfm" "$OUT"
if [ -n "${TJE_DECOMP_DIR:-}" ]; then
  python3 tools/gen_native_meta.py --decomp "$TJE_DECOMP_DIR" --out "$WIN_META" --target windows
else
  cp -a "$ROOT/src/native/generated/win32/." "$WIN_META/"
fi

FRONT_FLAGS=(-O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter
  -I"$MINGW/include" -I"$ROOT/src" -I"$ROOT/third_party/font8x8" -D_WIN32_WINNT=0x0601)
CORE_FLAGS=(-O2 -g -std=gnu99 -fpack-struct=2 -fsigned-char -fno-strict-aliasing
  -I"$WIN_META" -I"$ROOT/src/native/game/include" -I"$ROOT/src/native/src"
  -I"$ROOT/src/native/generated" -I"$MINGW/include" -D_WIN32_WINNT=0x0601)
GAME_FLAGS=(-O2 -g -std=gnu89 -fpack-struct=2 -fsigned-char -fno-strict-aliasing
  -I"$ROOT/src/native/game/include" -I"$MINGW/include"
  -include "$ROOT/src/native/src/tje_native_hw.h")
CXX_FLAGS=(-O2 -g -std=c++17 -fno-exceptions -fno-rtti -fno-strict-aliasing
  -I"$ROOT/third_party/ymfm" -I"$MINGW/include")

echo "[1/6] frontend"
FRONT_SRCS=(main.c assets.c config.c controls.c input.c launcher.c netplay.c overlay.c render.c rom.c sha1.c ui.c)
for f in "${FRONT_SRCS[@]}"; do
  extra=()
  if [ "$f" = main.c ]; then extra=(-include SDL3/SDL_main.h); fi
  "${CC[@]}" "${FRONT_FLAGS[@]}" "${extra[@]}" -c "$ROOT/src/$f" -o "$OBJ/front/${f%.c}.o"
done
# Windows builds link the game directly into the 32-bit frontend process.
"${CC[@]}" "${FRONT_FLAGS[@]}" -c "$ROOT/src/tje_core_win32.c" -o "$OBJ/front/tje_core.o"

echo "[2/6] native core"
for f in "$ROOT"/src/native/src/*.c; do
  b=$(basename "$f" .c)
  "${CC[@]}" "${CORE_FLAGS[@]}" -c "$f" -o "$OBJ/core/$b.o"
done
"${CXX[@]}" "${CXX_FLAGS[@]}" -c "$ROOT/src/native/src/tje_native_ymfm.cpp" -o "$OBJ/core/tje_native_ymfm.o"
for f in "$ROOT"/third_party/ymfm/ymfm_opn.cpp "$ROOT"/third_party/ymfm/ymfm_adpcm.cpp "$ROOT"/third_party/ymfm/ymfm_ssg.cpp; do
  b=$(basename "$f" .cpp)
  "${CXX[@]}" "${CXX_FLAGS[@]}" -c "$f" -o "$OBJ/ymfm/$b.o"
done
"${CC[@]}" "${CORE_FLAGS[@]}" -c "$WIN_META/native_meta.c" -o "$OBJ/core/native_meta.o"
"${CC[@]}" -c "$WIN_META/native_symbols.S" -o "$OBJ/core/native_symbols.o"

echo "[3/6] game sources"
for f in "$ROOT"/build/native/game/*/*.c; do
  rel=${f#"$ROOT"/build/native/game/}
  out="$OBJ/game/${rel//\//_}"
  out="${out%.c}.o"
  "${CC[@]}" "${GAME_FLAGS[@]}" -c "$f" -o "$out"
done

echo "[4/6] link"
"${CXX[@]}" -mwindows -static-libgcc -static-libstdc++ \
  "$OBJ"/front/*.o "$OBJ"/core/*.o "$OBJ"/ymfm/*.o "$OBJ"/game/*.o \
  -L"$MINGW/lib" -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic -lSDL3 -lws2_32 -lwinmm \
  -Wl,--disable-dynamicbase -o "$OUT/ToeJamAndEarlRecompiled.exe"

echo "[5/6] package"
cp -f "$MINGW/bin/SDL3.dll" "$OUT/"
cp -f "$ROOT/third_party/SDL3-LICENSE.txt" "$OUT/SDL3-LICENSE.txt"
rm -f "$ZIP"
if command -v zip >/dev/null 2>&1; then
  (cd "$OUT" && zip -q -9 "$ZIP" ToeJamAndEarlRecompiled.exe SDL3.dll SDL3-LICENSE.txt)
else
  python3 - "$OUT" "$ZIP" <<'PY'
import sys, zipfile
from pathlib import Path
out, zip_path = Path(sys.argv[1]), Path(sys.argv[2])
with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for name in ("ToeJamAndEarlRecompiled.exe", "SDL3.dll", "SDL3-LICENSE.txt"):
        z.write(out / name, name)
PY
fi
echo "[6/6] done: $OUT/ToeJamAndEarlRecompiled.exe"
echo "        zip: $ZIP"
