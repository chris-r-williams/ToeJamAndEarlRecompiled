#!/bin/bash
# Build the x86-64 Linux AppImage with the bundled frontend + private 32-bit
# helper runtime. Requires an existing `make` build under build/.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

APP_ID="io.github.chris_r_williams.ToeJamAndEarlRecompiled"
OUT="$ROOT/build/ToeJamAndEarlRecompiled-x86_64.AppImage"
WORK="$ROOT/build/appimage"
APPDIR="$WORK/AppDir"

for f in build/tje_recompiled build/lib32/tje_core32 build/lib32/ld-linux.so.2 \
         build/lib64/libSDL3.so.0 assets/tje_icon_16.png assets/tje_icon_512.png \
         packaging/AppRun "packaging/$APP_ID.desktop" \
         "packaging/$APP_ID.metainfo.xml"; do
    if [ ! -e "$f" ]; then
        echo "error: missing $f (run 'make' first)" >&2
        exit 1
    fi
done

rm -rf "$WORK"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib/x86_64-linux-gnu" \
         "$APPDIR/usr/lib/tje/lib32" "$APPDIR/usr/share/applications" \
         "$APPDIR/usr/share/metainfo" "$APPDIR/usr/share/licenses/tje"

install -m 0755 build/tje_recompiled "$APPDIR/usr/bin/tje_recompiled"
cp -a build/lib64/libSDL3.so* "$APPDIR/usr/lib/x86_64-linux-gnu/"
cp -a build/lib32/. "$APPDIR/usr/lib/tje/lib32/"
rm -f "$APPDIR/usr/lib/tje/lib32/.stamp"

install -m 0755 packaging/AppRun "$APPDIR/AppRun"
install -m 0644 "packaging/$APP_ID.desktop" "$APPDIR/$APP_ID.desktop"
install -m 0644 "packaging/$APP_ID.desktop" "$APPDIR/usr/share/applications/$APP_ID.desktop"
install -m 0644 "packaging/$APP_ID.metainfo.xml" "$APPDIR/usr/share/metainfo/$APP_ID.metainfo.xml"

for size in 16 24 32 48 64 128 256 512; do
    icon="assets/tje_icon_${size}.png"
    if [ ! -f "$icon" ]; then
        echo "error: missing $icon" >&2
        exit 1
    fi
    mkdir -p "$APPDIR/usr/share/icons/hicolor/${size}x${size}/apps"
    install -m 0644 "$icon" "$APPDIR/usr/share/icons/hicolor/${size}x${size}/apps/$APP_ID.png"
done
install -m 0644 assets/tje_icon_256.png "$APPDIR/$APP_ID.png"
install -m 0644 assets/tje_icon_256.png "$APPDIR/.DirIcon"

install -m 0644 LICENSE "$APPDIR/usr/share/licenses/tje/LICENSE"
install -m 0644 third_party/SDL3-LICENSE.txt "$APPDIR/usr/share/licenses/tje/SDL3-LICENSE.txt"
install -m 0644 third_party/ymfm/LICENSE "$APPDIR/usr/share/licenses/tje/ymfm-LICENSE"

resolve_appimagetool() {
    if [ -n "${APPIMAGETOOL:-}" ]; then
        echo "$APPIMAGETOOL"
        return
    fi
    if command -v appimagetool >/dev/null 2>&1; then
        command -v appimagetool
        return
    fi
    local tool_dir="$ROOT/.sdk/tools"
    local appimage="$tool_dir/appimagetool-x86_64.AppImage"
    local extracted="$tool_dir/appimagetool-squashfs/squashfs-root/AppRun"
    mkdir -p "$tool_dir"
    if [ ! -x "$appimage" ]; then
        echo "[appimage] downloading appimagetool" >&2
        curl -L --fail --retry 3 -o "$appimage" \
            "https://github.com/AppImage/AppImageKit/releases/download/continuous/appimagetool-x86_64.AppImage"
        chmod +x "$appimage"
    fi
    if [ ! -x "$extracted" ]; then
        rm -rf "$tool_dir/appimagetool-squashfs"
        mkdir -p "$tool_dir/appimagetool-squashfs"
        (cd "$tool_dir/appimagetool-squashfs" && "$appimage" --appimage-extract >/dev/null)
    fi
    echo "$extracted"
}

TOOL=$(resolve_appimagetool)
echo "[appimage] packaging $OUT"
rm -f "$OUT"
ARCH=x86_64 "$TOOL" --no-appstream "$APPDIR" "$OUT"
chmod +x "$OUT"
echo "[appimage] wrote $OUT"
