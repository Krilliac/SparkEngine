"""Original Breakwater 07 gauge atlas. Pure Python geometry and hand-drawn glyph masks.
Run with one destination PNG argument. Coordinates use a 512x512 grid at 2x resolution.
"""

import argparse
import math
import struct
import zlib
from pathlib import Path


def render() -> bytes:
    W = 1024
    pixels = bytearray(4 * W * W)
    # Five-bit rows. No external fonts, media or glyph input.
    letters = {
        "A": [14, 17, 17, 31, 17, 17, 17],
        "C": [15, 16, 16, 16, 16, 16, 15],
        "D": [30, 17, 17, 17, 17, 17, 30],
        "E": [31, 16, 16, 30, 16, 16, 31],
        "G": [15, 16, 16, 23, 17, 17, 15],
        "I": [31, 4, 4, 4, 4, 4, 31],
        "L": [16, 16, 16, 16, 16, 16, 31],
        "M": [17, 27, 21, 21, 17, 17, 17],
        "N": [17, 25, 25, 21, 19, 19, 17],
        "O": [14, 17, 17, 17, 17, 17, 14],
        "P": [30, 17, 17, 30, 16, 16, 16],
        "R": [30, 17, 17, 30, 20, 18, 17],
        "S": [15, 16, 16, 14, 1, 1, 30],
        "T": [31, 4, 4, 4, 4, 4, 4],
        "Y": [17, 17, 10, 4, 4, 4, 4],
        "V": [17, 17, 17, 17, 17, 10, 4],
        "0": [14, 17, 19, 21, 25, 17, 14],
        "1": [4, 12, 4, 4, 4, 4, 14],
        "2": [30, 1, 1, 14, 16, 16, 31],
        "3": [30, 1, 1, 14, 1, 1, 30],
        "4": [2, 6, 10, 18, 31, 2, 2],
        "5": [31, 16, 16, 30, 1, 1, 30],
        "6": [15, 16, 16, 30, 17, 17, 14],
        "7": [31, 1, 2, 4, 8, 8, 8],
        "8": [14, 17, 17, 14, 17, 17, 14],
        "9": [14, 17, 17, 15, 1, 1, 30],
        "%": [25, 25, 2, 4, 8, 19, 19],
    }

    def pixel(x, y, c):
        i = 4 * (W * y + x)
        pixels[i : i + 4] = bytes(c)

    def box(x, y, w, h, c):
        x, y, w, h = [round(v * 2) for v in (x, y, w, h)]
        for j in range(y, y + h):
            i = 4 * (W * j + x)
            pixels[i : i + 4 * w] = bytes(c) * w

    def plate(x, y, w, h, cut, c):
        for row in range(2 * h):
            a = max(0, cut * 2 - row)
            b = max(0, cut * 2 - (2 * h - 1 - row))
            box(x + a / 2, y + row / 2, w - (a + b) / 2, 0.5, c)

    def word(x, y, text, step, c, spacing=1):
        for char in text:
            for j, row in enumerate(letters[char]):
                for i in range(5):
                    if row & 1 << (4 - i):
                        box(x + i * step, y + j * step, step, step, c)
            x += step * (5 + spacing)

    def ring(x, y, r, thick, c):
        for i in range(2 * (x - r), 2 * (x + r)):
            for j in range(2 * (y - r), 2 * (y + r)):
                if (
                    r - thick
                    <= math.hypot((i + 0.5) * 0.5 - x, (j + 0.5) * 0.5 - y)
                    < r
                ):
                    pixel(i, j, c)

    white = (255, 255, 255, 255)
    ink = (12, 20, 28, 247)
    rail = (115, 139, 153, 255)
    text = (218, 233, 241, 255)

    def slots(x, y, count, c):
        n = 200 // count
        for k in range(count):
            box(x + k * n + 1.5, y, n - 3, 8, c)

    def panel(col, row, kind, label, value, count):
        x = 16 + col * 256
        y = 4 + row * 56
        plate(x, y, 224, 48, 9, (6, 12, 21, 245))
        plate(x + 1, y + 1, 222, 46, 8, rail)
        plate(x + 2, y + 2, 220, 44, 7, ink)
        box(x + 14, y + 1, 26, 1, white)
        if kind == "ammo":
            for step in range(3):
                u = x + 13 + step * 6
                box(u + 1, y + 10, 2, 2, text)
                box(u, y + 12, 4, 10, text)
                box(u, y + 23, 4, 2, text)
        elif kind == "target":
            ring(x + 21, y + 17, 8, 1.5, text)
            ring(x + 21, y + 17, 3, 3, text)
            for i in [-1, 1]:
                box(x + 20, y + 15.5 + 8 * i, 2, 3, text)
                box(x + 19.5 + 8 * i, y + 16, 3, 2, text)
        word(x + 40, y + 10, label, 2, text, 2)
        if value:
            step = 2.5 if len(value) <= 4 else 2
            word(
                x + 211 - step * (6 * len(value) - 1),
                y + (34 - step * 7) / 2,
                value,
                step,
                white,
            )
        slots(x + 12, y + 31, count, (62, 79, 91, 255))

    for i in range(9):
        panel(0, i, "ammo", "AMMO" if i else "RELOAD", f"{i:02d}" if i else "R", 8)
    for i in range(5):
        panel(
            1,
            i,
            "target",
            "TARGET" if i else "CLEAR",
            f"{25 * i}%" if i else "ENTER",
            4,
        )
    panel(1, 5, "refresh", "RELOADING", "", 8)
    panel(1, 6, "ammo", "EMPTY", "ENTER", 8)
    # Separated strips for left-anchored UV cropping. The mask is tinted at draw time.
    slots(284, 460, 8, white)
    slots(284, 480, 4, white)

    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data))
        )

    assert len(pixels) == 4 * W * W
    raw = b"".join(b"\x00" + pixels[4 * W * i : 4 * W * (i + 1)] for i in range(W))
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", W, W, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw, 9))
        + chunk(b"IEND", b"")
    )
    return png


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    args.destination.write_bytes(render())
