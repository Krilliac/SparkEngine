"""Draw the Relay instrument atlas from our own linework and 5 by 7 lettering.
Run with Python 3.12.10 and --out pointing at the Assets directory.
Coordinates are in half-resolution design units. No fonts or imaging libraries required.
"""

import argparse, struct, zlib
from pathlib import Path

SIDE = 1024
image = bytearray(SIDE * SIDE * 4)
font = {
    "A": "0e11111f111111",
    "B": "1e11111e11111e",
    "C": "0f10101010100f",
    "D": "1e11111111111e",
    "E": "1f10101e10101f",
    "F": "1f10101e101010",
    "G": "0f10101311110f",
    "H": "1111111f111111",
    "I": "0e04040404040e",
    "J": "0702020212120c",
    "K": "11121418141211",
    "L": "1010101010101f",
    "M": "111b1515111111",
    "N": "11191513111111",
    "O": "0e11111111110e",
    "P": "1e11111e101010",
    "Q": "0e11111115120d",
    "R": "1e11111e141211",
    "S": "0f10100e01011e",
    "T": "1f040404040404",
    "U": "1111111111110e",
    "V": "11111111110a04",
    "W": "1111111515150a",
    "X": "11110a040a1111",
    "Y": "11110a04040404",
    "Z": "1f01020408101f",
    "0": "0e11131519110e",
    "1": "040c140404040e",
    "2": "0e11010204081f",
    "5": "1f10101e01011e",
    "+": "0004041f040400",
    "%": "19190204081313",
    " ": "00000000000000",
}

ink = "080f22"
back = "14223b"
steel = "334566"
paper = "f3f7ff"
mint = "42efcd"
rose = "ff5774"
gold = "ffc04f"


def rect(x, y, w, h, c):
    x, y, w, h = (round(v * 2) for v in (x, y, w, h))
    assert x >= 0 and y >= 0 and x + w <= SIDE and y + h <= SIDE
    line = bytes.fromhex(c + "ff") * w
    for j in range(y, y + h):
        p = (j * SIDE + x) * 4
        image[p : p + w * 4] = line


def text(x, y, s, c, u=2):
    for char in s:
        for j, bits in enumerate(bytes.fromhex(font[char])):
            for i in range(5):
                if bits & (1 << (4 - i)):
                    rect(x + u * i, y + u * j, u, u, c)
        x += 6 * u


def panel(x, y, w, h, cut, c):
    for i in range(h * 2):
        offset = max(0, cut - 0.5 * (i if i < h else h * 2 - i - 1))
        rect(x + offset, y + i * 0.5, w - 2 * offset, 0.5, c)


def card(x, y, w, h, c):
    panel(x, y, w, h, 10, ink)
    panel(x + 1.5, y + 1.5, w - 3, h - 3, 9, steel)
    panel(x + 3, y + 3, w - 6, h - 6, 8, ink)
    rect(x + 12, y + 1.5, w * 0.35, 1.5, c)
    rect(x + w - 28, y + h - 3, 16, 1.5, c)


def field(x, y, w, c):
    rect(x, y, w, 8, c)
    for i in range(1, 10):
        rect(x + w * i / 10 - 1, y, 2, 8, ink)


def instrument(x, c, title, sub):
    y = 8
    card(x, y, 196, 64, c)
    # Heading, rank marks and a 10-segment integrity track.
    text(x + 14, y + 10, title, paper, 2)
    text(x + 84, y + 13, "HP", "9daec9", 1.5)
    for i in range(3):
        for j in range(10):
            rect(x + 163 + i * 7 - j * 0.5, y + 11 + j, 4, 1, c if i == 0 else steel)
    field(x + 13, y + 30, 170, steel)
    text(x + 13, y + 44, sub, c, 1.5)
    rect(x + 70, y + 47, 113, 5, steel)


instrument(8, mint, "KITE", "SHIFT")
instrument(220, rose, "RAZOR", "STRIKE")

# Independent horizontal masks. Cropping the right UV reveals partial segments without
# stretching the left edge, so sprite scale never encodes the remaining duration.
for y, c in [(84, mint), (102, rose)]:
    field(8, y, 170, c)
for y, c in [(84, mint), (102, rose)]:
    rect(220, y, 113, 5, c)
for i, (key, msg, c) in enumerate(
    [
        ("01", "REACH CELL", gold),
        ("F", "BOOST +50%", gold),
        ("02", "GET CLOSER", mint),
        ("SPACE", "FIRE", rose),
        ("R", "WIN   REPLAY", mint),
        ("R", "DOWN  RETRY", rose),
        ("02", "FLANK COVER", gold),
    ]
):
    x = 8
    y = 124 + i * 52
    card(x, y, 248, 44, c)
    panel(x + 10, y + 8, 72, 28, 5, c)
    text(x + 10 + (74 - 12 * len(key)) // 2, y + 15, key, ink)
    text(x + 92 + (146 - 12 * len(msg)) // 2, y + 15, msg, paper)


def chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))


def write(out):
    folder = Path(out) / "Textures" / "Switchyard"
    folder.mkdir(exist_ok=True, parents=True)
    header = struct.pack(">IIBBBBB", SIDE, SIDE, 8, 6, 0, 0, 0)
    stride = 4 * SIDE
    rows = b"".join(b"\0" + image[i : i + stride] for i in range(0, len(image), stride))
    data = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(rows, 9))
        + chunk(b"IEND", b"")
    )
    (folder / "relay.png").write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True)
    write(parser.parse_args().out)
