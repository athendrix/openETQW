#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs both halves of openETQW in a Valhalla session and sends packets of many sizes from
# each player to the server and back, through the engine's own network class. Needs no game
# data, but a GPU or a software Vulkan driver.
# Needs a build: valhalla/build.sh openetqw_session_server openetqw_session_client
#
#   VALHALLA_CLI=path/to/valhalla valhalla/test_session.sh
#
# PLAYERS (default 2) share the screen, each with a client of their own.

set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${VALHALLA_CLI:=valhalla}"
: "${BUILD_DIR:=$(dirname "$here")/builddir-valhalla}"
: "${PLAYERS:=2}"
work="$BUILD_DIR/session-test"

rm -rf "$work"
mkdir -p "$work/rom/assets" "$work/rom/server" "$work/saves"
cp "$here/rom-session/manifest.toml" "$work/rom/"
cp "$here/../LICENSE" "$work/GPL-3.0-or-later.txt"
echo "sessionTest" | tee "$work/rom/assets/valhalla.txt" > "$work/rom/server/valhalla.txt"
"$VALHALLA_CLI" pack "$work/rom" --server "$BUILD_DIR/openetqw_session_server.wasm" \
	--client "$BUILD_DIR/openetqw_session_client.wasm" --license-file "$work/GPL-3.0-or-later.txt" \
	--source "$here" -o "$work/session-test.hall" > "$work/pack.log" 2>&1 || { cat "$work/pack.log" >&2; exit 1; }
"$VALHALLA_CLI" run "$work/session-test.hall" --players "$PLAYERS" --frames 300 --saves-dir "$work/saves" \
	--guest-debug > "$work/run.log" 2>&1 || { cat "$work/run.log" >&2; exit 1; }
grep "session test:" "$work/run.log" || true
good="$(grep -c "session test: 28 of 28 packets returned, 0 wrong" "$work/run.log" || true)"
[ "$good" = "$PLAYERS" ] || { echo "test_session: $good of $PLAYERS players got every packet back, see $work/run.log" >&2; exit 1; }
echo "test_session: ok"
