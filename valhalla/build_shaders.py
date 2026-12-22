#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The engine's Vulkan shaders as SPIR-V that Valhalla's WebGPU takes.

The desktop engine compiles base/vkprogs at run time. A ROM can't run a compiler, and
WebGPU lacks a few things Vulkan GLSL uses, so this rewrites each shader's source and
compiles it with glslangValidator. The layer that draws with them is
src/sys/valhalla/vh_vulkan.cpp; both sides know these rules:

  - A combined image sampler at binding B is a texture at 2B and a sampler at 2B + 1.
  - Push constants are a uniform block at set 2, binding 0 (a dynamic offset per draw).
  - That block starts with one vec4 of ours, vhFlip (so the push constants start at byte
    16); vhFlip.y is 1 or -1. A Vulkan viewport with a positive height puts y = -1 at the
    top, which WebGPU's viewports can't, so the vertex shader turns the picture over.
  - WebGPU has no 16-bit "scaled" vertex format: inPackedTexCoord arrives as integers.

  build_shaders.py SOURCE_DIR OUT_DIR      (writes OUT_DIR/<name>.spv for each shader)
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SAMPLER = re.compile(
    r"^layout\s*\(\s*(?:set\s*=\s*(\d+)\s*,\s*)?binding\s*=\s*(\d+)\s*\)\s*uniform\s+(sampler2D|samplerCube)\s+(\w+)\s*;", re.M)
PUSH = re.compile(r"layout\s*\(\s*push_constant\s*\)\s*uniform\s+(\w+)\s*\{(.*?)\}\s*(\w+)\s*;", re.S)
PACKED = re.compile(r"\bin\s+vec2\s+inPackedTexCoord\s*;")
# a helper that takes a sampler: "vec4 TexRect( sampler2D image, ..."
HELPER = re.compile(r"^(\w+\s+)(\w+)(\s*\(\s*)(sampler2D|samplerCube)\s+(\w+)", re.M)
MAIN = re.compile(r"\bvoid\s+main\s*\(\s*(void)?\s*\)")
# WGSL has neither isnan nor isinf: test the bits
NOT_FINITE = "".join(
    f"{b} {name}( {v} v ) {{ return {fn}( floatBitsToUint( v ) & {u}( 0x7fffffffu ), {u}( 0x7f800000u ) ); }}\n"
    for name, fn in (("vhIsNan", "greaterThan"), ("vhIsInf", "equal"))
    for b, v, u in (("bvec3", "vec3", "uvec3"), ("bvec4", "vec4", "uvec4"))) + (
    "bool vhIsNan( float v ) { return ( floatBitsToUint( v ) & 0x7fffffffu ) > 0x7f800000u; }\n"
    "bool vhIsInf( float v ) { return ( floatBitsToUint( v ) & 0x7fffffffu ) == 0x7f800000u; }\n")


def convert(text: str, vertex: bool) -> str:
    def sampler(m: re.Match) -> str:
        group, binding, kind, name = m.groups(default="0")
        texture = "texture2D" if kind == "sampler2D" else "textureCube"
        slot = 2 * int(binding)
        return (f"layout( set = {group}, binding = {slot} ) uniform {texture} {name}_vht; "
                f"layout( set = {group}, binding = {slot + 1} ) uniform sampler {name}_vhs;\n"
                f"#define {name} {kind}( {name}_vht, {name}_vhs )")

    helpers = [m.group(2) for m in HELPER.finditer(text)]
    names = [m.group(4) for m in SAMPLER.finditer(text)]

    def helper(m: re.Match) -> str:
        result, function, paren, kind, name = m.groups()
        texture = "texture2D" if kind == "sampler2D" else "textureCube"
        return (f"#define {name} {kind}( {name}_vht, {name}_vhs )\n"
                f"{result}{function}{paren}{texture} {name}_vht, sampler {name}_vhs")

    for function in helpers:
        for name in names:
            text = re.sub(rf"\b{function}\s*\(\s*{name}\b", f"{function}( {name}_vht, {name}_vhs", text)
    text = HELPER.sub(helper, text)
    text = SAMPLER.sub(sampler, text)
    instance = None

    def push(m: re.Match) -> str:
        nonlocal instance
        block, body, instance = m.groups()
        return f"layout( std140, set = 2, binding = 0 ) uniform {block} {{ vec4 vhFlip;{body}}} {instance};"

    text = PUSH.sub(push, text, count=1)
    if re.search(r"\bis(nan|inf)\s*\(", text):
        text = re.sub(r"\bisnan\s*\(", "vhIsNan(", text)
        text = re.sub(r"\bisinf\s*\(", "vhIsInf(", text)
        text = re.sub(r"(#version[^\n]*\n)", lambda m: m.group(1) + NOT_FINITE, text, count=1)
    if vertex:
        text = PACKED.sub("in ivec2 inPackedTexCoord_vhi;\n#define inPackedTexCoord vec2( inPackedTexCoord_vhi )", text)
        if instance is None:
            instance = "vhDraw"
            block = "layout( std140, set = 2, binding = 0 ) uniform VhDraw { vec4 vhFlip; } vhDraw;\n"
            text = MAIN.sub(lambda m: block + m.group(0), text, count=1)
        text = MAIN.sub("void vhMain()", text, count=1)
        text += f"\nvoid main() {{\n\tvhMain();\n\tgl_Position.y *= {instance}.vhFlip.y;\n}}\n"
    return text


# shaders the backend keeps in its own source: C string constants, by variable name
EMBEDDED = {"shadowVertGlsl": "world/shadow.vert", "shadowFragGlsl": "world/shadow.frag"}


def embedded(backend: Path) -> dict[str, str]:
    text = backend.read_text(encoding="utf-8")
    found = {}
    for variable, name in EMBEDDED.items():
        m = re.search(rf"const char\* {variable} =\s*(.*?);\n\n", text, re.S)
        if m is None:
            raise SystemExit(f"build_shaders: {variable} not found in {backend}")
        lines = [re.sub(r"^\s*//.*$", "", line) for line in m.group(1).splitlines()]
        parts = re.findall(r'"((?:[^"\\]|\\.)*)"', "\n".join(lines))
        found[name] = "".join(parts).encode().decode("unicode_escape")
    return found


def build(name: str, source: str, target: Path) -> str | None:
    vertex = name.endswith(".vert")
    text = convert(source, vertex)
    target.parent.mkdir(parents=True, exist_ok=True)
    result = subprocess.run(
        ["glslangValidator", "--stdin", "-S", "vert" if vertex else "frag", "-V", "--target-env", "vulkan1.1",
         "-o", str(target)],
        input=text, capture_output=True, text=True)
    return None if result.returncode == 0 else f"{name}:\n{result.stdout}{result.stderr}"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--backend", type=Path, help="VulkanBackend.cpp, for the shaders it holds itself")
    args = parser.parse_args()
    shaders = {p.relative_to(args.source).as_posix(): p.read_text(encoding="utf-8")
               for p in sorted(args.source.rglob("*")) if p.suffix in (".vert", ".frag")}
    if args.backend:
        shaders.update(embedded(args.backend))
    if not shaders:
        print(f"build_shaders: no shaders under {args.source}", file=sys.stderr)
        return 1
    with ThreadPoolExecutor() as pool:
        errors = [e for e in pool.map(
            lambda item: build(item[0], item[1], args.out / (item[0] + ".spv")), shaders.items()) if e]
    for error in errors:
        print(error, file=sys.stderr)
    print(f"build_shaders: {len(shaders) - len(errors)} of {len(shaders)} compiled")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
