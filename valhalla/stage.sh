#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Puts the engine's own files (shaders) into a ROM folder, as engine/base, and the
# licence text that valhalla pack asks for beside the folder.
#
#   valhalla/stage.sh ROM_FOLDER

set -euo pipefail
engine="$(cd "$(dirname "$0")/.." && pwd)"
rom="$1"
rm -rf "$rom/engine/base"
mkdir -p "$rom/engine"
cp -r "$engine/base" "$rom/engine/base"
python3 "$engine/valhalla/build_shaders.py" "$engine/base/vkprogs" "$rom/engine/base/vkprogs" \
	--backend "$engine/src/renderer/VulkanBackend.cpp"
cp "$engine/LICENSE" "$(dirname "$rom")/GPL-3.0-or-later.txt"
