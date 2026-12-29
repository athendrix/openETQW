#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs both halves of openETQW in a Valhalla session and sends packets of many sizes from
# each player to the server and back, through the engine's own network class; also checks that
# the lobby's settings reach the server and each player's name their client. Then one process
# hosts and another joins it over UDP on this machine: the joiner's packets must arrive too, and
# the host's rank. Needs no game data, but a GPU or a software Vulkan driver.
# Needs a build: valhalla/build.sh openetqw_session_server openetqw_session_client
#
#   VALHALLA_CLI=path/to/valhalla valhalla/test_session.sh
#
# PLAYERS (default 2) share the screen, each with a client of their own. PORT (default 47911) is the host's.

set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${VALHALLA_CLI:=valhalla}"
: "${BUILD_DIR:=$(dirname "$here")/builddir-valhalla}"
: "${PLAYERS:=2}"
: "${PORT:=47911}"
work="$BUILD_DIR/session-test"

rm -rf "$work"
mkdir -p "$work/rom/assets" "$work/saves"
# without [engine] it is an ordinary ROM, which can hold its own data
sed '/^\[engine\]/,$d' "$here/rom-session/manifest.toml" > "$work/rom/manifest.toml"
cp "$here/../LICENSE" "$work/GPL-3.0-or-later.txt"
# both halves read this one: the server too sees the whole ROM
echo "sessionTest +spawnServer valley" > "$work/rom/assets/valhalla.txt"
"$VALHALLA_CLI" pack "$work/rom" --server "$BUILD_DIR/openetqw_session_server.wasm" \
	--client "$BUILD_DIR/openetqw_session_client.wasm" --license-file "$work/GPL-3.0-or-later.txt" \
	--source "$here" -o "$work/session-test.hall" > "$work/pack.log" 2>&1 || { cat "$work/pack.log" >&2; exit 1; }
"$VALHALLA_CLI" run "$work/session-test.hall" --players "$PLAYERS" --frames 300 --saves-dir "$work/saves" \
	--set map=Quarry --set mode=Stopwatch --set fill=12 --set bot_skill=Expert --set time_limit=30 --set team_damage=false \
	--guest-debug > "$work/run.log" 2>&1 || { cat "$work/run.log" >&2; exit 1; }
grep "session test:" "$work/run.log" || true
good="$(grep -c "session test: 28 of 28 packets returned, 0 wrong" "$work/run.log" || true)"
[ "$good" = "$PLAYERS" ] || { echo "test_session: $good of $PLAYERS players got every packet back, see $work/run.log" >&2; exit 1; }
match="match: quarry, sdGameRulesStopWatch, 12 players and bots, skill 2, 30 minutes, team damage 0"
grep "match:" "$work/run.log" || true
grep -qF "$match" "$work/run.log" || { echo "test_session: the lobby's settings did not reach the server" >&2; exit 1; }
names="$(grep -o "session test: seat [0-9]* is ..*" "$work/run.log" | sort -u | wc -l)"
[ "$names" = "$PLAYERS" ] || { echo "test_session: $names of $PLAYERS players know their name" >&2; exit 1; }

"$VALHALLA_CLI" play "$work/session-test.hall" --port "$PORT" --no-nearby --key "$work/host.key" --client-log \
	--frames 1200 > "$work/host.log" 2>&1 &
host=$!
trap 'kill "$host" 2>/dev/null || true' EXIT
for _ in $(seq 100); do grep -q "listening on UDP" "$work/host.log" && break; sleep 0.1; done
"$VALHALLA_CLI" play "$work/session-test.hall" --join "127.0.0.1:$PORT" --no-host --no-nearby --key "$work/join.key" \
	--client-log --frames 420 > "$work/join.log" 2>&1 || { cat "$work/join.log" >&2; exit 1; }
wait "$host" || { cat "$work/host.log" >&2; exit 1; }
grep "session test:" "$work/host.log" "$work/join.log" | sed "s|^$work/||" || true
for log in host join; do
	grep -q "session test: 28 of 28 packets returned, 0 wrong" "$work/$log.log" || { echo "test_session: the $log process did not get every packet back, see $work/$log.log" >&2; exit 1; }
done
grep -q "session test: seat 0 has rank 4" "$work/host.log" || { echo "test_session: the host is not its owner" >&2; exit 1; }
grep -q "session test: seat 1 has rank 0" "$work/host.log" || { echo "test_session: the joiner's rank is not 0" >&2; exit 1; }
echo "test_session: ok"
