"""Paint Shardhaven surfaces in world coordinates. No downloaded source art."""

from pathlib import Path
from math import tau, pi, sin, cos
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
import json


def rgb(*values):
    return np.asarray(values, dtype="f")


def fade(x):
    t = np.clip(x, 0, 1)
    return (3 - 2 * t) * t * t


def mix(a, b, t):
    return a + (b - a) * t[..., None]


def stone(x, y):
    i = np.floor(x).astype("i")
    j = np.floor(y).astype("i")
    u = np.abs(x - i - 0.5)
    v = np.abs(y - j - 0.5)
    f = (i * 3727 ^ j * 33957 ^ i * j * 88271) % 127 / 127.0
    d = 0.5 - np.maximum(np.maximum(u, v), 0.576 * (u + v))
    return fade((d - 0.018) * 14), f


def floor(x, z):
    # Radiating voussoirs surround the fountain and approach compass.
    r = np.hypot(x, z - 2)
    a = np.arctan2(x, z - 2)
    angle = np.arctan2(x, z + 9.3)
    q = np.hypot(x, z + 9.3)
    m, v = stone(x / 0.92 + np.floor(z / 0.52) * 0.5, z / 0.52)
    f = m * (0.87 + 0.11 * v) + 0.105
    cobble = mix(rgb(89, 92, 104), rgb(206, 191, 162), f)
    radial, k = stone(a * 60 / tau, r / 0.51)
    ring = radial * (0.86 + 0.14 * k)
    color = mix(rgb(49, 58, 66), rgb(198, 172, 129), ring)
    color = mix(color, rgb(250, 187, 93), fade((0.09 - np.abs(r - 2.03)) * 35))
    color = mix(color, rgb(82, 139, 137), fade((0.28 - np.abs(r - 2.35)) * 35) * ring)
    plaza = mix(cobble, color, fade((5.17 - r) * 30))
    plaza = mix(plaza, rgb(245, 198, 141), fade((0.096 - np.abs(r - 5.21)) * 35))
    # Eight-point compass with split enamel and a stepped gilt rim.
    half = np.abs(((angle + pi / 8) % (pi / 4)) - pi / 8)
    ray = q * np.sin(half)
    left = q * np.cos(half)
    point = left + 3.34 * ray
    field = mix(rgb(69, 133, 132), rgb(46, 86, 107), q / 3.4)
    field = mix(field, rgb(58, 61, 70), fade((q - 2.49) * 36))
    field = mix(field, rgb(244, 194, 108), fade((0.088 - np.abs(q - 2.67)) * 46))
    field = mix(field, rgb(253, 229, 162), fade((0.046 - np.abs(q - 3.02)) * 45))
    field = mix(field, rgb(255, 203, 133), fade((0.16 - ray) * 52) * fade((q - 2.53) * 41))
    star = mix(rgb(231, 148, 70), rgb(253, 237, 202), fade(50 * np.sin(8 * angle)))
    field = mix(field, star, fade((2.54 - point) * 28))
    field = mix(field, rgb(255, 221, 113), fade((0.527 - q) * 42))
    field = mix(field, rgb(35, 105, 110), fade((0.363 - q) * 41))
    plaza = mix(plaza, field * (0.83 + 0.17 * m[..., None]), fade((3.22 - q) * 35))
    # Inlaid braid at the avenue margins, and matching quay stones.
    edge = np.minimum(22 - np.abs(x), 22 - np.abs(z - 4))
    trim = (
        fade((0.39 - np.abs(np.abs(x) - 3.63)) * 27)
        * fade((r - 4.47) * 16)
        * fade((14.5 - np.abs(z - 0.76)) * 22)
    )
    stripe = mix(rgb(71, 93, 95), rgb(211, 177, 112), fade((0.17 - np.abs((z % 1.42) - 0.71)) * 21))
    plaza = mix(plaza, stripe, trim)
    plaza = mix(plaza, mix(rgb(91, 91, 103), rgb(146, 146, 149), m), fade((1.73 - edge) * 21))
    plaza = mix(plaza, rgb(229, 184, 123), fade((0.15 - np.abs(edge - 1.61)) * 23))
    # Copper dock circles east and west, beneath the sundial and the ambassador's awning.
    cx = x - 12.8
    cz = z + 10.0
    badge = np.hypot(cx, cz)
    t = np.arctan2(cx, cz)
    textile = mix(rgb(93, 62, 82), rgb(158, 59, 62), fade((2.87 - badge) * 6.8))
    textile = mix(textile, rgb(227, 157, 88), fade((0.109 - np.abs(badge - 2.648)) * 34))
    textile = mix(textile, rgb(242, 191, 109), fade((0.097 - np.abs(badge - 2.31)) * 37))
    petal = fade((1.83 - badge * (1 + 1.21 * np.abs(np.sin(4 * t)))) * 16)
    textile = mix(textile, rgb(251, 197, 101), petal)
    textile = mix(textile, rgb(61, 108, 117), fade((0.685 - badge) * 26))
    textile = mix(textile, rgb(247, 186, 119), fade((0.332 - badge) * 24))
    plaza = mix(plaza, textile * (0.85 + 0.15 * m[..., None]), fade((3.3 - badge) * 28))
    shade = np.ones_like(x)

    def ground(cx, cz, w, d, yaw=0):
        b = yaw * tau / 360
        u = (x - cx) * cos(b) - (z - cz) * sin(b)
        v = (z - cz) * cos(b) + (x - cx) * sin(b)
        return 0.65 * fade((1.05 - np.maximum(np.abs(u) - w, np.abs(v) - d)) * 0.77)

    for c in [
        (0, 2, 1.13, 1.13),
        (0, 24, 7.56, 4.59),
        (14.5, 1.5, 2.41, 2.42),
        (-14.5, 2, 2.43, 2.12),
        (-9.5, 9.5, 1.52, 1.07, 140),
        (8.5, -5.5, 1.72, 1.17, -120),
        (-8.8, -5.2, 1.56, 1.03, 40),
        (9.5, 8.8, 1.6, 1.16, -140),
        (-12.8, -10, 3.02, 2.4, 170),
        (13.98, 13.98, 2.91, 1.87, -135),
    ]:
        shade *= 1 - ground(*c)
    for px, pz in [
        (4.6, -2.5),
        (4.2, 15.2),
        (6.1, -9.8),
        (7.4, 4.3),
        (4.9, 11.8),
        (11.5, -6),
        (7.6, 19),
        (21, 19),
        (22, -8),
    ]:
        dist = (np.abs(x) - px) ** 2 + (z - pz) ** 2
        shade *= 1 - 0.46 * fade(1 - dist / (1.49 if px < 17 else 13.6))
        if px in (4.6, 4.2, 6.1, 7.4):
            plaza = mix(plaza, rgb(255, 201, 123), 0.63 * fade(1 - dist / 3.71))
    for nx, nz in [
        (10.2, 2.3),
        (-10, 3.2),
        (-8.2, 8.3),
        (-3, 17.5),
        (3, 17.5),
        (10.8, 11.2),
        (3.8, 4.6),
        (-3.4, 1.4),
        (6.4, -5.9),
        (-7.1, -7.3),
    ]:
        shade *= 1 - 0.55 * fade(1 - ((x - nx) / 0.57) ** 2 - ((z - nz) / 0.49) ** 2)
    return plaza * shade[..., None], m * 0.63 + radial * fade((4.72 - r) * 9) * 0.34


def grass(x, z):
    noise = (
        0.5
        + 0.23 * np.sin(0.17 * x + 0.21 * z)
        + 0.18 * np.sin(0.67 * z - 0.193 * x)
        + 0.07 * np.cos(2.23 * x + 2.6 * z)
    )
    meadow = mix(rgb(82, 105, 93), rgb(188, 163, 124), noise)
    walk = np.minimum(np.abs(x), np.abs(z - 2))
    # Fan out to the east gate, lighthouse, mooring and hall.
    for x0, z0, x1, z1 in [
        (14, 14, 35, 32),
        (-8, 12, -31, 39),
        (16, 14, 20, 51),
        (-32, 39, 35, 32),
        (14, 2, 35, 32),
    ]:
        d, e = x1 - x0, z1 - z0
        f = np.clip(((x - x0) * d + (z - z0) * e) / (d * d + e * e), 0, 1)
        walk = np.minimum(walk, np.hypot(x - x0 - f * d, z - z0 - f * e))
    block, v = stone(x / 1.51 + np.floor(z / 0.97) * 0.5, z / 0.97)
    return mix(
        meadow,
        mix(rgb(125, 83, 92), rgb(245, 160, 197), block * (0.86 + v * 0.14)),
        fade((3.6 + noise - walk) * 1.6),
    )


def materials(target):
    textures = target / "Textures/MMO/Shardhaven"
    materials = target / "Materials/MMO/Shardhaven"
    textures.mkdir(parents=True)
    materials.mkdir(parents=True)

    def save(name, data, normals=False):
        texture = Image.fromarray(np.clip(data + 0.5, 0, 255).astype("uint8"))
        texture.save(textures / (name + ".png"), compress_level=7)
        mat = dict(
            name=name,
            shader="PBR",
            albedo=f"Assets/Textures/MMO/Shardhaven/{name}.png",
            tiling=[1, 1],
            roughness=0.86,
        )
        if normals:
            mat["normal"] = f"Assets/Textures/MMO/Shardhaven/{name}_n.png"
        (materials / (name + ".json")).write_text(
            json.dumps(mat, indent=2) + "\n", encoding="utf8", newline="\n"
        )

    rng = np.random.default_rng(7618093)
    for name, n, w in [("plaza", 2048, 44), ("meadow", 1280, 200)]:
        buf = np.empty((n, n, 3), dtype="f")
        h = np.empty((n, n), dtype="f")
        for start in range(0, n, 64):
            y, x = np.mgrid[start : start + 64, :n]
            x = (x.astype("f") + 0.5) * w / n - w * 0.5
            z = w * 0.5 + 4 - (y.astype("f") + 0.5) * w / n
            idx = slice(start, start + 64)
            if name == "plaza":
                buf[idx], h[idx] = floor(x, z)
            else:
                buf[idx] = grass(x, z)
            buf[idx] += rng.normal(0, 0.84 if name == "plaza" else 2.37, x.shape)[..., None]
        save(name, (buf / 3).round() * 3, name == "plaza")
        if name == "plaza":
            v, u = np.gradient(h)
            ns = np.stack((-u * 0.8, -v * 0.8, np.ones_like(v)), axis=-1)
            normals = 127.5 + 127.5 * ns / np.linalg.norm(ns, axis=-1)[..., None]
            Image.fromarray((normals + 0.5).astype("uint8")).save(textures / "plaza_n.png", compress_level=7)
    # Cylindrical panorama, seam facing north. Use repeated horizontal sky bands.
    n = 512
    t = 1 - (np.arange(n) + 0.5) / n
    grad = mix(rgb(255, 198, 133), rgb(115, 189, 213), fade((t - 0.355) * 8.9))
    grad = mix(grad, rgb(38, 92, 155), fade((t - 0.438) * 5.42))
    save("apricot_sky", np.repeat(grad[:, None, :], 8, axis=1))
