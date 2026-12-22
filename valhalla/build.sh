#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds openETQW as a Valhalla ROM. See valhalla/README.md.
#   valhalla/build.sh [cmake target...]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; engine="$(dirname "$here")"; top="$(dirname "$engine")"
first() { for d in "$@"; do [ -e "$d" ] && { echo "$d"; return; }; done; }
: "${OPENETQW_GAME_REPO:=$(first "$top/openETQW-game" "$top/openetqw-game")}"
: "${VALHALLA:=$(first "$top/valhalla")}"
: "${WASI_SDK:=$(first "$top"/deps/wasi-sdk-33* /opt/wasi-sdk)}"
: "${GL_HEADERS:=/usr/include}"
: "${VULKAN_HEADERS:=/usr/include}"
: "${BUILD_DIR:=$engine/builddir-valhalla}"
: "${BUILD_TYPE:=Release}"
[ -d "$OPENETQW_GAME_REPO" ] || { echo "set OPENETQW_GAME_REPO to the openETQW-game checkout" >&2; exit 1; }
[ -f "$VALHALLA/guest/sdk-c/valhalla.h" ] || { echo "set VALHALLA to a valhalla checkout" >&2; exit 1; }
[ -d "$WASI_SDK/share/wasi-sysroot/lib/wasm32-wasip1/eh" ] || {
	echo "set WASI_SDK to wasi-sdk 33 or newer (its C++ library has exceptions)" >&2; exit 1; }
[ -f "$GL_HEADERS/GL/gl.h" ] || { echo "GL/gl.h not found: install libgl-dev or set GL_HEADERS" >&2; exit 1; }
[ -f "$VULKAN_HEADERS/vulkan/vulkan.h" ] || {
	echo "vulkan/vulkan.h not found: install libvulkan-dev or set VULKAN_HEADERS" >&2; exit 1; }

mkdir -p "$BUILD_DIR/deps/gl" "$BUILD_DIR/deps/vulkan"
ln -sfn "$VULKAN_HEADERS/vulkan" "$BUILD_DIR/deps/vulkan/vulkan"
ln -sfn "$VULKAN_HEADERS/vk_video" "$BUILD_DIR/deps/vulkan/vk_video"
# only GL's constants are used; the rest of the host's headers must stay out of a wasm build
ln -sfn "$GL_HEADERS/GL" "$BUILD_DIR/deps/gl/GL"; ln -sfn "$GL_HEADERS/KHR" "$BUILD_DIR/deps/gl/KHR"
zlib="$BUILD_DIR/deps/zlib-1.3.1"
if [ ! -f "$zlib/zlib.h" ]; then
	curl -fsSL -o "$zlib.tgz" https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
	echo "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23  $zlib.tgz" | sha256sum -c --quiet -
	tar -xzf "$zlib.tgz" -C "$BUILD_DIR/deps"
fi
cmake -S "$here" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
	-DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DWASI_SDK_PREFIX="$WASI_SDK" \
	-DOPENETQW_GAME_REPO="$OPENETQW_GAME_REPO" -DVALHALLA_SDK_C="$VALHALLA/guest/sdk-c" \
	-DZLIB_SOURCE="$zlib" -DGL_HEADERS="$BUILD_DIR/deps/gl" \
	-DVULKAN_HEADERS="$BUILD_DIR/deps/vulkan" >"$BUILD_DIR/configure.log" 2>&1 || {
	tail -30 "$BUILD_DIR/configure.log" >&2; exit 1; }
if [ $# -gt 0 ]; then cmake --build "$BUILD_DIR" --target "$@"; else cmake --build "$BUILD_DIR"; fi
