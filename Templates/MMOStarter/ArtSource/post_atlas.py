"""Draw Lantern Post's three heraldic instruments and partial progress masks.
Original 5-by-7 letter forms shared with the Switchyard Relay starter.
No font, imaging library or external input is required. See ArtSource/README.md.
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


ink = "130f25"
violet = "2b2142"
inset = "1d152c"
brass = "98562b"
gold = "e1a244"
shine = "ffe98a"
cream = "fff3cd"
azure = "5ee3ff"
ember = "ff735d"
jade = "5ff3b8"
teal = "117ab1"
wine = "af2650"
muted = "caafd1"
steel = "554759"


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
    for i in range(round(h * 2)):
        offset = max(0, cut - 0.5 * (i if i < h else h * 2 - i - 1))
        rect(x + offset, y + i * 0.5, w - 2 * offset, 0.5, c)


def diamond(x, y, r, c):
    panel(x - r, y - r, r * 2, r * 2, r, c)


def centered(x, y, s, c, u):
    text(x - u * (len(s) * 6 - 1) / 2, y, s, c, u)


def frame(x, y, w, h):
    panel(x, y, w, h, 13, ink)
    panel(x + 1, y + 1, w - 2, h - 2, 12, brass)
    panel(x + 2, y + 2, w - 4, h - 4, 11, gold)
    panel(x + 3, y + 3, w - 6, h - 6, 10, violet)
    panel(x + 6, y + 6, w - 12, h - 12, 8, inset)
    for dx in (16, w - 16):
        diamond(x + dx, y + 3, 3, brass)
        diamond(x + dx, y + 3, 2, shine)
    rect(x + 29, y + 2, w - 58, 1, shine)
    rect(x + 27, y + h - 3, w - 54, 1, brass)


def meter(x, y, width, count, c):
    rect(x, y, width, 7, c)
    for i in range(1, count):
        rect(x + width * i / count - 1, y, 2, 7, ink)


def shield(x, y, base, c):
    # Split kite shield and four-point compass crest
    panel(x, y, 38, 48, 13, gold)
    panel(x + 2, y + 2, 34, 44, 12, ink)
    panel(x + 4, y + 4, 30, 40, 11, base)
    for i in range(19):
        rect(x + 19, y + 5 + i, min(14, 4 + i), 1, c)
    for i in range(15):
        rect(x + 19, y + 24 + i, 14 - i * 0.5, 1, c)
    diamond(x + 19, y + 22, 13, ink)
    diamond(x + 19, y + 22, 10, shine)
    diamond(x + 19, y + 22, 6, base)
    rect(x + 18, y + 6, 2, 29, shine)
    rect(x + 9, y + 21, 20, 2, shine)


for x, base, c, label in [(8, teal, azure, "AZURE"), (216, wine, ember, "EMBER")]:
    y = 8
    frame(x, y, 196, 68)
    shield(x + 12, y + 10, base, c)
    text(x + 60, y + 11, label, c, 2)
    for j, key in enumerate(("HP", "MP")):
        text(x + 60, y + 31 + 14 * j, key, cream, 1.5)
        meter(x + 83, y + 33 + 14 * j, 100, 5, steel)
    text(x + 151, y + 14, "1 2", muted, 1)
# Right card and independent action notices.
frame(8, 84, 196, 68)
centered(106, 96, "TRAINING BOT", cream, 2)
meter(25, 117, 162, 3, steel)
for i, (caption, c) in enumerate(
    [
        ("SPACE   STRIKE", ember),
        ("OUT OF RANGE", muted),
        ("BOT RETURNING", azure),
        ("GATE SEALED", gold),
        ("RESPAWNING", gold),
        ("POST SENT", jade),
        ("T   SEND POST", cream),
        ("PATH BLOCKED", muted),
    ]
):
    centered(308, 86 + 18 * i, caption, c, 1.5)

# Middle card, five lantern sockets and real state prompts.
frame(8, 160, 210, 68)
centered(113, 171, "LUMENREACH", gold, 1.5)
meter(28, 209, 170, 5, steel)
for i, (caption, c) in enumerate(
    [
        ("REACH BEACON", cream),
        ("HOLD E TO SEAL", azure),
        ("E   SEALING", jade),
        ("R   REPLAY", gold),
        ("RETURNING", ember),
        ("R   START", cream),
    ]
):
    centered(103, 242 + 23 * i, caption, c, 2)

meter(232, 240, 100, 5, jade)
meter(232, 255, 100, 5, azure)
meter(232, 270, 162, 3, ember)
meter(232, 285, 170, 5, gold)
meter(232, 300, 162, 3, azure)
meter(232, 315, 170, 5, azure)


def chunk(kind, body):
    return (
        struct.pack(">I", len(body))
        + kind
        + body
        + struct.pack(">I", zlib.crc32(kind + body))
    )


def write(out):
    folder = Path(out) / "Textures" / "Lumenreach"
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
    (folder / "post.png").write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True)
    write(parser.parse_args().out)
