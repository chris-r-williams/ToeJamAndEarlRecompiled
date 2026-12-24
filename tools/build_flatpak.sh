#!/bin/bash
# Build the x86-64 Flatpak single-file bundle against the Freedesktop runtime.
# Requires an existing `make` build under build/.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

APP_ID="io.github.chris_r_williams.ToeJamAndEarlRecompiled"
FREEDESKTOP_VERSION="${FREEDESKTOP_VERSION:-26.08}"
BRANCH="${FLATPAK_BRANCH:-stable}"
OUT="$ROOT/build/ToeJamAndEarlRecompiled-x86_64.flatpak"
WORK="$ROOT/build/flatpak"
BUILD="$WORK/build"
REPO="$WORK/repo"

for f in build/tje_recompiled build/lib32/tje_core32 build/lib32/ld-linux.so.2 \
         build/lib64/libSDL3.so.0 assets/tje_icon_16.png assets/tje_icon_512.png \
         "packaging/$APP_ID.desktop" "packaging/$APP_ID.metainfo.xml"; do
    if [ ! -e "$f" ]; then
        echo "error: missing $f (run 'make' first)" >&2
        exit 1
    fi
done

find_flatpak() {
    if [ -n "${FLATPAK:-}" ]; then
        echo "$FLATPAK"
        return
    fi
    if command -v flatpak >/dev/null 2>&1; then
        command -v flatpak
        return
    fi
    # Toolbx/container fallback: run the host's flatpak with the host loader.
    if [ -x /run/host/usr/bin/flatpak ] && [ -x /run/host/lib64/ld-linux-x86-64.so.2 ]; then
        echo "host"
        return
    fi
    return 1
}

host_validator() {
    local helper="$WORK/host-tools/flatpak-validate-icon"
    if [ ! -x "$helper" ]; then
        mkdir -p "$WORK/host-tools"
        cat >"$helper" <<'PY'
#!/usr/bin/env python3
import struct
import sys

args = [a for a in sys.argv[1:] if not a.startswith('--')]
if len(args) < 3:
    sys.exit(1)
max_w, max_h, path = int(args[0]), int(args[1]), args[2]
with open(path, 'rb') as f:
    data = f.read(24)
if len(data) < 24 or data[:8] != b'\x89PNG\r\n\x1a\n' or data[12:16] != b'IHDR':
    sys.exit(1)
width, height = struct.unpack('>II', data[16:24])
sys.exit(0 if width == height and width <= max_w and height <= max_h else 1)
PY
        chmod +x "$helper"
    fi
    echo "$helper"
}

run_flatpak() {
    if [ "$FLATPAK_KIND" = "host" ]; then
        if [ -x /usr/libexec/flatpak-validate-icon ]; then
            /run/host/lib64/ld-linux-x86-64.so.2 \
                --library-path /run/host/usr/lib64:/run/host/lib64 \
                /run/host/usr/bin/flatpak "$@"
        else
            # Toolbx/container: host libs are visible under /run/host, but the
            # helper expects /usr/libexec/flatpak-validate-icon. Supply a
            # namespace-local validator wrapper for the icon size/PNG check.
            local validator
            validator=$(host_validator)
            unshare -rm bash -c '
                set -e
                mount -t tmpfs tmpfs /usr/libexec
                cp "$1" /usr/libexec/flatpak-validate-icon
                chmod +x /usr/libexec/flatpak-validate-icon
                shift
                exec /run/host/lib64/ld-linux-x86-64.so.2 \
                    --library-path /run/host/usr/lib64:/run/host/lib64 \
                    /run/host/usr/bin/flatpak "$@"
            ' bash "$validator" "$@"
        fi
    else
        "$FLATPAK_KIND" "$@"
    fi
}

if ! FLATPAK_KIND=$(find_flatpak); then
    echo "error: flatpak CLI not found (set FLATPAK=/path/to/flatpak)" >&2
    exit 1
fi

rm -rf "$WORK"
mkdir -p "$BUILD/files/bin" "$BUILD/files/lib/x86_64-linux-gnu" \
         "$BUILD/files/lib/tje/lib32" "$BUILD/files/share/applications" \
         "$BUILD/files/share/metainfo" "$BUILD/files/share/licenses/tje"
mkdir -p "$REPO"

install -m 0755 build/tje_recompiled "$BUILD/files/bin/tje_recompiled"
cp -a build/lib64/libSDL3.so* "$BUILD/files/lib/x86_64-linux-gnu/"
cp -a build/lib32/. "$BUILD/files/lib/tje/lib32/"
rm -f "$BUILD/files/lib/tje/lib32/.stamp"

install -m 0644 "packaging/$APP_ID.desktop" "$BUILD/files/share/applications/$APP_ID.desktop"
install -m 0644 "packaging/$APP_ID.metainfo.xml" "$BUILD/files/share/metainfo/$APP_ID.metainfo.xml"
for size in 16 24 32 48 64 128 256 512; do
    icon="assets/tje_icon_${size}.png"
    if [ ! -f "$icon" ]; then
        echo "error: missing $icon" >&2
        exit 1
    fi
    mkdir -p "$BUILD/files/share/icons/hicolor/${size}x${size}/apps"
    install -m 0644 "$icon" "$BUILD/files/share/icons/hicolor/${size}x${size}/apps/$APP_ID.png"
done
install -m 0644 LICENSE "$BUILD/files/share/licenses/tje/LICENSE"
install -m 0644 third_party/SDL3-LICENSE.txt "$BUILD/files/share/licenses/tje/SDL3-LICENSE.txt"
install -m 0644 third_party/ymfm/LICENSE "$BUILD/files/share/licenses/tje/ymfm-LICENSE"

cat >"$BUILD/metadata" <<EOF
[Application]
name=$APP_ID
runtime=org.freedesktop.Platform/x86_64/$FREEDESKTOP_VERSION
sdk=org.freedesktop.Sdk/x86_64/$FREEDESKTOP_VERSION
command=tje_recompiled
EOF

echo "[flatpak] finalizing build tree"
run_flatpak build-finish --command=tje_recompiled \
    --share=network --share=ipc \
    --socket=x11 --socket=wayland --socket=fallback-x11 --socket=pulseaudio \
    --device=dri --filesystem=host:ro "$BUILD"

echo "[flatpak] exporting to local OSTree repo"
run_flatpak build-export --arch=x86_64 --disable-sandbox --no-update-summary \
    "$REPO" "$BUILD" "$BRANCH"

echo "[flatpak] creating bundle $OUT"
rm -f "$OUT"
run_flatpak build-bundle --arch=x86_64 "$REPO" "$OUT" "$APP_ID" "$BRANCH"
echo "[flatpak] wrote $OUT"
