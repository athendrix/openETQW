#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Packs the built client as an engine ROM, without any game data. See README.md.
# With --session, the server and client halves for Valhalla's lobbies instead.
#
#   valhalla/pack.sh [--session] [openetqw.hall]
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
if [ "${1:-}" = --session ]; then
	shift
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
"$VALHALLA_CLI" pack "$work/rom" "${modules[@]}" \
	--license-file "$work/GPL-3.0-or-later.txt" --source "$work/source" -o "$out"
