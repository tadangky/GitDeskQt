#!/usr/bin/env bash
# Build GitDesk Qt on Linux (or macOS).
#
# Ubuntu/Debian 24.04+:  sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-svg-dev git qtkeychain-qt6-dev
# Fedora:                sudo dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel qt6-qtsvg-devel git qtkeychain-qt6-devel
# Arch:                  sudo pacman -S base-devel cmake ninja qt6-base qt6-svg git qtkeychain-qt6
#
# Without the qtkeychain package, CMake downloads QtKeychain 0.14.0 (hash-checked) and builds it;
# that needs pkg-config and libsecret (libsecret-1-dev / libsecret-devel / libsecret).
#
# Qt must be >= 6.4. If your distro ships an older Qt, install Qt from the online
# installer and run:  QT_DIR=~/Qt/6.12.0/gcc_64 ./build.sh
set -euo pipefail
cd "$(dirname "$0")"

GEN=()
command -v ninja >/dev/null 2>&1 && GEN=(-G Ninja)
PREFIX=()
[ -n "${QT_DIR:-}" ] && PREFIX=(-DCMAKE_PREFIX_PATH="$QT_DIR")

cmake -S . -B build-linux "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release "${PREFIX[@]}"
cmake --build build-linux --parallel

echo
echo "Done: $(pwd)/build-linux/GitDeskQt"
echo "Install (optional): sudo cmake --install build-linux"
