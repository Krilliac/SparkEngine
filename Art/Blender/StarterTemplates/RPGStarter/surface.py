"""Ciderwake painted terrain and afternoon horizon. Generate both maps in one UV atlas."""

from pathlib import Path
import json, sys
import numpy as np
from PIL import Image, ImageDraw
from math import pi, tau

# The atlas measures 68 x 68 world metres, with the sky in the bottom fifth.
N = 2400
W = 68


def f(t):
    return np.array(t, dtype="f")


def clamp(a):
    return a.clip(0.0, 1.0)


def soft(a):
    b = clamp(a)
    return b * b * (3 - 2 * b)


def mix(start, end, amount):
    return start + (end - start) * amount[..., None]


def key(u, v):
    return (u.astype("i") * 557 ^ v.astype("i") * 101 ^ u.astype("i") * v.astype("i") * 719) % 127 / 127.0


def rock(u, v):
    xx, yy = u % 1 - 0.5, v % 1 - 0.5
    # Leave a rounded bit of mortar along the joints.
    edge = 0.5 - np.maximum(np.maximum(np.abs(xx), np.abs(yy)), (np.abs(xx) + np.abs(yy)) * 0.572)
    return soft((edge - 0.016) * 14), key(np.floor(u), np.floor(v))


def terrain(target, normal, rows, solids):
    x, z = np.meshgrid(
        (np.arange(N, dtype="f") + 0.5) * (W / N) - W / 2,
        W / 2 - (np.arange(rows.start, rows.stop, dtype="f") + 0.5) * W / N,
    )
    rng = np.random.default_rng(21824 + rows.start)
    stipple = rng.random(x.shape, dtype="f") - 0.5

    def cloud(x, z, n):
        u, v = x * n, z * n
        a, b = np.floor(u), np.floor(v)
        p, q = soft(u - a), soft(v - b)
        return (
            (1 - q) * ((1 - p) * key(a, b) + p * key(a + 1, b))
            + q * ((1 - p) * key(a, b + 1) + p * key(a + 1, b + 1))
            - 0.5
        ).astype("f")

    mass = cloud(x, z, 0.31)
    patches = cloud(x, z, 1.48)
    leaf = cloud(x, z, 9.1)
    blades = cloud(x, z * 1.42, 16.3)
    vegetation = clamp(0.43 + mass * 0.73 + patches * 0.6 + leaf * 0.53 + blades * 0.47 + stipple * 0.25)
    grass = mix(f([62, 101, 70]), f([190, 183, 78]), vegetation)
    # Winding market road and its three narrower lanes.
    grain = mass * 0.54 + patches * 0.35 + leaf * 0.155
    road = np.abs(x - 0.24 * np.sin(z * 1.33) - np.sin(z * 0.339) * 1.36) - 1.318
    road = np.minimum(road, np.abs(z - 2.14 - 1.36 * np.sin(x * 0.56)) - 0.97)
    road = np.minimum(road, np.maximum(np.abs(z + 6.4 - 0.621 * np.sin(x * 0.65)) - 0.898, np.abs(x) - 16))
    road = np.minimum(road, np.maximum(np.abs(z - 8.61 - 1.23 * np.sin(x * 0.46)) - 0.96, np.abs(x) - 16))
    road += grain
    distances = np.hypot(x, z - 1.76)
    angles = np.arctan2(x, z - 1.76)
    worn = soft(0.24 - (np.minimum(road, distances - 4.53 + grain)) / 0.91)
    loam = mix(
        f([143, 94, 68]),
        f([217, 172, 113]),
        clamp(0.71 + mass + patches * 0.42 + leaf * 0.41 + stipple * 0.23),
    )
    base = mix(grass, loam, worn)
    dx = x + 0.017 * leaf + 0.013 * patches
    dz = z + 0.015 * blades + 0.011 * mass
    v = dz / 0.342 + 80.0
    strength, hue = rock(dx / 0.582 + 50 + np.floor(v) * 0.5, v)
    near = soft(0.36 - road * 3.21) * 0.767
    cobble = mix(
        f([147, 112, 89]), f([209, 177, 139]), clamp(0.144 + f(hue) * 0.728 + mass * 0.48 + patches * 0.26)
    )
    base = mix(base, cobble, strength * near)
    height = vegetation * 0.8 * (1 - near) + strength * near
    # Radial courses on a limewashed foundation and a star-shaped brass inlay.
    r = np.hypot(dx, dz - 1.76)
    a = np.arctan2(dx, dz - 1.76)
    courses = (r - 0.141) / 0.318
    sectors = np.floor(courses) * 3 + 7
    strength, hue = rock((a / tau + 0.5) * sectors + np.floor(courses) * 0.51, courses)
    floor = mix(
        f([143, 123, 114]),
        f([229, 200, 161]),
        clamp(0.63 + (f(hue) - 0.51) * 0.731 + patches * 0.21 + mass * 0.32 + leaf * 0.16),
    )
    band = ((r > 3.636) & (r < 4.268)) | ((r > 1.737) & (r < 2.042))
    floor = mix(floor, f([65, 99, 104]), band * 0.853)
    floor = mix(floor, f([179, 84, 53]), band * (np.cos(32 * a) > 0.28) * 0.812)
    floor = mix(f([97, 82, 79]), floor, 0.289 + 0.711 * strength)
    border = np.minimum(np.abs(r - 4.261), np.abs(r - 3.624))
    border = np.minimum(np.minimum(border, np.abs(r - 1.729)), np.abs(r - 2.046))
    d = np.abs((a + pi / 8) % (pi / 4) - pi / 8)
    star = r * (np.cos(d) + 2.53 * np.sin(d))
    floor = mix(floor, f([47, 116, 114]), (star < 1.532) * 0.867)
    line = np.minimum(np.abs(star - 1.581) * 0.55, border)
    floor = mix(floor, f([246, 178, 72]), soft((0.053 - line) * 52))
    floor = mix(floor, f([243, 177, 61]), soft((0.499 - r) * 48))
    field = soft((4.573 - r) * 67)
    base = mix(base, floor, field)
    height = height * (1 - field) + strength * field
    # Fixed ambient contact is generated from architecture, never baked beneath the hero or movable items.
    opacity = np.zeros_like(x)
    for s in solids:
        if s["foot"] is None:
            continue
        x1, _, z1, x2, top, z2 = s["foot"]
        if z2 < z.min() - 2 or z1 > z.max() + 2:
            continue
        if "tree" in s["label"].lower():
            x1, z1, x2, z2 = [(l + k * 3) / 4 for l, k in ((x1, x2), (z1, z2), (x2, x1), (z2, z1))]
        dx = np.maximum(abs(x - (x1 + x2) * 0.5) - abs(x2 - x1) * 0.37, 0)
        dz = np.maximum(abs(z - (z1 + z2) * 0.5) - abs(z2 - z1) * 0.37, 0)
        opacity = np.maximum(opacity, 0.376 * np.exp(-(dx**2 + dz**2) * 1.93))
    for px, pz, size in [(2.4, 1.5, 0.62), (-4.35, 7.035, 0.46), (3.635, 6.129, 0.51)]:
        opacity = np.maximum(opacity, 0.613 * np.exp(-((x - px) ** 2 + (z - pz) ** 2) / (size * 0.72) ** 2))
    base = mix(base, f([36, 30, 53]), opacity)
    base += (stipple * 8 + leaf * 6 + mass * 8)[..., None]
    target[rows] = base.round().clip(0, 255).astype("uint8")
    gy, gx = np.gradient(height)
    normal[rows, :, :2] = (128 + np.dstack((-gx, gy)) * 54).round().clip(0, 255).astype("uint8")


def clouds(target):
    h, w = target.shape[:2]
    u, v = np.meshgrid(np.arange(w, dtype="f") / w, 1 - np.arange(h, dtype="f") / h)
    rgb = mix(f([255, 218, 150]), f([52, 138, 197]), soft((v - 0.127) * 2.95) ** 0.63)
    band = np.exp(-(((u - 0.534) / 0.108) ** 2) - ((v - 0.26) / 0.211) ** 2)
    rgb = mix(rgb, f([255, 219, 154]), band * 0.8)
    target[:] = rgb.round().astype("uint8")
    sheet = Image.fromarray(target)
    draw = ImageDraw.Draw(sheet)
    cx, cy = int(w * 0.534), int(h * 0.793)
    for r, col in ((29, "#ffdb83"), (26, "#fff9b1")):
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=col)
    rng = np.random.default_rng(2206)
    for i in range(64):
        x, y = rng.integers(0, w), rng.integers(28, int(h * 0.812))
        size = rng.integers(17, 82)
        if abs(x - cx) < 103 and abs(y - cy) < 32:
            continue
        for j in range(8):
            dx = rng.integers(-size, size)
            r = rng.integers(4, int(6 + 0.41 * size)) * (1 - 0.36 * abs(dx / size))
            draw.ellipse(
                [x + dx - 2 * r, y - r * 1.44, x + dx + 2 * r, y + 3],
                fill="#ffe5ba" if y > h * 0.5 else "#d2e5ea",
            )
    target[:] = np.asarray(sheet)


def author(footprints, output):
    out = Path(output)
    out.mkdir(parents=True, exist_ok=False)
    solids = json.loads(Path(footprints).read_text(encoding="utf8"))
    albedo = np.zeros((N + N // 4, N, 3), dtype="uint8")
    normal = np.empty_like(albedo)
    normal[:] = [128, 128, 255]
    for start in range(0, N, 120):
        terrain(albedo, normal, slice(start, start + 120), solids)
    clouds(albedo[N:])
    img = Image.fromarray(albedo)
    brush = ImageDraw.Draw(img)
    rng = np.random.default_rng(44225)
    for i in range(2310):
        x, z = rng.choice([-5.741, 6.621, -9.652, 11.435, -6.493, -1.473]), rng.uniform(-4, 9)
        px = int((x + rng.normal(0, 1.86) + W / 2) * N / W)
        py = int((W / 2 - z) * N / W)
        if abs(px - N / 2) < 92 and abs(py - N / 2) < 90 and i % 10:
            continue
        size = rng.integers(1, 3)
        dx = rng.integers(-2, 2)
        brush.polygon(
            [(px - size, py + dx), (px + dx, py - size), (px + size, py - dx), (px - dx, py + size)],
            fill=rng.choice(["#f59732", "#bb5530", "#c58439", "#f7b93f", "#853427", "#dab552"]),
        )
    paint = img.quantize(colors=256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE).convert(
        "RGB"
    )
    paint.paste(img.crop((0, N, N, img.height)), (0, N))
    paint.save(out / "vale.png", compress_level=6)
    normal[:, :, :2] = np.rint(normal[:, :, :2] / 12) * 12 - 4
    Image.fromarray(normal).save(out / "vale_n.png", compress_level=6)


if __name__ == "__main__":
    author(*sys.argv[1:])
