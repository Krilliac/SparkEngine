#!/usr/bin/env python3
"""
Generate SparkEngine's starter textures, sounds and OpenWorld ground tiles.

The default run uses the Python standard library. The shared surface and
audio routines are also used by generate_mmo_assets.py. The optional showcase
run writes only the six new materials and their PBR maps.

All generated assets are free to use (public domain / CC0) since they are
procedurally generated and contain no third-party content.

Usage:
    python3 tools/generate_default_assets.py
    python3 tools/generate_default_assets.py --showcase-only  # NumPy, SciPy, Pillow
"""

import struct
import zlib
import math
import os
import wave
import array
import io
import random
import sys

ASSET_ROOT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "Assets")


# ---------------------------------------------------------------------------
# PNG writer (minimal, no dependencies)
# ---------------------------------------------------------------------------

def _make_png(width: int, height: int, pixels: list[tuple[int, int, int, int]]) -> bytes:
    """Create a minimal RGBA PNG from a flat list of (R, G, B, A) tuples."""

    def _chunk(chunk_type: bytes, data: bytes) -> bytes:
        c = chunk_type + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    header = b"\x89PNG\r\n\x1a\n"
    ihdr = _chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))

    raw = bytearray()
    for y in range(height):
        raw.append(0)  # unfiltered RGBA scanline
        for pixel in pixels[y * width:(y + 1) * width]:
            raw.extend(pixel)

    idat = _chunk(b"IDAT", zlib.compress(raw, 9))
    iend = _chunk(b"IEND", b"")

    return header + ihdr + idat + iend


def make_solid(width: int, height: int, color: tuple[int, int, int, int]) -> bytes:
    return _make_png(width, height, [color] * (width * height))


def make_checkerboard(width: int, height: int, size: int = 8,
                      c1: tuple = (200, 200, 200, 255),
                      c2: tuple = (100, 100, 100, 255)) -> bytes:
    pixels = []
    for y in range(height):
        for x in range(width):
            pixels.append(c1 if ((x // size) + (y // size)) % 2 == 0 else c2)
    return _make_png(width, height, pixels)


def make_normal_flat(width: int, height: int) -> bytes:
    """Flat normal map (pointing straight up): RGB = (128, 128, 255)."""
    return make_solid(width, height, (128, 128, 255, 255))


def make_grid(width: int, height: int, spacing: int = 16,
              bg: tuple = (40, 40, 40, 255),
              line: tuple = (80, 80, 80, 255)) -> bytes:
    pixels = []
    for y in range(height):
        for x in range(width):
            pixels.append(line if x % spacing == 0 or y % spacing == 0 else bg)
    return _make_png(width, height, pixels)


def make_noise(width: int, height: int, seed: int = 42) -> bytes:
    """Simple pseudo-random noise texture."""
    # Simple LCG for reproducibility without importing random
    state = seed
    pixels = []
    for _ in range(width * height):
        state = (state * 1103515245 + 12345) & 0x7FFFFFFF
        v = (state >> 16) & 0xFF
        pixels.append((v, v, v, 255))
    return _make_png(width, height, pixels)


def saturate(x):
    return max(0.0, min(1.0, x))


def smooth(x):
    x = saturate(x)
    return x * x * (3 - 2 * x)


def color(rgb, offset=0, alpha=255):
    return (*(max(0, min(255, round(c + offset))) for c in rgb), round(alpha))


def mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def fbm(w, h, seed, nx=4, ny=4, octaves=5, persistence=0.54):
    """Periodic value noise. Wrap the lattice, not the finished image."""
    rng = random.Random(seed)
    field = [0.0] * (w * h)
    amplitude = 1.0

    def axis(size, count):
        for i in range(size):
            u = i * count / size
            k = int(u)
            yield k, (k + 1) % count, smooth(u - k)

    for _ in range(octaves):
        grid = [[rng.uniform(-1, 1) for _ in range(nx)] for _ in range(ny)]
        xs = list(axis(w, nx))
        for y, (a, b, t) in enumerate(axis(h, ny)):
            row = [(lo + t * (hi - lo)) * amplitude for lo, hi in zip(grid[a], grid[b])]
            for x, (i, j, f) in enumerate(xs):
                field[y * w + x] += row[i] + f * (row[j] - row[i])
        amplitude *= persistence
        nx, ny = nx * 2, ny * 2
    return field


def normal_map(size, height, strength):
    """Wrapped Sobel slopes in texel units, normalized to tangent space."""
    pixels = []
    for y in range(size):
        rows = [((y + d) % size) * size for d in (-1, 0, 1)]
        for x in range(size):
            left, right = (x - 1) % size, (x + 1) % size
            a, b, c = rows
            dx = (height[a + left] + 2 * height[b + left] + height[c + left]
                  - height[a + right] - 2 * height[b + right] - height[c + right])
            dy = (height[a + left] + 2 * height[a + x] + height[a + right]
                  - height[c + left] - 2 * height[c + x] - height[c + right])
            nx, ny = dx * strength / 8, dy * strength / 8
            scale = 127.5 / math.sqrt(1 + nx * nx + ny * ny)
            pixels.append(color((nx * scale, ny * scale, scale), 127.5))
    return _make_png(size, size, pixels)


def cell_edges(count, rng):
    """Jittered, toroidal Worley sites. Return distance to a seam and stone tone."""
    sites = [[(rng.uniform(.16, .84), rng.uniform(.16, .84), rng.uniform(-1, 1))
              for _ in range(count)] for _ in range(count)]

    def sample(u, v):
        u, v = u * count, v * count
        ix, iy = math.floor(u), math.floor(v)
        d1 = d2 = math.inf
        tone = 0
        for y in range(iy - 1, iy + 2):
            for x in range(ix - 1, ix + 2):
                ox, oy, value = sites[y % count][x % count]
                d = (u - x - ox) ** 2 + (v - y - oy) ** 2
                if d < d1:
                    d1, d2, tone = d, d1, value
                elif d < d2:
                    d2 = d
        return math.sqrt(d2) - math.sqrt(d1), tone

    return sample


def vegetation(pixels, size, rng, leaves):
    """Layer pointed blades or veined leaves across both tile boundaries."""
    for _ in range(355 if leaves else 6000):
        x, y = rng.randrange(size), rng.randrange(size)
        angle = rng.random() * math.tau if leaves else rng.uniform(-1.15, 1.15)
        length = rng.uniform(14, 32) if leaves else rng.uniform(3, 11)
        width = length * .24
        tone = rng.uniform(-16, 24)
        dx, dy = math.sin(angle), math.cos(angle)
        if leaves:
            # Inverse-map pixel centers to avoid pinholes along diagonal veins.
            span = range(-math.ceil(length), math.ceil(length) + 1)
            for py in span:
                for px in span:
                    t = (px * dx - py * dy) / length
                    lateral = px * dy + py * dx
                    if 0 < t < 1 and abs(lateral) < width * math.sin(t * math.pi):
                        vein = 24 if abs(lateral) < .55 else (7 if lateral > 0 else -6)
                        k = ((y + py) % size) * size + (x + px) % size
                        pixels[k] = color((46, 102, 53), tone + vein + 30 * t)
        else:
            for step in range(int(length)):
                px = round(x + step * dx) % size
                py = round(y - step * dy) % size
                k = py * size + px
                blade = mix((46, 79, 40), (153, 170, 74), step / length)
                pixels[k] = color(mix(pixels[k][:3], blade, .55), tone)


def surface(kind, seed, size=256):
    """Build albedo and relief together so a seam never floats off its grout."""
    rng = random.Random(seed)
    field = fbm(size, size, seed)
    detail = fbm(size, size, seed + 1, 14, 14, 4)
    cells = cell_edges(10 if kind == "cobblestone" else 6, rng)
    blocks = [[rng.uniform(-1, 1) for _ in range(4)] for _ in range(8)]
    pixels, heights = [], []
    for i, (a, b) in enumerate(zip(field, detail)):
        u, v = (i % size) / size, (i // size) / size
        grain = rng.uniform(-1, 1)
        h = .25 * a + .16 * b + .065 * grain
        if kind == "concrete":
            pit = max(0, -b - .58) * max(0, grain)
            h -= pit
            rgb = mix((139, 140, 137), (183, 173, 155), saturate(.52 + .36 * a))
            pixel = color(rgb, 14 * b + 10 * grain - 64 * pit)
        elif kind in ("rock", "stone", "cobblestone", "dungeon_stone"):
            x, y = u + .009 * b, v + .012 * a
            if kind in ("stone", "rock"):
                x += .038 * a
                y += .024 * b
            if kind == "dungeon_stone":
                row = math.floor(y * 8)
                x = x * 4 + .5 * (row % 2)
                tone = blocks[row % 8][math.floor(x) % 4]
                gap = min(4 * abs(x - round(x)), 2 * abs(8 * y - round(8 * y)))
            else:
                gap, tone = cells(x, y)
            masonry = kind in ("cobblestone", "dungeon_stone")
            face = smooth((gap - .028) / .15 if masonry else gap / .058)
            h += face * ((.95 if masonry else .24) + .12 * tone)
            base = (86, 88, 103) if kind == "dungeon_stone" else (144, 137, 123)
            mineral = mix(base, (117, 125, 134), saturate(.35 - .45 * a))
            seam = .24 + .76 * face if masonry else .62 + .38 * face
            pixel = color(mix((44, 41, 40), mineral, seam),
                          17 * tone * face + 21 * a + 14 * b + 8 * grain)
        elif kind == "wood":
            warp = v * 6 + .11 * a + .024 * b
            ring = math.sin(math.tau * (warp * 7 + .26 * math.sin(math.tau * warp)))
            seam = smooth(abs(6 * v - round(6 * v)) * 32)
            pixel = color((153, 95, 52), 20 * a + 8 * b + 6 * grain + 14 * ring - 64 * (1 - seam))
        elif kind == "metal":
            brush = math.sin(math.tau * (v * 105 + .18 * a))
            sheen = 17 * math.sin(math.tau * (u + .35 * math.sin(v * math.tau)))
            pixel = color((169, 181, 191), sheen + 11 * brush + 8 * grain + 8 * b)
        elif kind in ("fabric", "npc_guard"):
            warp = math.cos(math.tau * 48 * u)
            weft = math.cos(math.tau * 48 * v)
            thread = warp if (int(48 * u) + int(48 * v)) % 2 else weft
            base = (155, 96, 59) if kind == "fabric" else (83, 105, 133)
            pixel = color(base, 19 * thread + 7 * (warp + weft) + 12 * a + 6 * grain)
        elif kind == "dirt":
            grit = max(0, b - .46) * 42
            pixel = color((120, 83, 56), 26 * a + 12 * b + 13 * grain + grit)
        elif kind in ("snow", "sand"):
            snow = kind == "snow"
            drift = math.cos(math.tau * (v * (5 if snow else 13) + .46 * a + .07 * b))
            base = (220, 233, 241) if snow else (216, 181, 126)
            pixel = color(base, 12 * a + 6 * b + 6 * grain + (5 if snow else 10) * drift)
        elif kind in ("grass", "foliage"):
            pixel = color((77, 113, 48), 28 * a + 18 * b + 8 * grain, 0 if kind == "foliage" else 255)
        else:
            raise ValueError(kind)
        pixels.append(pixel)
        heights.append(h)
    if kind in ("grass", "foliage"):
        vegetation(pixels, size, rng, kind == "foliage")
    return _make_png(size, size, pixels), heights


def make_sky(loading=False):
    """Wrap the sky at the meridian. Layer distant ridges over the loading dusk."""
    w, h = (1024, 512) if loading else (512, 256)
    cloud = fbm(w, h, 426, 8, 13, 6)
    rng = random.Random(63)
    ridges = [fbm(w, 1, i + 50, 6 + 3 * i, 1, 6) for i in range(4)]
    pixels = []
    for y in range(h):
        v = y / (h - 1)
        if loading:
            sky = mix((9, 16, 39), (92, 140, 155), smooth(v * 1.6))
            sky = mix(sky, (245, 159, 102), smooth((v - .43) * 5))
        else:
            sky = mix((36, 83, 158), (164, 211, 244), smooth(v * 1.22))
            sky = mix(sky, (250, 223, 186), smooth((v - .72) * 4))
        for x in range(w):
            u = x / w
            d = math.hypot(2 * (u - .69), v - (.43 if loading else .72))
            n = cloud[y * w + x]
            light = .55 * math.exp(-7 * d) + .75 * smooth((.055 - d) * 420)
            rgb = mix(sky, (255, 241, 192), saturate(light))
            haze = smooth((n - .12) * 1.7) * smooth(6 * v) * smooth(6 * (1 - v))
            rgb = mix(rgb, (255, 231, 207), haze * (.22 if loading else .66))
            if loading:
                if v < .34 and rng.random() < .0014:
                    rgb = mix(rgb, (219, 242, 255), rng.uniform(.25, .85))
                for j, ridge in enumerate(ridges):
                    horizon = .61 + .092 * j + .095 * ridge[x] - .19 * abs(u - .57)
                    if v > horizon:
                        rgb = mix((69, 87, 113), (10, 18, 35), (j + .55 * (v - horizon)) / 3.25)
                rgb = mix(rgb, (6, 10, 24), .55 * smooth((v - .6) * 2.5))
            pixels.append(color(rgb, rng.uniform(-.8, .8)))
    return _make_png(w, h, pixels)


def make_decal(kind, size=128):
    """Soft soot, fractured spall and satellite droplets with transparent borders."""
    noise = fbm(size, size, 197, 9, 9, 4)
    rng = random.Random(408)
    drops = []
    for _ in range(42):
        angle, r = rng.uniform(0, math.tau), rng.uniform(.2, .86)
        drops.append((r * math.cos(angle), r * math.sin(angle), rng.uniform(.012, .115) * (1.2 - r)))
    pixels, relief = [], []
    for i, n in enumerate(noise):
        x = (i % size + .5) * 2 / size - 1
        y = (i // size + .5) * 2 / size - 1
        r, theta = math.hypot(x, y), math.atan2(y, x)
        edge = smooth((.98 - r) * 9)
        h = 0
        if kind == "blood_splatter":
            radius = .31 + .07 * math.sin(7 * theta) + .028 * math.cos(19 * theta)
            distance = min(math.hypot(x - u, y - v) - s for u, v, s in drops)
            coverage = smooth((.014 - min(distance, r - radius + .13 * n)) * 53)
            rgb = color((111, 12, 18), n * 12 + 19 * r, 228 * coverage * edge)
        elif kind == "scorch_mark":
            plume = r + .135 * n + .04 * math.sin(13 * theta + 2 * n)
            soot = smooth((.91 - plume) * 1.45)
            rgb = color((44, 31, 25), 11 * n, 230 * soot * edge)
        else:
            d = r + .055 * n + .028 * math.cos(9 * theta)
            rim = math.exp(-((d - .37) / .077) ** 2)
            cracks = smooth((.105 - abs(math.sin(6 * theta + n * .28))) * 12)
            pit = smooth((.32 - d) * 20)
            h = edge * (.46 * rim - pit - .16 * cracks) * smooth((.85 - r) * 5)
            alpha = max(smooth((.74 - d) * 2.3), cracks * smooth((.83 - d) * 3))
            rgb = color((71, 64, 57), 73 * rim + 15 * n - 55 * pit - 35 * cracks, 255 * edge * alpha)
        pixels.append(rgb)
        relief.append(h)
    return _make_png(size, size, pixels), relief


# ---------------------------------------------------------------------------
# WAV writer
# ---------------------------------------------------------------------------

def pcm(signal, sample_rate, amplitude, loop=False):
    """Peak normalize with headroom. A short ramp suppresses one-shot clicks."""
    if not loop:
        fade = min(len(signal) // 2, int(.008 * sample_rate))
        for i in range(fade):
            signal[i] *= smooth(i / (.18 * fade))
            signal[-i - 1] *= smooth(i / fade)
    else:
        # Rotate by at most 5 ms to place the boundary near a stationary point.
        # This keeps the natural waveform and exact bar length intact.
        seam = min(range(min(len(signal), sample_rate // 200)), key=lambda i: abs(signal[i] - signal[i - 1]))
        signal = signal[seam:] + signal[:seam]
    peak = max(map(abs, signal)) or 1
    samples = array.array("h", (round(s * (32766 * amplitude / peak)) for s in signal))
    buf = io.BytesIO()
    with wave.open(buf, "wb") as output:
        output.setparams((1, 2, sample_rate, 0, "NONE", "not compressed"))
        output.writeframes(samples.tobytes())
    return buf.getvalue()


def make_wav_sine(duration_s, freq_hz, sample_rate=22050, amplitude=.5):
    """A damped tine, its higher partials disappearing before the fundamental."""
    signal = []
    for i in range(round(sample_rate * duration_s)):
        t = i / sample_rate
        phase = math.tau * freq_hz * t
        env = math.exp(-3.2 * t / duration_s)
        signal.append(env * (math.sin(phase) + env * (.31 * math.sin(phase * 2.012)
                                                     + .13 * math.sin(phase * 3.98))))
    return pcm(signal, sample_rate, amplitude)


def make_wav_impact(duration_s=.15, sample_rate=22050, *, hz=128, grit=.6, echo=.042):
    """A pitched body under a broadband strike, then a smaller reflected hit."""
    rng = random.Random(round(hz * 173))
    signal = []
    filtered = 0
    for i in range(round(sample_rate * duration_s)):
        t = i / sample_rate
        phase = math.tau * hz * (t + .006 * (1 - math.exp(-130 * t)))
        filtered += .24 * (rng.uniform(-1, 1) - filtered)
        body = math.sin(phase) + .38 * math.sin(phase * 2.61)
        air = 1.9 * filtered + rng.uniform(-.7, .7) * math.exp(-115 * t)
        env = math.exp(-5 * t / duration_s)
        signal.append(env * ((1 - grit) * body + grit * air))
    delay = round(echo * sample_rate)
    for i in range(delay, len(signal)):
        signal[i] += .34 * signal[i - delay]
    return pcm(signal, sample_rate, .74)


def make_wav_sweep(duration_s, freq_start, freq_end, sample_rate=22050, amplitude=.58):
    """Exponential pitch contour with a low-pass rumble for descending hits."""
    rng = random.Random(999)
    phase = noise = 0.0
    signal = []
    rising = freq_end > freq_start
    for i in range(round(sample_rate * duration_s)):
        t = i / sample_rate
        u = t / duration_s
        f = freq_start * (freq_end / freq_start) ** (u if rising else math.sqrt(u))
        phase += math.tau * f / sample_rate
        noise += (.07 + .29 * (1 - u)) * (rng.uniform(-1, 1) - noise)
        env = math.sin(math.pi * u) if rising else (1 - u) ** 2
        tone = math.sin(phase + .32 * math.sin(phase * 2)) + .31 * math.sin(phase * 1.5)
        signal.append(env * (tone + noise * (.32 if rising else 2.6)))
    return pcm(signal, sample_rate, amplitude)


def make_wav_ambient(duration_s, base_freq, harmonics, sample_rate=22050, amplitude=.15, seed=42):
    """Wind bands and slowly breathing room modes with a circular overlap."""
    rng = random.Random(seed)
    length = round(duration_s * sample_rate)
    overlap = round(.15 * sample_rate)
    low = high = 0
    signal = []
    for i in range(length + overlap):
        u = math.tau * i / length
        noise = rng.uniform(-1, 1)
        low += .018 * (noise - low)
        high += .105 * (noise - high)
        gust = .68 + .24 * math.sin(u) + .08 * math.cos(3 * u)
        air = (high - low) * gust + 2 * low
        drone = sum(math.sin(u * round(base_freq * duration_s * k) + .27 * math.sin(u * k)) / k
                    for k in range(1, harmonics + 1))
        signal.append(air + .31 * drone * gust)
    for i in range(overlap):
        t = smooth(i / overlap)
        signal[i] = t * signal[i] + (1 - t) * signal[length + i]
    return pcm(signal[:length], sample_rate, amplitude, loop=True)


def make_wav_music_loop(chord_hz, bpm, sample_rate=22050, amplitude=.59):
    """A circular bed of strings, half-time bass and an answering plucked part.

    The period is an integral number of bars. Quantize sustained partials to
    whole cycles per buffer, and wrap the release of each pluck across the join.
    """
    bars = max(2, round(12 * bpm / 240))
    beats = bars * 4
    length = round(sample_rate * 60 * beats / bpm)
    beat = length / beats
    signal = [0.] * length
    for j, f in enumerate(chord_hz):
        cycles = round(f * length / sample_rate)
        for i in range(length):
            u = math.tau * i / length
            phase = cycles * u + .15 * math.sin((j + 1) * u)
            swell = .19 + .1 * math.sin((j + 1) * u + j)
            signal[i] += swell * (math.sin(phase) + .23 * math.sin(phase * 2 + u))
    for b in range(beats):
        if b % 8 in (3, 6):
            continue
        voice = (0, 1, 2, 1, 2, 0, 1, 1)[b % 8]
        bass = b % 4 == 0
        f = chord_hz[voice] * (.5 if bass else 2)
        start = round((b + (.5 if b % 4 == 1 else 0)) * beat)
        for i in range(round(beat * 2)):
            phase = math.tau * f * i / sample_rate
            env = smooth(i / 230) * math.exp(-3.8 * i / beat) * smooth((2 * beat - i) / 240)
            tone = math.sin(phase) + .35 * math.sin(2 * phase) + .14 * math.sin(3 * phase)
            signal[(start + i) % length] += env * tone * (.62 if bass else .3)
    return pcm(signal, sample_rate, amplitude, loop=True)


# ---------------------------------------------------------------------------
# OBJ writer
# ---------------------------------------------------------------------------

def make_obj_ground(name: str, size_m: float, cells: int, relief_m: float, ridge_scale: float) -> bytes:
    """Triangulated heightfield ground tile in meters, Y-up, centered on the origin.

    All samples, including those used for central differences, wrap through
    the same lattice. Opposite boundaries therefore agree in height AND shading.
    """
    step = size_m / cells
    half = size_m / 2.0
    seed = zlib.crc32(name.encode("ascii"))
    macro = fbm(cells, cells, seed, 3, 3, 4, .47)
    fine = fbm(cells, cells, seed + 1, 7, 7, 3)
    field = []
    for i, (a, b) in enumerate(zip(macro, fine)):
        u, v = (i % cells) / cells, (i // cells) / cells
        ridge = math.sin(math.tau * (ridge_scale * u + .16 * a))
        if name.startswith("cinderforge"):
            radius = math.hypot(u - .5, v - .5)
            shape = math.exp(-((radius - .28 + .025 * b) / .075) ** 2) + .13 * a
        elif name.startswith("stormcrest"):
            shape = .8 - abs(a + .36 * ridge) + .14 * b
        elif name.startswith("ashwind"):
            shape = .7 * ridge + .22 * a + .06 * b
        elif name.startswith("sunbreak"):
            shape = .68 * math.sin(math.tau * (v + .065 * a)) + .12 * b
        elif name.startswith("mistveil"):
            shape = max(-.26, a) + .08 * b
        else:
            shape = .53 * a + .24 * ridge + .09 * b
        field.append(shape)
    origin = field[(cells // 2) * cells + cells // 2]
    scale = relief_m / max(abs(value - origin) for value in field)

    def height(x, z):
        return (field[(z % cells) * cells + x % cells] - origin) * scale

    lines = [
        "# SparkEngine procedural OpenWorld ground tile (tools/generate_default_assets.py)",
        f"# {size_m:g} m square, {cells}x{cells} cells, relief {relief_m:g} m; Y-up, meters",
        f"o {name}",
    ]
    for row in range(cells + 1):
        for col in range(cells + 1):
            x, z = -half + col * step, -half + row * step
            lines.append(f"v {x:.4f} {height(col, row):.4f} {z:.4f}")
    for row in range(cells + 1):
        for col in range(cells + 1):
            lines.append(f"vt {col / cells:.4f} {row / cells:.4f}")
    for row in range(cells + 1):
        for col in range(cells + 1):
            dx = (height(col + 1, row) - height(col - 1, row)) / (2 * step)
            dz = (height(col, row + 1) - height(col, row - 1)) / (2 * step)
            length = math.sqrt(dx * dx + 1.0 + dz * dz)
            lines.append(f"vn {-dx / length:.4f} {1.0 / length:.4f} {-dz / length:.4f}")
    stride = cells + 1
    for row in range(cells):
        for col in range(cells):
            a = row * stride + col + 1
            b = a + 1
            c = a + stride
            d = c + 1
            lines.append(f"f {a}/{a}/{a} {c}/{c}/{c} {b}/{b}/{b}")
            lines.append(f"f {b}/{b}/{b} {c}/{c}/{c} {d}/{d}/{d}")
    return ("\n".join(lines) + "\n").encode("ascii")


# ---------------------------------------------------------------------------
# Asset generation
# ---------------------------------------------------------------------------

def write_file(rel_path: str, data: bytes) -> None:
    full = os.path.join(ASSET_ROOT, rel_path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as f:
        f.write(data)
    size_kb = len(data) / 1024
    print(f"  {rel_path:50s}  ({size_kb:.1f} KB)")


def generate_textures() -> None:
    print("\n=== Textures ===")

    # Default engine textures
    write_file("Textures/Default/checkerboard.png",
               make_checkerboard(64, 64, 8))
    write_file("Textures/Default/white.png",
               make_solid(4, 4, (255, 255, 255, 255)))
    write_file("Textures/Default/black.png",
               make_solid(4, 4, (0, 0, 0, 255)))
    write_file("Textures/Default/normal_flat.png",
               make_normal_flat(4, 4))
    write_file("Textures/Default/grid.png",
               make_grid(64, 64, 16))
    write_file("Textures/Default/uv_test.png",
               make_checkerboard(64, 64, 8,
                                 c1=(255, 0, 255, 255),
                                 c2=(0, 255, 0, 255)))
    write_file("Textures/Default/noise.png",
               make_noise(64, 64))

    # The authored FPS arena's reference shader probes require uniform material maps.
    write_file("Textures/concrete_diffuse.png",
               make_solid(32, 32, (160, 155, 145, 255)))
    write_file("Textures/concrete_normal.png",
               make_normal_flat(32, 32))
    write_file("Textures/metal_diffuse.png",
               make_solid(32, 32, (180, 185, 190, 255)))
    write_file("Textures/wood_diffuse.png",
               make_solid(32, 32, (140, 100, 60, 255)))
    write_file("Textures/Terrain/dirt.png",
               make_solid(32, 32, (120, 90, 60, 255)))

    # Keep the original per-surface seeds when a tile is authored separately.
    for kind, seed in (("grass", 71), ("rock", 73), ("sand", 74), ("snow", 75)):
        write_file(f"Textures/Terrain/{kind}.png", surface(kind, seed)[0])

    for kind in ("bullet_hole", "scorch_mark", "blood_splatter"):
        diffuse, relief = make_decal(kind)
        write_file(f"Textures/Decals/{kind}.png", diffuse)
        if kind == "bullet_hole":
            write_file("Textures/Decals/bullet_hole_normal.png", normal_map(128, relief, 3.6))

    write_file("Textures/Sky/sky_gradient.png", make_sky())
    write_file("Textures/loading_bg.png", make_sky(loading=True))


def generate_audio() -> None:
    print("\n=== Audio ===")

    # Referenced by SearchPanel and prompt docs
    write_file("Audio/gunshot.wav",
               make_wav_impact(.29, hz=91, grit=.82, echo=.062))
    write_file("Audio/explosion.wav",
               make_wav_sweep(0.6, 600, 60))
    write_file("Audio/footstep.wav",
               make_wav_impact(.14, hz=112, grit=.67, echo=.057))
    write_file("Audio/ambient_wind.wav",
               make_wav_ambient(6.0, 0, 0, amplitude=.19, seed=314))
    write_file("Audio/music_combat.wav",
               make_wav_music_loop((110, 131, 165), 128))

    # Common FPS sounds
    write_file("Audio/reload.wav",
               make_wav_impact(.27, hz=740, grit=.49, echo=.104))
    write_file("Audio/hit_marker.wav",
               make_wav_sine(0.1, 1200, amplitude=0.4))
    write_file("Audio/ui_click.wav",
               make_wav_sine(0.05, 800, amplitude=0.3))
    write_file("Audio/ui_hover.wav",
               make_wav_sine(0.03, 600, amplitude=0.2))
    write_file("Audio/pickup.wav",
               make_wav_sine(0.15, 520, amplitude=0.35))
    write_file("Audio/jump.wav",
               make_wav_sweep(0.2, 200, 400))
    write_file("Audio/land.wav",
               make_wav_impact(.23, hz=73, grit=.54))
    write_file("Audio/damage.wav",
               make_wav_sweep(0.25, 500, 150))
    write_file("Audio/death.wav",
               make_wav_sweep(0.8, 400, 40))


def generate_materials() -> None:
    print("\n=== Materials ===")

    materials = {
        "Default.json": {
            "name": "Default",
            "shader": "PBR",
            "albedo": "Textures/Default/checkerboard.png",
            "normal": "Textures/Default/normal_flat.png",
            "metallic": 0.0,
            "roughness": 0.5,
            "ao": 1.0,
        },
        "Concrete.json": {
            "name": "Concrete",
            "shader": "PBR",
            "albedo": "Textures/concrete_diffuse.png",
            "normal": "Textures/concrete_normal.png",
            "metallic": 0.0,
            "roughness": 0.85,
            "ao": 1.0,
        },
        "Metal.json": {
            "name": "Metal",
            "shader": "PBR",
            "albedo": "Textures/metal_diffuse.png",
            "normal": "Textures/Default/normal_flat.png",
            "metallic": 0.9,
            "roughness": 0.3,
            "ao": 1.0,
        },
        "Wood.json": {
            "name": "Wood",
            "shader": "PBR",
            "albedo": "Textures/wood_diffuse.png",
            "normal": "Textures/Default/normal_flat.png",
            "metallic": 0.0,
            "roughness": 0.7,
            "ao": 1.0,
        },
        "Terrain_Grass.json": {
            "name": "Terrain_Grass",
            "shader": "PBR",
            "albedo": "Textures/Terrain/grass.png",
            "normal": "Textures/Default/normal_flat.png",
            "metallic": 0.0,
            "roughness": 0.9,
            "ao": 1.0,
        },
        "Terrain_Dirt.json": {
            "name": "Terrain_Dirt",
            "shader": "PBR",
            "albedo": "Textures/Terrain/dirt.png",
            "normal": "Textures/Default/normal_flat.png",
            "metallic": 0.0,
            "roughness": 0.95,
            "ao": 1.0,
        },
    }

    import json
    for filename, mat in materials.items():
        data = json.dumps(mat, indent=4).encode("utf-8")
        write_file(f"Materials/{filename}", data)


def generate_default_scene() -> None:
    print("\n=== Scenes ===")

    import json
    scene = {
        "name": "Default",
        "version": 1,
        "description": "Default empty scene with basic setup",
        "entities": [
            {
                "name": "DirectionalLight",
                "components": {
                    "Transform": {"position": [0, 10, 0], "rotation": [50, -30, 0], "scale": [1, 1, 1]},
                    "Light": {"type": "Directional", "color": [1.0, 0.95, 0.85], "intensity": 1.0,
                              "castShadows": True},
                },
            },
            {
                "name": "Camera",
                "components": {
                    "Transform": {"position": [0, 2, -5], "rotation": [0, 0, 0], "scale": [1, 1, 1]},
                    "Camera": {"fov": 75.0, "near": 0.1, "far": 1000.0, "primary": True},
                },
            },
            {
                "name": "Floor",
                "components": {
                    "Transform": {"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [50, 1, 50]},
                    "MeshRenderer": {"mesh": "Primitive/Cube", "material": "Materials/Default.json"},
                    "RigidBody": {"type": "Static", "mass": 0},
                    "BoxCollider": {"halfExtents": [25, 0.5, 25]},
                },
            },
            {
                "name": "SpawnPoint",
                "components": {
                    "Transform": {"position": [0, 1, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]},
                    "SpawnPoint": {"team": 0, "index": 0},
                },
            },
        ],
        "environment": {
            "ambientColor": [0.15, 0.15, 0.2],
            "skyTexture": "Textures/Sky/sky_gradient.png",
            "fogEnabled": False,
            "fogColor": [0.7, 0.75, 0.8],
            "fogStart": 50.0,
            "fogEnd": 200.0,
        },
    }

    data = json.dumps(scene, indent=4).encode("utf-8")
    write_file("Scenes/Default.scene", data)


# OpenWorld (SparkGameOpenWorld) region ground tiles: file stem, relief (m), ridge frequency.
# The module's OWWorldSetup names each file as a literal; keep both lists in step.
OPENWORLD_GROUND_TILES = (
    ("emerald_meadows", 2.0, 1.0),
    ("ironwood_forest", 4.0, 2.0),
    ("stormcrest_mountains", 18.0, 3.0),
    ("ashwind_desert", 3.0, 4.0),
    ("frosthollow_tundra", 2.5, 2.0),
    ("mistveil_swamp", 0.8, 3.0),
    ("sunbreak_coast", 1.5, 1.0),
    ("cinderforge_caldera", 12.0, 2.0),
)

# OpenWorld music loops: file stem, bpm (matching OWEngineSystems::RegisterMusicTracks), chord (Hz).
OPENWORLD_MUSIC_LOOPS = (
    ("ow_meadow_dawn", 80.0, (196, 247, 294)),
    ("ow_forest", 70.0, (147, 175, 220)),
    ("ow_mountain", 65.0, (110, 165, 220)),
    ("ow_desert", 75.0, (175, 208, 262)),
    ("ow_tundra", 55.0, (131, 196, 247)),
    ("ow_coast", 85.0, (220, 277, 330)),
    ("ow_combat", 120.0, (82, 123, 156)),
    ("ow_dragon", 140.0, (73, 110, 139)),
    ("ow_village", 90.0, (262, 330, 392)),
)


def generate_openworld_assets() -> None:
    """Repository-original OpenWorld content referenced by GameModules/SparkGameOpenWorld (MOD-360)."""
    print("\n=== OpenWorld ===")
    for stem, relief_m, ridge_scale in OPENWORLD_GROUND_TILES:
        write_file(f"Models/OpenWorld/Ground/{stem}_ground.obj",
                   make_obj_ground(f"{stem}_ground", 64.0, 48, relief_m, ridge_scale))
    for stem, bpm, chord_hz in OPENWORLD_MUSIC_LOOPS:
        write_file(f"Audio/OpenWorld/Music/{stem}.wav",
                   make_wav_music_loop(chord_hz, bpm))


def main() -> None:
    if sys.argv[1:] == ["--showcase-only"]:
        from pbr.generate_showcase import generate
        generate(ASSET_ROOT)
        return
    if sys.argv[1:]:
        raise SystemExit("Usage: generate_default_assets.py [--showcase-only]")
    print(f"Generating default assets in: {ASSET_ROOT}")
    generate_textures()
    generate_audio()
    generate_materials()
    generate_default_scene()
    generate_openworld_assets()
    print(f"\nDone! All default assets generated in {ASSET_ROOT}/")


if __name__ == "__main__":
    main()
