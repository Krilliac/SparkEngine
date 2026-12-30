"""Bake the ceramic playing surface, tower windows and moody city swatches."""

from math import sin, cos, pi, tau
from random import Random
from pathlib import Path
import json, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

N = 2304
H = 3072
UNIT = N / 20.92


def court():
    image = Image.new("RGB", (N, N), "#141632")
    height = Image.new("L", (N, N), 108)
    pen, shape = ImageDraw.Draw(image), ImageDraw.Draw(height)
    rand = Random(109313)

    def point(x, z):
        return (round(N * 0.5 + UNIT * x), round(N * 0.5 - UNIT * z))

    def fill(points, tone, depth=128):
        pts = [point(*p) for p in points]
        pen.polygon(pts, fill=tone)
        if depth is not None:
            shape.polygon(pts, fill=depth)

    def tile(x, z, w, d, r, k, h=128):
        a, b = x - w * 0.5, x + w * 0.5
        c, e = z - d * 0.5, z + d * 0.5
        fill(
            [(a + r, c), (b - r, c), (b, c + r), (b, e - r), (b - r, e), (a + r, e), (a, e - r), (a, c + r)],
            k,
            h,
        )

    def line(pts, w, key, h=None):
        v = [point(*p) for p in pts]
        width = max(1, round(w * UNIT))
        pen.line(v, fill=key, width=width, joint="curve")
        if h is not None:
            shape.line(v, fill=h, width=width, joint="curve")

    def arc(x, z, r, w, a, b, k, h=None):
        count = max(14, round(abs(b - a) * r * 8))
        line(
            [
                (x + r * cos(a + (b - a) * i / count), z + r * sin(a + (b - a) * i / count))
                for i in range(count + 1)
            ],
            w,
            k,
            h,
        )

    for i in range(-7, 7):
        for j in range(-7, 7):
            x, z = (i + 0.5) * 1.61, (j + 0.5) * 1.61
            tile(x, z, 1.59, 1.59, 0.138, "#535574")
            tile(
                x,
                z - 0.015,
                1.56,
                1.543,
                0.126,
                rand.choice(["#363858", "#3c3c61", "#313553", "#343657", "#383d60"]),
            )
            if (i + j) % 3 == 0:
                tile(x, z, 1.37, 1.37, 0.063, "#2e3354")
                for t in range(4):
                    dx = 0.531 - t * 0.111
                    line([(x + dx, z + 0.47), (x + dx - 0.128, z + 0.302)], 0.039, "#171e38", 119)
            for s in (-1, 1):
                tile(x + 0.607 * s, z + 0.63 * s, 0.054, 0.054, 0.009, "#1b1d34", 119)
    # Team boundaries. A break in each rail leads the eye along the central route.
    for s, pale, bright, dark, muted in [
        (1, "#ffb6b2", "#fb426e", "#511e4a", "#953959"),
        (-1, "#9ffcf8", "#2dded5", "#10344e", "#277487"),
    ]:
        for j in (-1, 1):
            tile(j * 7.38, s * 6.997, 3.463, 4.614, 0.45, dark)
            tile(j * 7.38, s * 6.997, 3.273, 4.422, 0.461, "#282845")
            for i in range(7):
                a = 5.183 + i * 0.526
                line(
                    [
                        (j * 6.236, s * a),
                        (j * 6.414, s * a),
                        (j * 6.557, s * (a + 0.187)),
                        (j * 8.567, s * (a + 0.187)),
                    ],
                    0.031,
                    muted,
                    124,
                )
            arc(j * 7.131, s * 6.258, 0.785, 0.044, 0, tau, muted)
            arc(j * 7.131, s * 6.258, 0.587, 0.053, 0.61, 3.878, pale)
            line([(j * 7.46, s * 6.31), (j * 7.103, s * 6.31), (j * 7.103, s * 6.71)], 0.053, bright)
            line(
                [(j * 7.925, s * 3.918), (j * 7.925, s * 2.583), (j * 7.032, s * 1.711), (j * 7.032, 0)],
                0.27,
                dark,
            )
            line(
                [(j * 7.925, s * 3.918), (j * 7.925, s * 2.583), (j * 7.032, s * 1.711), (j * 7.032, 0)],
                0.052,
                bright,
            )
            for i in range(4):
                q = 0.368 + i * 0.389
                line(
                    [
                        (j * 8.16, s * q),
                        (j * 8.548, s * (q + 0.185)),
                        (j * 8.548, s * (q + 0.093)),
                        (j * 8.821, s * (q + 0.262)),
                    ],
                    0.062,
                    muted,
                )
            line(
                [(j * 9.277, 0), (j * 9.277, s * 8.668), (j * 8.668, s * 9.277), (0, s * 9.277)], 0.343, dark
            )
            line(
                [(j * 9.274, 0), (j * 9.274, s * 8.668), (j * 8.668, s * 9.274), (0, s * 9.274)],
                0.092,
                bright,
                137,
            )
            for i in range(16):
                q = 0.135 + i * 0.517
                w = 0.141 if i % 4 == 0 else 0.066
                line([(j * 9.16, s * q), (j * (8.884 if i % 4 == 0 else 9.044), s * q)], w, pale)
                line([(j * q, s * 9.16), (j * q, s * 8.997)], w, pale)
            for offset in (0, 0.11, 0.26):
                line(
                    [
                        (j * (4.831 - offset), s * 8.501),
                        (j * (4.831 - offset), s * 5.451),
                        (j * (2.127 - offset), s * 2.754),
                        (j * (2.127 - offset), s * 1.844),
                    ],
                    0.047 if offset == 0 else 0.022,
                    muted,
                )
            for i in range(5):
                x = 1.217 + i * 0.641
                fill(
                    [
                        (j * x, s * 8.724),
                        (j * (x + 0.29), s * 8.724),
                        (j * (x + 0.551), s * 8.293),
                        (j * (x + 0.26), s * 8.293),
                    ],
                    muted,
                )
        for i in range(5):
            q = 2.534 + i * 0.282
            line(
                [(-0.284, s * (q + 0.116)), (0, s * q), (0.284, s * (q + 0.116))],
                0.058,
                pale if i % 2 == 0 else bright,
            )
        arc(0, 0, 2.196, 0.152, s * 0.09, s * (pi - 0.09), dark)
        arc(0, 0, 2.196, 0.053, s * 0.117, s * (pi - 0.117), bright)
        arc(0, 0, 1.908, 0.126, s * 0.264, s * 0.92, bright)
        arc(0, 0, 1.908, 0.126, s * (pi - 0.264), s * (pi - 0.92), bright)
    for x, z, w, d in [
        (-4.5, 0.8, 0.84, 4.2),
        (4.5, -0.5, 0.84, 4.2),
        (-1.2, 6, 3.6, 0.84),
        (1.5, -6.4, 3.6, 0.84),
    ]:
        tile(x, z, w + 0.699, d + 0.699, 0.224, "#15152d", 110)
        tile(x, z, w + 0.542, d + 0.542, 0.206, "#8469bc", 124)
        tile(x, z, w + 0.462, d + 0.462, 0.189, "#271d44", 122)
        for side in (-1, 1):
            for j in range(8):
                q = (j - 3.5) * 0.317
                if d > w:
                    line([(x + side * 0.51, z + q), (x + side * 0.627, z + q + 0.119)], 0.086, "#ada5ec")
                else:
                    line([(x + q, z + side * 0.51), (x + q + 0.119, z + side * 0.627)], 0.086, "#ada5ec")
    # Central power transfer socket, exactly 1.5 m to the F interaction boundary.
    tile(0, 0, 2.899, 2.899, 0.819, "#5e4a52", 132)
    tile(0, 0, 2.767, 2.767, 0.801, "#181932", 125)
    arc(0, 0, 1.496, 0.054, 0, tau, "#ffb541", 137)
    arc(0, 0, 1.142, 0.06, 0, tau, "#8f693c")
    arc(0, 0, 0.707, 0.099, 0, tau, "#352e44")
    for i in range(16):
        a = tau * i / 16
        arc(0, 0, 1.308, 0.144, a + 0.051, a + 0.294, "#ffca54" if i % 4 == 0 else "#b4763f", 135)
        line([(0.78 * cos(a), 0.78 * sin(a)), (0.983 * cos(a), 0.983 * sin(a))], 0.035, "#ddb14e")
    for i in (-1, 1):
        line([(i * 2.68, 0), (i * 3.47, 0)], 0.116, "#fcedcd")
        line([(i * 2.751, -0.253), (i * 2.494, 0), (i * 2.751, 0.253)], 0.114, "#ffcb67")
    # Low intensity colour bleed at the team rails and core, baked in the diffuse map.
    data = np.asarray(image).copy()
    x = (np.arange(N, dtype="float32") - N * 0.5) / UNIT
    for row in range(0, N, 96):
        z = -x[row : row + 96, None]
        gray = np.exp(-np.hypot(x, z) * 0.722)
        wash = np.exp(-np.abs(9.617 - np.abs(z)) * 0.842) + 0.46 * np.exp(-np.abs(9.6 - np.abs(x)) * 0.842)
        gain = gray[:, :, None] * [67, 38, 12] + wash[:, :, None] * np.where(
            z[:, :, None] > 0, [56, 3, 19], [0, 51, 47]
        )
        data[row : row + 96] = np.clip(data[row : row + 96] + gain, 0, 255).astype(np.uint8)
    # Filter the height field before differentiating to avoid sparkling one-pixel seams.
    y, x = np.gradient(np.asarray(height.filter(ImageFilter.GaussianBlur(1.455)), dtype="float32") * 0.084)
    n = np.stack([-x, y, np.ones_like(x)], axis=-1)
    norm = np.clip(n * (127 / np.linalg.norm(n, axis=2))[:, :, None] + 128, 0, 255).astype(np.uint8)
    return data, norm


def city(d):
    rand = Random(51908)
    for i in range(24):
        x, z = i % 12 * 192, N + i // 12 * 192

        def rect(a, b, w, h, k):
            d.rectangle((x + a, z + b, x + a + w - 1, z + b + h - 1), k)

        rect(0, 0, 192, 192, rand.choice(["#171731", "#18182d", "#241b40", "#312357"]))
        color = rand.choice(["#ff629e", "#db72f4", "#7498ff", "#51d4ed", "#856fea", "#f7a273"])
        if i < 12:
            rect(9, 9, 174, 174, "#373153")
            rect(15, 15, 162, 162, "#272541")
            rect(15, 15, 161, 3, color)
            for k in range(2):
                a = rand.randrange(23, 85)
                b = 23 + k * 73
                rect(a, b, 82, 54, "#12132c")
                for j in range(6):
                    rect(a + 6, b + 6 + j * 7, 64, 3, "#4a436d")
        else:
            for row in range(7):
                for col in range(8):
                    tint = rand.choice([color, "#8b75c8", "#595196"]) if rand.random() < 0.51 else "#101022"
                    rect(9 + col * 22, 8 + row * 26, 17, 11, tint)
            rect(3, 3, 3, 186, color)

    # Distant skyline and cloud haze above tower roofs.
    for i in range(192):
        y = N + 384 + i
        t = i / 191
        glow = max(0, 1 - abs(t - 0.809) * 4.1)
        d.line(
            (0, y, 2303, y),
            (round(11 + 25 * t + 76 * glow), round(8 + 11 * t + 15 * glow), round(41 + 36 * t + 47 * glow)),
        )
    for i in range(35):
        start = rand.randrange(0, 2226)
        a = N + 384 + rand.randrange(94, 163)
        d.polygon(
            [(start, a), (start + 43, a - 2), (start + 84, a), (start + 97, a + 2)],
            rand.choice(["#3b225f", "#472b70", "#723359"]),
        )
    for i in range(890):
        x = rand.randrange(0, N)
        y = N + 384 + rand.randrange(3, 137)
        d.point((x, y), fill=rand.choice(["#7169b2", "#9380df", "#4376a3", "#8f5a98"]))
    for x in range(0, N, 8):
        top = N + 384 + rand.randrange(146, 178)
        d.rectangle((x, top, x + 9, N + 575), "#311c52")
        d.line((x + 1, top + 4, x + 1, top + 7), "#dd5eaa")


def author(palette, output):
    root = Path(output)
    root.mkdir(parents=True, exist_ok=False)
    colors = json.loads(Path(palette).read_text(encoding="utf8"))
    field, norm = court()
    albedo = Image.new("RGB", (N, H), "#16152e")
    albedo.paste(Image.fromarray(field))
    normal = Image.new("RGB", (N, H), (128, 128, 255))
    normal.paste(Image.fromarray(norm))
    pen = ImageDraw.Draw(albedo)
    city(pen)
    for idx, key in enumerate(colors.values()):
        x = idx % 32 * 72
        y = H - (idx // 32 + 1) * 64
        pen.rectangle((x, y, x + 71, y + 63), "#" + key)
    albedo.save(root / "nightshift.png", compress_level=6)
    normal.save(root / "nightshift_n.png", compress_level=6)


if __name__ == "__main__":
    author(*sys.argv[1:])
