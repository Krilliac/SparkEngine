"""Paint Oakhollow surfaces in world coordinates. No downloaded source art."""

from math import tau, pi
from projection import DISTANCES, UVS
import numpy as np
from PIL import Image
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


def grass(x, z):
    n = (
        0.41
        + 0.22 * np.sin(x * 0.64 + z * 0.3)
        + 0.18 * np.sin(z * 0.93 - x * 0.32)
        + 0.13 * np.cos(1.61 * x + 1.83 * z)
        + 0.08 * np.cos(5 * x - 3.2 * z)
    )
    field = mix(rgb(89, 104, 125), rgb(253, 207, 148), n)
    road = np.minimum(np.abs(x - 1.13 - 0.68 * np.sin(z * 0.64)), np.abs(z - 2.74 - 0.69 * np.cos(x * 0.87)))
    m, f = stone(x * 1.2 + 0.5 * np.floor(z * 1.4), z * 1.4)
    return mix(
        field, mix(rgb(135, 81, 89), rgb(251, 150, 184), m * (0.88 + 0.12 * f)), fade((2.3 + n - road) * 1.41)
    )


def floor(x, z, indoor):
    # Dusty stepping stones gather into a rosette at the party, surrounded by repeated oak leaves.
    dx = x - 1.02
    dz = z - 0.14
    r = np.hypot(dx, dz)
    a = np.arctan2(dz, dx)
    n = (
        0.5
        + 0.27 * np.sin(x * 0.82 - z * 0.47)
        + 0.21 * np.cos(z * 1.28 + x * 0.93)
        + 0.09 * np.cos(x * 6.21 - z * 2.14)
    )
    base = grass(x, z) * rgb(0.265, 0.55, 0.26)
    m, k = stone(x / 0.673 + 0.5 * np.floor(z / 0.426), z / 0.426)
    tile = mix(rgb(48, 42, 51), rgb(182, 153, 118), m * (0.69 + 0.22 * k + 0.04 * n))
    path = np.minimum(np.abs(x - 1.31 - 0.84 * np.sin(z * 0.52)), np.abs(z - 2.3 - 0.62 * np.cos(x * 0.56)))
    inlay = fade((5.31 - r) * 2.34)
    route = fade((2.21 + 0.86 * n + 0.31 * k - path) * 3.46)
    if indoor:
        p, f = stone(x / 1.32 + np.floor(z / 0.81) * 0.5, z / 0.81)
        base = mix(rgb(28, 22, 32), rgb(92, 99, 117), p * (0.51 + 0.33 * f + 0.08 * n))
        band = fade((0.09 - np.abs(np.abs(x - 1) - 4.21)) * 34)
        band = np.maximum(band, fade((0.07 - np.abs(np.abs(x - 1) - 4.51)) * 31))
        base = mix(base, rgb(177, 121, 65), band)
        tile = mix(rgb(46, 39, 57), rgb(153, 142, 163), m * (0.62 + 0.26 * k + 0.07 * n))
    paved = mix(base, tile, np.maximum(inlay, route))
    stonework, t = stone(a * 52 / tau, r / 0.428)
    rim = mix(rgb(51, 47, 56), rgb(191, 168, 121), stonework * (0.76 + 0.22 * t))
    paved = mix(paved, rim, fade((0.78 - np.abs(r - 3.87)) * 34))
    paved = mix(paved, rgb(242, 181, 77), fade((0.063 - np.abs(r - 3.03)) * 46))
    paved = mix(paved, rgb(89, 61, 49), fade((0.276 - np.abs(r - 3.85)) * 34))
    # Amber resin leaves and copper stems set into the darkened braid.
    phase = a * 24
    q = r - 3.85
    curve = np.sin(phase) * 0.146
    leaf = fade((0.139 - np.abs(q - curve) - 0.173 * np.abs(np.cos(phase))) * 39)
    paved = mix(
        paved, rgb(220, 142, 66), np.maximum(leaf, fade((0.03 - np.abs(q - 0.059 * np.sin(phase))) * 44))
    )
    paved = mix(paved, rgb(232, 156, 62), fade((0.065 - np.abs(r - 4.61)) * 43))
    # The combat centre remains uncluttered. Four petals on each compass diagonal.
    petal = r * (1 + 0.73 * np.abs(np.sin(4 * a + pi)))
    centre = mix(rgb(40, 67, 68), rgb(81, 102, 95), n)
    centre = mix(centre, rgb(224, 167, 86), fade((0.13 - np.abs(2.72 - petal)) * 15))
    centre = mix(centre, rgb(217, 165, 94), fade((0.057 - np.abs(r - 1.02)) * 41))
    centre = mix(centre, rgb(32, 67, 84), fade((0.89 - r) * 37))
    centre = mix(centre, rgb(219, 158, 72), fade((0.61 - r * 1.76 * (1.34 + np.cos(4 * a))) * 36))
    paved = mix(paved, centre * (0.74 + 0.26 * m[..., None]), fade((3.04 - r) * 49))
    # Graded moss and a soft contact skirt, shared by all five adventure locations.
    shade = np.ones_like(x)
    for xx, zz, rx, rz in [
        (0.2, -0.35, 0.78, 0.59),
        (-1.61, 1.94, 0.75, 0.68),
        (3.96, 0.47, 0.77, 0.68),
        (-2.27, -1.81, 0.63, 0.62),
        (4.42, -1.81, 0.62, 0.62),
        (1.22, 7.3, 1.05, 0.61),
    ]:
        shade *= 1 - 0.64 * fade(1 - ((x - xx) / rx) ** 2 - ((z - zz) / rz) ** 2)
    skirt = np.minimum(39 - np.abs(x - 1.5), 39 - np.abs(z - 2.7))
    if not indoor:
        # Fine copper borders on both sides of the entrance path.
        edge = fade((0.078 - np.abs(np.abs(x - 1.29 - 0.82 * np.sin(z * 0.52)) - 2.49)) * 24) * fade(-z - 3.6)
        paved = mix(paved, rgb(223, 141, 54), edge * 0.69)
    shade *= 1 - 0.27 * fade((r - 4.26) * 0.29) * fade(
        0.53 + 0.5 * np.sin(0.32 * x - 0.58 * z) + 0.31 * np.cos(1.07 * x + z * 0.52)
    )

    return mix(base, paved * shade[..., None], fade(skirt * 0.78)), 0.57 * m + stonework * 0.37 * fade(
        (0.79 - np.abs(r - 3.87)) * 31
    )


def materials(target):
    textures = target / "Textures/RPG/Oakhollow"
    materials = target / "Materials/RPG/Oakhollow"
    textures.mkdir(parents=True)
    materials.mkdir(parents=True)

    def save(name, data, normals=False):
        texture = Image.fromarray(np.clip(data + 0.5, 0, 255).astype("uint8"))
        texture.save(textures / (name + ".png"), compress_level=7)
        mat = dict(
            name=name,
            shader="PBR",
            albedo=f"Assets/Textures/RPG/Oakhollow/{name}.png",
            tiling=[1, 1],
            roughness=0.86,
        )
        if name == "ashlar":
            mat["normal"] = "Assets/Textures/RPG/Oakhollow/square_n.png"
        if normals:
            mat["normal"] = f"Assets/Textures/RPG/Oakhollow/{name}_n.png"
        (materials / (name + ".json")).write_text(
            json.dumps(mat, indent=2) + "\n", encoding="utf8", newline="\n"
        )

    rng = np.random.default_rng(7618093)
    for name, n, w in [("square", 1536, 78), ("ashlar", 1536, 78), ("meadow", 768, 144)]:
        u = (np.arange(n, dtype="f") + 0.5) / n - 0.5
        axis = u * w if name == "meadow" else (np.sign(u) * np.interp(np.abs(u), UVS, DISTANCES)).astype("f")
        buf = np.empty((n, n, 3), dtype="f")
        h = np.empty((n, n), dtype="f")
        for start in range(0, n, 64):
            y, x = np.mgrid[start : start + 64, :n]
            x = axis[x] + (0 if name == "meadow" else 1.5)
            z = -axis[y] + (0 if name == "meadow" else 2.7)
            idx = slice(start, start + 64)
            if name != "meadow":
                buf[idx], h[idx] = floor(x, z, name == "ashlar")
            else:
                buf[idx] = grass(x, z)
            buf[idx] += rng.normal(0, 0.75 if name != "meadow" else 1.72, x.shape)[..., None]
        save(name, (buf / 3).round() * 3, name == "square")
        if name == "square":
            v, u = np.gradient(h)
            ns = np.stack((-u * 0.8, -v * 0.8, np.ones_like(v)), axis=-1)
            normals = 127.5 + 127.5 * ns / np.linalg.norm(ns, axis=-1)[..., None]
            Image.fromarray((normals + 0.5).astype("uint8")).save(textures / "square_n.png", compress_level=7)
    # Cylindrical panorama, seam facing north. Use repeated horizontal sky bands.
    n = 512
    t = 1 - (np.arange(n) + 0.5) / n
    grad = mix(rgb(243, 144, 92), rgb(220, 187, 137), fade((t - 0.302) * 16))
    grad = mix(grad, rgb(58, 143, 188), fade((t - 0.332) * 5.88))
    grad = mix(grad, rgb(36, 55, 105), fade((t - 0.461) * 4.1))
    save("honey_sky", np.repeat(grad[:, None, :], 8, axis=1))
