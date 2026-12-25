#!/bin/bash
# Build the native Linux frontend/helper and both Linux release packages
# (AppImage and Flatpak bundle). build/tje_recompiled is left in place for
# local testing even though standalone executables are not release artifacts.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

echo "[linux] building native executable and 32-bit core helper"
make -j"$(nproc 2>/dev/null || echo 4)" all

tools/build_appimage.sh
tools/build_flatpak.sh
