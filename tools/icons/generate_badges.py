#!/usr/bin/env python3
"""Generate the nine original starter emblems from editable SVG geometry.

Run with Python 3.12, Pillow 12.3 and Inkscape 1.4.4. Inkscape renders each
vector at 4x resolution before a Lanczos reduction. The final PNG writer uses
uncompressed DEFLATE blocks, filter 0 and only IHDR/IDAT/IEND chunks so PNG
encoding does not depend on Pillow metadata or a compression-library version.
All generated file modification times are zero. SVG and intermediate renders
live in the system temporary directory and are removed after generation.

This is a single-process offline authoring tool. Each call owns its temporary
directory and image buffers. Runtime engine threads never execute this code.
"""

from __future__ import annotations

import argparse
import binascii
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import uuid
import zlib

from PIL import Image


# The geometry remains directly editable here. All shapes use the 128px canvas
# and avoid fonts, external images, filters and platform-dependent resources.
BADGES = {
    "blank_3d": (
        "#69DBEF",
        """<path d="M64 28 88 42 64 56 40 42Z" fill="#DDF9FF"/>
        <path d="M40 45 61 58 61 83 40 70Z" fill="#398DA8"/>
        <path d="M67 58 88 45 88 70 67 83Z" fill="#69DBEF"/>
        <path d="M34 37 34 74 64 91 94 74 94 37" fill="none" stroke="#69DBEF"
            stroke-width="2" opacity=".5"/>""",
    ),
    "empty_project": (
        "#CDD5E9",
        """<path d="M38 47V33H52 M76 33H90V47 M90 73V87H76 M52 87H38V73"
            fill="none" stroke="#CDD5E9" stroke-width="4" stroke-linejoin="round"/>
        <rect x="47" y="42" width="34" height="36" rx="3" fill="#253347" stroke="#6D809D"
            stroke-width="2"/>
        <path d="M64 45 68 56 79 60 68 64 64 75 60 64 49 60 60 56Z" fill="#F2F4FF"/>
        <path d="M64 24V28 M97 60H102 M26 60H31" stroke="#6D809D" stroke-width="2"/>""",
    ),
    "fps_starter": (
        "#F4A45D",
        """<circle cx="64" cy="57" r="21" fill="none" stroke="#F4A45D" stroke-width="4"/>
        <path d="M64 26V46 M64 68V88 M33 57H53 M75 57H95" stroke="#FFE9D6" stroke-width="4"/>
        <path d="M42 83 50 91H78L86 83" fill="none" stroke="#A55A35" stroke-width="3"/>
        <path d="M64 52 69 57 64 62 59 57Z" fill="#F4A45D"/>
        <path d="M45 31 38 38 M83 31 90 38" stroke="#A55A35" stroke-width="2"/>""",
    ),
    "mmo_starter": (
        "#8FCA88",
        """<path d="M42 80V45H50V51H58V33H70V51H78V45H86V80Z" fill="#80B77C"/>
        <path d="M58 80V65Q64 55 70 65V80" fill="#152C2B"/>
        <path d="M35 85H93 M64 24V29" stroke="#DBF4C4" stroke-width="3"/>
        <circle cx="32" cy="58" r="4" fill="#DBF4C4"/>
        <circle cx="96" cy="58" r="4" fill="#DBF4C4"/>
        <path d="M30 47Q31 28 49 26 M79 26Q97 28 98 47" fill="none" stroke="#527A62"
            stroke-width="2"/>
        <path d="M60 42H68 M46 61H50 M78 61H82" stroke="#DBF4C4" stroke-width="3"/>""",
    ),
    "multiplayer_arena": (
        "#DB8CDE",
        """<path d="M33 37 55 43V61Q55 76 44 83 33 76 33 61Z" fill="#5ED4DD"/>
        <path d="M95 37 73 43V61Q73 76 84 83 95 76 95 61Z" fill="#DB8CDE"/>
        <path d="M37 43 50 47 M91 43 78 47" stroke="#F0F2FF" stroke-width="2"/>
        <path d="M64 39 71 57 64 75 57 57Z" fill="#F4EFFB"/>
        <path d="M51 88 64 94 77 88" fill="none" stroke="#DB8CDE" stroke-width="3"/>
        <path d="M59 26H69" stroke="#71618D" stroke-width="3"/>""",
    ),
    "platformer_kit": (
        "#F2CF67",
        """<path d="M32 81H52V88H32Z M55 67H75V74H55Z M78 53H98V60H78Z" fill="#F2CF67"/>
        <path d="M34 91H50 M57 77H73 M80 63H96" stroke="#94763D" stroke-width="2"/>
        <path d="M40 72Q43 30 75 39" fill="none" stroke="#FFF0BC" stroke-width="3"
            stroke-dasharray="4 5" stroke-linecap="round"/>
        <path d="M82 25 86 34 96 35 88 42 90 52 82 47 73 52 75 42 67 35 78 34Z"
            fill="#FFF0BC"/>
        <circle cx="41" cy="64" r="4" fill="#F2CF67"/>""",
    ),
    "rpg_starter": (
        "#D9AE6A",
        """<path d="M39 40 64 32 89 40V61Q89 79 64 92 39 79 39 61Z" fill="#594D47"
            stroke="#B88B55" stroke-width="2"/>
        <path d="M61 64 61 37 64 27 67 37V64Z" fill="#F4ECD5"/>
        <path d="M51 62H77L73 68H55Z" fill="#D9AE6A"/>
        <path d="M61 69H67V81H61Z" fill="#B9774F"/>
        <circle cx="64" cy="84" r="4" fill="#F0D19B"/>
        <path d="M45 48V62Q45 75 54 79 M83 48V62Q83 75 74 79" fill="none" stroke="#8D7354"
            stroke-width="2"/>""",
    ),
    "third_person_starter": (
        "#6AC4AE",
        """<path d="M28 79 48 43 61 65 78 36 100 79Z" fill="#345B5B"/>
        <path d="M39 59 48 43 57 59 48 54Z M69 51 78 36 87 52 78 47Z" fill="#B1E9D8"/>
        <circle cx="64" cy="55" r="6" fill="#F0F5E7"/>
        <path d="M61 64H67L74 76 70 79 66 72V84H61V73L56 81 52 78Z" fill="#F0F5E7"/>
        <path d="M37 88H91 M64 25V30" stroke="#6AC4AE" stroke-width="3"/>
        <path d="M30 35V43 M26 39H34" stroke="#8BAAA7" stroke-width="2"/>""",
    ),
    "top_down_starter": (
        "#92AAF4",
        """<path d="M31 61 64 40 97 61 64 83Z" fill="#253853" stroke="#586E9B" stroke-width="2"/>
        <path d="M42 54 75 75 M53 47 86 68 M42 68 75 47 M53 75 86 54" stroke="#586E9B"
            stroke-width="1.5"/>
        <path d="M64 34 76 67 64 61 52 67Z" fill="#EDF2FF"/>
        <path d="M64 61V74" stroke="#92AAF4" stroke-width="3"/>
        <path d="M34 43V35H43 M85 35H94V43 M34 79V87H43 M85 87H94V79" fill="none"
            stroke="#92AAF4" stroke-width="3"/>
        <circle cx="64" cy="91" r="2" fill="#92AAF4"/>""",
    ),
}


def svg_document(accent: str, geometry: str, index: int) -> str:
    """Return a self-contained vector emblem with a shared six-sided frame."""
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">
    <defs>
      <linearGradient id="field" x1="0" y1="0" x2="0.3" y2="1">
        <stop offset="0" stop-color="#263747"/><stop offset="1" stop-color="#101B29"/>
      </linearGradient>
    </defs>
    <path d="M64 5 113 32V93L64 122 15 93V32Z" fill="#0B1420"/>
    <path d="M64 9 109 34V90L64 117 19 90V34Z" fill="url(#field)" stroke="{accent}" stroke-width="2"/>
    <path d="M23 47V36L64 13 105 36V47 M23 81V88L64 112 105 88V81" fill="none"
        stroke="{accent}" stroke-width="1" opacity=".3"/>
    <path d="M28 32 42 24 M86 24 100 32" stroke="{accent}" stroke-width="3"/>
    <g stroke-linecap="round" stroke-linejoin="round">{geometry}</g>
    <path d="M51 101H77" stroke="{accent}" stroke-width="2" opacity=".7"/>
    <circle cx="{56 + index % 3 * 8}" cy="107" r="1.5" fill="{accent}"/>
    </svg>'''


def png_chunk(kind: bytes, payload: bytes) -> bytes:
    """Encode one PNG chunk with a deterministic CRC."""
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", binascii.crc32(kind + payload))


def canonical_png(image: Image.Image) -> bytes:
    """Encode an owned RGBA image with fixed scanline and DEFLATE layout."""
    width, height = image.size
    pixels = image.tobytes()
    stride = width * 4
    raw = b"".join(b"\0" + pixels[y * stride : (y + 1) * stride] for y in range(height))
    stream = bytearray(b"\x78\x01")
    for offset in range(0, len(raw), 65535):
        block = raw[offset : offset + 65535]
        stream.append(1 if offset + len(block) == len(raw) else 0)
        stream.extend(struct.pack("<HH", len(block), len(block) ^ 0xFFFF))
        stream.extend(block)
    stream.extend(struct.pack(">I", zlib.adler32(raw)))
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header) + png_chunk(b"IDAT", stream) + png_chunk(b"IEND", b"")


def generate(inkscape: str, output: Path) -> None:
    """Render all vectors serially, owning temporary SVG/PNG files per run."""
    output.mkdir(parents=True, exist_ok=True)
    # mkdir's inherited ACL is needed by restricted Windows authoring sessions.
    # TemporaryDirectory requests mode 0700, which can deny the session itself.
    scratch_path = Path(tempfile.gettempdir()) / f"spark-badges-{uuid.uuid4().hex}"
    scratch_path.mkdir(mode=0o777)
    try:
        for index, (slug, (accent, geometry)) in enumerate(BADGES.items()):
            vector = scratch_path / f"{slug}.svg"
            render = scratch_path / f"{slug}.png"
            vector.write_text(svg_document(accent, geometry, index), encoding="utf-8", newline="\n")
            subprocess.run(
                [inkscape, str(vector), "--export-type=png", f"--export-filename={render}",
                 "--export-width=512", "--export-height=512", "--export-background-opacity=0"],
                check=True, capture_output=True, timeout=60,
            )
            with Image.open(render) as rendered:
                image = rendered.convert("RGBA").resize((128, 128), Image.Resampling.LANCZOS)
            destination = output / f"{slug}_badge.png"
            destination.write_bytes(canonical_png(image))
            os.utime(destination, (0, 0))
            print(destination.name)
    finally:
        shutil.rmtree(scratch_path)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inkscape", default=shutil.which("inkscape"), help="Inkscape CLI executable")
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[2] / "Assets/Textures/Badges")
    args = parser.parse_args()
    if not args.inkscape:
        parser.error("Inkscape was not found on PATH; pass --inkscape with its executable path")
    generate(args.inkscape, args.output)


if __name__ == "__main__":
    main()
