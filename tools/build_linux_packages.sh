#!/bin/bash
# Build both Linux release packages: AppImage and Flatpak bundle.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
tools/build_appimage.sh
tools/build_flatpak.sh
