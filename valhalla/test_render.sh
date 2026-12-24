#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Packs the client with generated test data in place of the game's, runs it for a few
# frames, saves the last one, the renderer's test scene (src/sys/valhalla/vh_rendertest.cpp),
# and checks its colours, lighting and shadow (check_render.py).
# Needs a build (valhalla/build.sh openetqw_client), the valhalla command, and a GPU or
# a software Vulkan driver.
#
#   VALHALLA_CLI=path/to/valhalla valhalla/test_render.sh [picture.png]
#
# The test box is wound clockwise, as the engine culls, so the test sets r_vkShadowFlipFaces;
# without it the box has no shadow, with native Vulkan too.
#
# FRAMES (default 8, each drawn) and EXTRA (more valhalla.txt words) change the run.

set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
engine="$(dirname "$here")"
: "${VALHALLA_CLI:=valhalla}"
: "${BUILD_DIR:=$engine/builddir-valhalla}"
picture="$(realpath -m "${1:-$BUILD_DIR/render-test.png}")"
work="$BUILD_DIR/render-test"

rm -rf "$work"
mkdir -p "$work/rom/assets" "$work/saves"
# without [engine] it is an ordinary ROM, which can hold its own data
sed '/^\[engine\]/,$d' "$here/rom/manifest.toml" > "$work/rom/manifest.toml"
"$here/stage.sh" "$work/rom"
cp -r "$here/test/base" "$work/rom/assets/base"
echo "// nothing" > "$work/rom/assets/base/default.cfg"
echo "+set fs_validateOfficialPaks 0 +set vh_renderTest 1 +set r_vkShadowFlipFaces 1 +set com_developer 1 ${EXTRA:-}" > "$work/rom/assets/valhalla.txt"
python3 - "$work/rom/assets/base/textures/vhtest" <<'PY'
import math, os, struct, sys

def tga(name, size, pixel):
    with open(os.path.join(folder, name + ".tga"), "wb") as f:
        f.write(struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, size[0], size[1], 32, 0x28))
        for y in range(size[1]):
            for x in range(size[0]):
                r, g, b = (max(0, min(255, int(c))) for c in pixel(x, y))
                f.write(bytes((b, g, r, 255)))

def light(x, y):
    level = 255 * max(0.0, 1.0 - math.hypot(x - 63.5, y - 63.5) / 63.0)
    return level, level, level

folder = sys.argv[1]
os.makedirs(folder)
maps = os.path.join(folder, "..", "..", "maps")
os.makedirs(maps)

def string(text):
    return struct.pack("<i", len(text)) + text.encode()

# the floor: one square, clockwise from above
model = string("_area0") + struct.pack("<3iB6f3i", 1, 0, 0, 0, -256, -256, 0, 256, 256, 0, 4, 6, 0)
for x, y in ((0, 0), (0, 1), (1, 1), (1, 0)):
    model += struct.pack("<i12f", 12, x * 512 - 256, y * 512 - 256, 0, x * 8, y * 8, 0, 0, 1, 1, 0, 0, 1)
    model += struct.pack("<i4B", 4, 255, 255, 255, 255)
model += struct.pack("<6i", 0, 1, 2, 0, 2, 3)
with open(os.path.join(maps, "vhtest.procb"), "wb") as f:
    f.write(string("mapProcFile010") + string("materials") + struct.pack("<i", 1) + string("textures/vhtest/floor"))
    f.write(string("model") + struct.pack("<i", len(model)) + model)
tga("checker", (64, 64), lambda x, y: (210, 210, 200) if (x // 32 + y // 32) % 2 else (90, 110, 90))
tga("box", (64, 64), lambda x, y: (40, 40, 40) if min(x, y, 63 - x, 63 - y) < 5 else (230, 120, 40))
tga("falloff", (64, 8), lambda x, y: (255 * math.sin(math.pi * (x + 0.5) / 64),) * 3)
tga("light", (128, 128), light)
PY

"$VALHALLA_CLI" pack "$work/rom" --wasm "$BUILD_DIR/openetqw_client.wasm" \
	--license-file "$work/GPL-3.0-or-later.txt" --source "$here" -o "$work/render-test.hall" > "$work/pack.log" 2>&1 ||
	{ cat "$work/pack.log" >&2; exit 1; }
"$VALHALLA_CLI" run "$work/render-test.hall" --frames "${FRAMES:-8}" --saves-dir "$work/saves" \
	--timing --guest-debug --screenshot "$picture" > "$work/run.log" 2>&1 || { cat "$work/run.log" >&2; exit 1; }
grep -v "ARB vertex shader" "$work/run.log"
if grep -qE "WebGPU error|Unhandled|ROM exited" "$work/run.log"; then
	echo "test_render: failed, see $work/run.log" >&2
	exit 1
fi
grep -q "text test: ok" "$work/run.log" || { echo "test_render: the menus' text formats fail" >&2; exit 1; }
# "valhalla run" names the player "Player 1"; the launcher gives the profile's name
grep -q "name test: Player 1" "$work/run.log" || { echo "test_render: the player's name is not Valhalla's" >&2; exit 1; }
python3 "$here/check_render.py" "$picture"
echo "test_render: $picture"
