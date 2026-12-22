#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the picture test_render.sh takes of the renderer's test scene: 2D colours, the
lit box, the lit floor and the box's shadow on it, each at a point well inside its area.

  check_render.py PICTURE.png
"""

import struct
import sys
import zlib


def read_png(path):
    """(width, height, pixel(x, y) -> (r, g, b)) of an 8-bit RGB or RGBA picture."""
    data = open(path, "rb").read()
    at, body, header = 8, b"", None
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        chunk = data[at + 8:at + 8 + size]
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", chunk)
        elif kind == b"IDAT":
            body += chunk
        at += size + 12
    width, height, depth, colour, _, _, interlace = header
    if depth != 8 or colour not in (2, 6) or interlace:
        raise SystemExit(f"{path}: not an 8-bit RGB picture")
    n = 3 if colour == 2 else 4
    raw, rows, last = zlib.decompress(body), [], bytearray(width * n)
    for y in range(height):
        start = y * (width * n + 1)
        method, row = raw[start], bytearray(raw[start + 1:start + 1 + width * n])
        for i in range(len(row)):
            a = row[i - n] if i >= n else 0
            b = last[i]
            c = last[i - n] if i >= n else 0
            if method == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                add = a if pa <= pb and pa <= pc else b if pb <= pc else c
            else:
                add = (0, a, b, (a + b) // 2)[method]
            row[i] = (row[i] + add) & 255
        rows.append(row)
        last = row
    return width, height, lambda x, y: tuple(rows[y][x * n:x * n + 3])


def main():
    width, height, at = read_png(sys.argv[1])
    if (width, height) != (1280, 720):
        raise SystemExit(f"check_render: {width}x{height}, not 1280x720")
    box, lit, shadow = at(555, 340), at(505, 440), at(840, 400)
    checks = {
        "red square": (at(45, 45), at(45, 45) == (255, 0, 0)),
        "green square": (at(120, 45), at(120, 45) == (0, 255, 0)),
        "blue square": (at(195, 45), at(195, 45) == (0, 0, 255)),
        "half-transparent bar": (at(400, 45), max(at(400, 45)) < 10),
        "background": (at(900, 100), max(at(900, 100)) < 30),
        "lit box": (box, box[0] > 150 and box[0] > 1.5 * box[1] > 1.5 * box[2]),
        "lit floor": (lit, min(lit) > 120),
        "shadow on the floor": (shadow, 40 < min(shadow) and max(shadow) < 90),
    }
    bad = [name for name, (_, good) in checks.items() if not good]
    for name, (colour, good) in checks.items():
        print(f"  {'ok ' if good else 'BAD'} {name}: {colour}")
    if bad:
        raise SystemExit(f"check_render: wrong: {', '.join(bad)}")


if __name__ == "__main__":
    main()
