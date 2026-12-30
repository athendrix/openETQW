#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Packs the built client as an engine ROM, without any game data. See README.md.
# With --session, the server and client halves for Valhalla's lobbies instead.
# With --converter, a converter rune that holds the engine and makes the finished game from
# the player's folder (convert.c); this needs the WASI SDK, as build.sh does.
#
#   valhalla/pack.sh [--converter] [--session] [openetqw.hall]
#
# The ROM carries its source, as the GPL asks: both repositories' committed files.

set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; engine="$(dirname "$here")"; top="$(dirname "$engine")"
: "${VALHALLA_CLI:=valhalla}"
: "${BUILD_DIR:=$engine/builddir-valhalla}"
if [ -z "${OPENETQW_GAME_REPO:-}" ]; then
	for d in "$top/openETQW-game" "$top/openetqw-game"; do [ -d "$d" ] && OPENETQW_GAME_REPO="$d"; done
fi
rom=rom modules=(--wasm "$BUILD_DIR/openetqw_client.wasm") targets=openetqw_client
title="Enemy Territory: QUAKE Wars" kind="" id=openetqw.enemy-territory-quake-wars converter=
if [ "${1:-}" = --converter ]; then
	shift
	converter=1
	: "${WASI_SDK:=$(ls -d "$top"/deps/wasi-sdk-33* /opt/wasi-sdk 2>/dev/null | head -1)}"
fi
if [ "${1:-}" = --session ]; then
	shift
	title="ETQW Match" kind="match-" id=openetqw-match.etqw-match
	rom=rom-session targets="openetqw_session_server openetqw_session_client"
	modules=(--server "$BUILD_DIR/openetqw_session_server.wasm" --client "$BUILD_DIR/openetqw_session_client.wasm")
fi
out="$(realpath -m "${1:-openetqw.hall}")"
work="$BUILD_DIR/pack"
for t in $targets; do
	[ -f "$BUILD_DIR/$t.wasm" ] || { echo "build first: valhalla/build.sh $targets" >&2; exit 1; }
done
for repo in "$engine" "$OPENETQW_GAME_REPO"; do
	[ -z "$(git -C "$repo" status --porcelain)" ] ||
		echo "warning: $(basename "$repo") has uncommitted changes, which the packed source lacks" >&2
done

rm -rf "$work"
mkdir -p "$work/rom" "$work/source/openETQW" "$work/source/openETQW-game"
cp "$here/$rom/manifest.toml" "$work/rom/"
"$here/stage.sh" "$work/rom"
git -C "$engine" archive HEAD | tar -xf - -C "$work/source/openETQW"
git -C "$OPENETQW_GAME_REPO" archive HEAD | tar -xf - -C "$work/source/openETQW-game"
if [ -n "$converter" ]; then
	# what the engine ROM would hold, as plain files, and a manifest without [engine]
	mkdir "$work/converter"
	mv "$work/rom" "$work/converter/rom"
	if [ -n "$kind" ]; then
		cp "$BUILD_DIR/openetqw_session_server.wasm" "$work/converter/rom/server.wasm"
		cp "$BUILD_DIR/openetqw_session_client.wasm" "$work/converter/rom/client.wasm"
	else
		cp "$BUILD_DIR/openetqw_client.wasm" "$work/converter/rom/main.wasm"
	fi
	manifest="$work/converter/rom/manifest.toml"
	# the id and name valhalla bind would give it: saves belong to the id
	sed -i -e '/^\[engine\]/,$d' -e "s|^id = .*|id = \"$id\"|" -e "0,/^name = /s|^name = .*|name = \"$title\"|" \
		-e '/^license = /d' -e 's|^description = "Enemy Territory.*|description = "Made from your own copy of the game."|' "$manifest"
	version="$(sed -n 's/^version = "\(.*\)"$/\1/p' "$manifest" | head -1)"
	sed -e "s|@kind@|$kind|" -e "s|@title@|$title|" -e "s|@version@|$version|" "$here/converter.toml" > "$work/converter/manifest.toml"
	"$WASI_SDK/bin/clang" --target=wasm32-wasip1 -std=c11 -O2 -Wall -Wextra -Werror -Wl,--strip-all \
		"$here/convert.c" -o "$work/converter/convert.wasm"
	mv "$work/converter" "$work/rom"
	modules=()
fi
"$VALHALLA_CLI" pack "$work/rom" "${modules[@]}" \
	--license-file "$work/GPL-3.0-or-later.txt" --source "$work/source" -o "$out"
