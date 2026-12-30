"""Paint the alpine terrace, compass rose, sunrise, swatches and tangent-space normals."""

from pathlib import Path
from math import pi, tau
import json, sys
import numpy as np
from PIL import Image, ImageDraw

N = 2304
H = 3072
SCALE = 42.78 / N


def smooth(v):
    x = v.clip(0, 1)
    return x * x * (3 - 2 * x)


def mix(a, b, w):
    c = np.asarray(a, dtype="f")
    d = np.asarray(b, dtype="f")
    return c + (d - c) * np.asarray(w, dtype="f")[..., None]


def code(x, y):
    x = x.astype("i")
    y = y.astype("i")
    return ((x * 419 ^ y * 211 ^ x * y * 337) % 137).astype("f") / 137.0


def noise(x, y, n):
    x = x * n
    y = y * n
    a, b = np.floor(x), np.floor(y)
    u, v = smooth(x - a), smooth(y - b)
    return (
        (code(a, b) * (1 - u) + code(a + 1, b) * u) * (1 - v)
        + (code(a, b + 1) * (1 - u) + code(a + 1, b + 1) * u) * v
        - 0.5
    )


def tiles(u, v):
    a, b = abs(u % 1 - 0.5), abs(v % 1 - 0.5)
    ridge = smooth((0.49 - np.maximum(np.maximum(a, b), 0.555 * (a + b))) * 18)
    return ridge, code(np.floor(u), np.floor(v))


def terrace(rgb, normal, rows):
    x, z = np.meshgrid(
        (np.arange(N, dtype="f") + 0.5 - N / 2) * SCALE,
        (N / 2 - 0.5 - np.arange(rows.start, rows.stop, dtype="f")) * SCALE,
    )
    mass = noise(x, z, 0.376)
    rough = noise(x, z, 2.47)
    grain = noise(x, z, 12.73)
    lichen = noise(x, z, 6.53)
    drift = 0.37 * mass + 0.11 * rough + 0.057 * grain
    blade = np.clip(0.51 + 0.517 * mass + 0.414 * rough + 0.632 * lichen + 0.724 * grain, 0, 1)
    lawn = mix([35, 85, 86], [195, 179, 87], blade)
    silt = mix([145, 116, 104], [245, 207, 143], 0.57 + 0.399 * mass + 0.45 * rough)
    slope = np.minimum(abs(x) - 1.95, abs(z - 9.875) - 1.42)
    slope = np.minimum(slope, abs(z - 5.432 - x * 0.264) - 0.792)
    slope = np.minimum(slope, abs(np.hypot(x, z - 2.2) - 6.65) - 0.89)
    slope = np.minimum(slope, 20.75 - np.maximum(abs(x), abs(z)))
    slope = np.minimum(slope, np.hypot(x, z - 2.2) - 2.256)
    mask = smooth(0.72 - (slope + 0.143 + drift) * 1.43)
    field = mix(lawn, silt, mask)
    # Split the approaching road into offset slabs, with darker stone on the outer courses.
    zz = (z + 0.019 * grain + 0.01 * rough + 50) / 0.86
    xx = (x + 0.024 * rough + 50) / 0.78 + 0.5 * np.floor(zz)
    edge, choice = tiles(xx, zz)
    chalk = mix([118, 133, 143], [242, 222, 188], 0.22 + 0.701 * choice + 0.223 * mass + 0.124 * rough)
    tile = mix([86, 82, 90], chalk, 0.33 + 0.67 * edge)
    apron = smooth(0.18 - slope * 4 + drift * 0.329)
    field = mix(field, tile, apron)
    height = blade * (1 - apron) + edge * apron
    # True north is +Z, continuous in world metres from spawn to the iris threshold.
    xtrim = np.minimum(abs(abs(x) - 1.864), abs(abs(x) - 1.547))
    rect = (z > -15) & (z < 10.93)
    ribbon = (abs(x) < 1.866) & (abs(x) > 1.546) & rect
    field = mix(field, [28, 104, 118], ribbon * (0.66 + 0.274 * edge))
    field = mix(field, [218, 155, 62], smooth((0.046 - xtrim) * 57) * rect)
    rivet = np.hypot((abs(x) - 1.711), (0.5 + z) % 0.82 - 0.41)
    field = mix(field, [247, 213, 108], smooth((0.073 - rivet) * 92) * rect)
    line = np.abs(abs(x) - 0.07)
    field = mix(field, [169, 116, 57], smooth((0.021 - line) * 97) * rect)
    arrows = (np.abs((z + 0.57 * abs(x) + 0.636) % 1.672 - 0.82) < 0.081) & (abs(x) < 0.376) & rect
    field = mix(field, [30, 114, 130], arrows * 0.873)
    # Brass and jade compass under the amber crystal, with a second disk on the northern apron.
    for ox, oz, radius in [(0, 2.2, 2.239), (0, 10.97, 3.184), (0, -13.472, 1.935)]:
        if oz - radius > z.max() + 0.4 or oz + radius < z.min() - 0.4:
            continue
        r = np.hypot(x - ox, z - oz) / radius
        a = np.arctan2(x - ox, z - oz)
        rings = (r + 0.02) * 10.0
        segments = np.floor(rings) * 4 + 8
        course, shade = tiles((a / tau + 0.5) * segments, rings)
        stone = mix([129, 121, 115], [236, 213, 162], 0.254 + 0.676 * shade + 0.186 * rough)
        mosaic = mix([64, 66, 84], stone, 0.223 + 0.777 * course)
        outer = (r > 0.714) & (r < 0.97)
        mosaic = mix(mosaic, [23, 93, 108], outer * (0.68 + 0.309 * course))
        ticks = outer & (np.cos(a * 56) > 0.56) & (r < 0.939) & (r > 0.874)
        belt = np.minimum.reduce([abs(r - q) for q in (0.33, 0.711, 0.773, 0.972, 1.006)])
        mosaic = mix(mosaic, [243, 183, 68], np.maximum(ticks, smooth((0.0143 - belt) * 163)))
        delta = (a + pi / 8) % (pi / 4) - pi / 8
        compass = r * (np.cos(delta) + abs(np.sin(delta)) * 3.154)
        mosaic = mix(mosaic, mix([37, 116, 131], [41, 77, 101], delta > 0), smooth((0.853 - compass) * 72))
        mosaic = mix(mosaic, [251, 198, 84], smooth((0.041 - abs(0.828 - compass)) * 38))
        mosaic = mix(mosaic, [255, 211, 115], smooth((0.127 - r) * 68))
        field = mix(field, mosaic, smooth((1.021 - r) * 104))
        height = np.where(r < 1.02, course, height)
    # Keep moving player and bobbing crystal out of the ambient contact map.
    shade = np.zeros_like(x)
    for u, v, w, d, yaw in [
        (-3.2, 5, 0.344, 0.344, 0),
        (3.2, 7, 0.388, 0.388, 0),
        (1.8, 7.6, 0.286, 0.286, 0),
        (-4.8, 3.5, 0.532, 0.422, 0),
        (4.8, 6, 0.622, 0.483, 0),
        (-7.8, 9.5, 2.31, 0.912, 24),
        (7.8, 10, 2.31, 0.996, -28),
        (0, 11, 3.071, 0.973, 0),
    ]:
        a = yaw * pi / 180
        p = (x - u) * np.cos(a) - (z - v) * np.sin(a)
        q = (x - u) * np.sin(a) + (z - v) * np.cos(a)
        shade = np.maximum(shade, 0.57 * np.exp(-((p / w) ** 4 + (q / d) ** 2) * 0.894))
    field = mix(field, [39, 42, 70], shade)
    field += (grain * 9 + mass * 8 + lichen * 7)[..., None]
    rgb[rows] = field.round().clip(0, 255).astype("uint8")
    dy, dx = np.gradient(height)
    uv = np.rint(np.dstack([-dx, dy]) * 4) * 12 + 128
    normal[rows, :, :2] = uv.clip(0, 255).astype("uint8")


def sky(rgb):
    h, w = rgb.shape[:2]
    u, v = np.meshgrid(np.arange(w, dtype="f") / w, 1.0 - np.arange(h, dtype="f") / h)
    gradient = mix([255, 213, 157], [39, 99, 168], smooth((v - 0.16) * 2.22) ** 0.63)
    sun = np.exp(-(((u - 0.461) / 0.076) ** 2) - ((v - 0.295) / 0.247) ** 2)
    gradient = mix(gradient, [255, 182, 103], sun * 0.716)
    rgb[:] = gradient.round().astype("uint8")
    image = Image.fromarray(rgb)
    pen = ImageDraw.Draw(image)
    rng = np.random.default_rng(1764632)
    for i in range(89):
        cx = rng.integers(0, w)
        cy = rng.integers(35, h - 57)
        colour = "#ffe7ce" if cy > h * 0.431 else "#a8c9de"
        s = rng.uniform(0.42, 1.19)
        pen.ellipse([cx - 59 * s, cy - 6 * s, cx + 88 * s, cy + 2 * s], fill=colour)
        for j in range(5):
            x = cx + s * rng.integers(-43, 46)
            r = s * rng.uniform(4, 18)
            pen.ellipse([x - r * 1.811, cy - r * 1.4, x + r * 1.811, cy + 1], fill=colour)
    x, y = w * 0.458, h * 0.706
    for r, key in [(43, "#ffd58d"), (36, "#fff0bd"), (32, "#fff9d3")]:
        pen.ellipse([x - r * 0.428, y - r, x + r * 0.428, y + r], fill=key)
    for x, y, q in [
        (w * 0.519, h * 0.74, 10),
        (w * 0.524, h * 0.72, 8),
        (w * 0.533, h * 0.737, 7),
        (w * 0.415, h * 0.698, 6),
        (w * 0.41, h * 0.72, 8),
    ]:
        pen.polygon(
            [
                (x - q * 0.5, y - q * 0.443),
                (x - q * 0.32, y - q * 0.343),
                (x, y),
                (x + q * 0.22, y - q * 0.426),
                (x + q * 0.57, y - q * 0.658),
                (x + q * 0.193, y - q * 0.15),
                (x, y + q * 0.352),
                (x - q * 0.235, y - q * 0.063),
            ],
            fill="#6e5b67",
        )
    rgb[:] = np.asarray(image)


def author(palette, output):
    out = Path(output)
    out.mkdir(parents=True, exist_ok=False)
    colors = json.loads(Path(palette).read_text(encoding="utf8"))
    field = np.zeros((H, N, 3), dtype="uint8")
    normal = np.empty_like(field)
    normal[:] = [128, 128, 255]
    for start in range(0, N, 96):
        terrace(field, normal, slice(start, start + 96))
    sky(field[N:-128])
    for index, hexcode in enumerate(colors.values()):
        x = index % 32 * 72
        y = H - (index // 32 + 1) * 32
        field[y : y + 32, x : x + 72] = [int(hexcode[i : i + 2], 16) for i in range(0, 6, 2)]
    # Quantize only the terrace. Preserve the sky gradients and exact swatch colours.
    terrace_img = Image.fromarray(field[:N]).quantize(
        colors=224, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE
    )
    field[:N] = np.asarray(terrace_img.convert("RGB"))
    Image.fromarray(field).save(out / "meridian.png", compress_level=6)
    Image.fromarray(normal).save(out / "meridian_n.png", compress_level=6)


if __name__ == "__main__":
    author(*sys.argv[1:])
