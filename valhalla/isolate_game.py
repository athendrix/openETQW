#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep the game module's symbols apart from the engine's in one WebAssembly module.

On the desktop the game is a dynamic library: it has its own idLib, and names both sides
define (common, cvarSystem, idStr, ...) never meet. A Valhalla ROM is one module, where
the linker would merge or refuse them. So every symbol the game's objects define gets the
prefix "game$", in the definitions and in the game's references to them; what the game
does not define (libc, libc++) keeps its name, and so does what --keep names.

Type information of the exceptions the engine throws through the game must stay one
object, since a catch compares its address: --keep takes "*" patterns for those.

  isolate_game.py --out DIR --keep PATTERN... -- OBJECT...

Reads and writes relocatable wasm objects (the "linking" and "import" sections, WebAssembly
tool conventions version 2).
"""

from __future__ import annotations

import argparse
import fnmatch
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

PREFIX = b"game$"
SYM_FUNCTION, SYM_DATA, SYM_GLOBAL, SYM_SECTION, SYM_TAG, SYM_TABLE = range(6)
UNDEFINED, EXPLICIT_NAME, BINDING_LOCAL = 0x10, 0x40, 0x02
SUB_SEGMENT_INFO, SUB_INIT_FUNCS, SUB_COMDAT, SUB_SYMBOLS = 5, 6, 7, 8


def uleb(data: bytes, at: int) -> tuple[int, int]:
    result = shift = 0
    while True:
        byte = data[at]
        at += 1
        result |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return result, at
        shift += 7


def to_uleb(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def name_at(data: bytes, at: int) -> tuple[bytes, int]:
    length, at = uleb(data, at)
    return data[at:at + length], at + length


def to_name(name: bytes) -> bytes:
    return to_uleb(len(name)) + name


def sections(data: bytes):
    if data[:8] != b"\0asm\1\0\0\0":
        raise ValueError("not a wasm object")
    at = 8
    while at < len(data):
        ident = data[at]
        size, body = uleb(data, at + 1)
        yield ident, data[body:body + size]
        at = body + size


def import_names(body: bytes) -> dict[int, list[bytes]]:
    """Field names of the imported functions, tables, globals and tags, by kind."""
    names: dict[int, list[bytes]] = {0: [], 1: [], 2: [], 3: [], 4: []}
    count, at = uleb(body, 0)
    for _ in range(count):
        _, at = name_at(body, at)
        field, at = name_at(body, at)
        kind = body[at]
        at += 1
        names[kind].append(field)
        if kind == 0:
            _, at = uleb(body, at)
        elif kind == 1:
            at += 1
            flags, at = uleb(body, at)
            _, at = uleb(body, at)
            if flags & 1:
                _, at = uleb(body, at)
        elif kind == 2:
            flags, at = uleb(body, at)
            _, at = uleb(body, at)
            if flags & 1:
                _, at = uleb(body, at)
        elif kind == 3:
            at += 2
        elif kind == 4:
            at += 1
            _, at = uleb(body, at)
    return names


IMPORT_KIND = {SYM_FUNCTION: 0, SYM_TABLE: 1, SYM_GLOBAL: 3, SYM_TAG: 4}


def walk_symbols(body: bytes, imports: dict[int, list[bytes]], rename):
    """Rewrites a symbol table; rename(name, defined, local) returns the new name."""
    count, at = uleb(body, 0)
    out = bytearray(to_uleb(count))
    for _ in range(count):
        kind = body[at]
        flags, at = uleb(body, at + 1)
        defined, local = not flags & UNDEFINED, (flags & 3) == BINDING_LOCAL
        if kind in IMPORT_KIND:
            index, at = uleb(body, at)
            if defined or flags & EXPLICIT_NAME:
                name, at = name_at(body, at)
                out += bytes([kind]) + to_uleb(flags) + to_uleb(index) + to_name(rename(name, defined, local))
            else:
                old = imports[IMPORT_KIND[kind]][index]
                new = rename(old, False, local)
                if new == old:
                    out += bytes([kind]) + to_uleb(flags) + to_uleb(index)
                else:
                    out += bytes([kind]) + to_uleb(flags | EXPLICIT_NAME) + to_uleb(index) + to_name(new)
        elif kind == SYM_DATA:
            name, at = name_at(body, at)
            out += bytes([kind]) + to_uleb(flags) + to_name(rename(name, defined, local))
            if defined:
                start = at
                for _ in range(3):
                    _, at = uleb(body, at)
                out += body[start:at]
        elif kind == SYM_SECTION:
            index, at = uleb(body, at)
            out += bytes([kind]) + to_uleb(flags) + to_uleb(index)
        else:
            raise ValueError(f"unknown symbol kind {kind}")
    return bytes(out)


def walk_comdats(body: bytes, rename):
    count, at = uleb(body, 0)
    out = bytearray(to_uleb(count))
    for _ in range(count):
        name, at = name_at(body, at)
        start = at
        _, at = uleb(body, at)
        entries, at = uleb(body, at)
        for _ in range(entries):
            _, at = uleb(body, at + 1)
        out += to_name(rename(name)) + body[start:at]
    return bytes(out)


def rewrite(data: bytes, symbol, comdat) -> bytes:
    imports: dict[int, list[bytes]] = {}
    out = bytearray(data[:8])
    for ident, body in sections(data):
        if ident == 2:
            imports = import_names(body)
        if ident == 0:
            section_name, at = name_at(body, 0)
            if section_name == b"linking":
                version, at = uleb(body, at)
                if version != 2:
                    raise ValueError(f"linking section version {version}")
                new = bytearray(to_name(section_name) + to_uleb(version))
                while at < len(body):
                    kind = body[at]
                    size, start = uleb(body, at + 1)
                    sub = body[start:start + size]
                    at = start + size
                    if kind == SUB_SYMBOLS:
                        sub = walk_symbols(sub, imports, symbol)
                    elif kind == SUB_COMDAT:
                        sub = walk_comdats(sub, comdat)
                    new += bytes([kind]) + to_uleb(len(sub)) + sub
                body = bytes(new)
        out += bytes([ident]) + to_uleb(len(body)) + body
    return bytes(out)


def defined_names(path: str) -> set[bytes]:
    names: set[bytes] = set()

    def symbol(name: bytes, defined: bool, local: bool) -> bytes:
        if defined and not local:
            names.add(name)
        return name

    rewrite(Path(path).read_bytes(), symbol, lambda name: name)
    return names


def process(job: tuple[str, str]) -> None:
    source, target = job
    data = Path(source).read_bytes()

    def symbol(name: bytes, defined: bool, local: bool) -> bytes:
        return PREFIX + name if not local and name in RENAME else name

    # a comdat group carries its leader's name; a group of a kept symbol stays shared
    result = rewrite(data, symbol, lambda name: name if kept(name) else PREFIX + name)
    out = Path(target)
    if not out.is_file() or out.read_bytes() != result:
        out.write_bytes(result)


KEEP: list[str] = []
RENAME: frozenset[bytes] = frozenset()


def kept(name: bytes) -> bool:
    text = name.decode("utf-8", "replace")
    return any(fnmatch.fnmatchcase(text, pattern) for pattern in KEEP)


def init_worker(keep: list[str], rename: frozenset[bytes]) -> None:
    global KEEP, RENAME
    KEEP, RENAME = keep, rename


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--keep", action="append", default=[])
    parser.add_argument("--list", type=Path, help="a file with one object path per line")
    parser.add_argument("--stamp", type=Path, help="write the new objects' paths here, one per line")
    parser.add_argument("objects", nargs="*")
    args = parser.parse_args()
    objects = list(args.objects)
    if args.list:
        objects += [line for line in args.list.read_text().replace(";", "\n").splitlines() if line]
    objects = [path for path in objects if not path.endswith(".pch")]  # CMake lists the precompiled header too
    args.out.mkdir(parents=True, exist_ok=True)
    init_worker(args.keep, frozenset())
    with ProcessPoolExecutor() as pool:
        names = set().union(*pool.map(defined_names, objects, chunksize=8))
    rename = frozenset(name for name in names if not kept(name))
    jobs = [(path, str(args.out / f"{index:04d}_{Path(path).name}")) for index, path in enumerate(objects)]
    with ProcessPoolExecutor(initializer=init_worker, initargs=(args.keep, rename)) as pool:
        list(pool.map(process, jobs, chunksize=8))
    if args.stamp:
        args.stamp.write_text("".join(target + "\n" for _, target in jobs))
    print(f"isolate_game: {len(objects)} objects, {len(rename)} symbols renamed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
