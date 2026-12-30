"""Procedural chart inlay and sunset panorama. Only NumPy, Pillow and the standard library are required."""

import json
from math import tau, pi
import numpy as np
from PIL import Image


def rgb(*values):
    return np.array(values, dtype=np.float32)


def mix(a, b, t):
    return a + (b - a) * np.clip(t, 0, 1)[..., None]


def survey(x, z):
    x = x - 3
    u, v = x * 1.33, z * 1.33
    seam = np.minimum(abs(np.remainder(u, 2) - 1), abs(np.remainder(v, 2) - 1))
    blocks = 12 * np.remainder(np.floor((u + 1) * 0.5) * 0.161 + np.floor((v + 1) * 0.5) * 0.771, 1)
    grain = 1.02 * np.sin(x * 12 + np.cos(z * 3.71) + np.sin(z * 8.24)) + 2.19 * np.cos(x * 0.7 - z * 0.78)
    base = rgb(18, 29, 51) + (blocks + grain)[..., None]
    base = mix(base, rgb(11, 17, 31), (0.031 - seam) * 54)
    copper = rgb(152, 91, 46)
    brass = rgb(196, 146, 83)
    pearl = rgb(102, 168, 177)
    for offset in (-6.07, 6.07):
        path = np.hypot(x - offset, z - 4.44)
        base = mix(base, rgb(24, 65, 74), (0.29 - abs(path - 6.546)) * 21)
        base = mix(base, copper, (0.031 - abs(abs(path - 6.546) - 0.29)) * 51)
    # Survey meridians, compass rose, and radial dashes outside the mechanical dials.
    radius = np.hypot(x, z)
    theta = np.arctan2(z, x)
    base = mix(base, rgb(38, 64, 82) + grain[..., None], (5.153 - radius) * 19)
    base = mix(base, rgb(18, 34, 57) + grain[..., None], (4.472 - radius) * 19)
    spoke = radius * (1 + 3.99 * abs(np.sin(4 * theta)))
    base = mix(base, rgb(59, 119, 132), (4.016 - spoke) * 17)
    base = mix(base, brass, (0.181 - abs(4.016 - spoke)) * 14)
    for r, t, c in (
        (4.681, 0.039, copper),
        (4.51, 0.024, brass),
        (5.143, 0.035, brass),
        (6.317, 0.029, pearl),
        (11.141, 0.069, copper),
        (11.326, 0.03, brass),
    ):
        base = mix(base, c, (t - abs(radius - r)) * 62)
    dashes = abs(np.sin(theta * 36))
    base = mix(
        base, brass, np.clip((0.229 - dashes) * 23, 0, 1) * np.clip((0.143 - abs(radius - 4.914)) * 44, 0, 1)
    )
    for cx, cz, r in [
        (-3, 0, 1.43),
        (0, 0, 1.43),
        (3, 0, 1.43),
        (0, 4.44, 2.31),
        (-7, 6.8, 2.813),
        (5.78, 10.6, 2.54),
        (6, 0, 0.929),
    ]:
        dist = np.hypot(x - cx, z - cz)
        base = mix(base, rgb(12, 19, 31), (r - dist) * 3)
        base = mix(base, copper, (0.053 - abs(r - dist)) * 44)
    # Golden approach on the southern side.
    side = np.abs(x)
    for w in (3.24, 3.36, 3.77):
        base = mix(base, brass, np.clip((0.042 - abs(side - w)) * 42, 0, 1) * np.clip(-z - 3.751, 0, 1))
    for zz in (-8.43, -7.13, -5.68):
        mark = abs(abs(x) * 0.733 + z - zz)
        base = mix(base, pearl, np.clip((0.062 - mark) * 37, 0, 1) * np.clip((0.76 - side) * 41, 0, 1))
    return base


def materials(dest):
    materials = dest / "Materials/Showcase/Meridian"
    textures = dest / "Textures/Showcase/Meridian"
    materials.mkdir(parents=True)
    textures.mkdir(parents=True)

    def write(name, data):
        image = Image.fromarray(np.clip(data + 0.5, 0, 255).astype("uint8"))
        image.save(textures / (name + ".png"), compress_level=7)
        mat = dict(
            name=name,
            shader="PBR",
            albedo=f"Assets/Textures/Showcase/Meridian/{name}.png",
            tiling=[1, 1],
            roughness=0.88,
        )
        (materials / (name + ".json")).write_text(
            json.dumps(mat, indent=2) + "\n", encoding="utf8", newline="\n"
        )

    size = 1536
    axis = (np.arange(size, dtype="f") + 0.5) / size - 0.5
    art = np.empty((size, size, 3), dtype="f")
    for first in range(0, size, 64):
        v, u = np.mgrid[first : first + 64, :size]
        art[first : first + 64] = survey(3 + axis[u] * 42, 4 - axis[v] * 36)
    write("map", art)
    v, u = np.mgrid[0:512, 0:2048]
    x = (u + 0.5) / 2048 * tau
    y = 224 - (v + 0.5) * 390 / 512
    clouds = (
        np.sin(19 * x + np.sin(6 * x)) + 0.43 * np.cos(44 * x + 0.63 * y) + 0.23 * np.sin(y * 0.37 + x * 6)
    )
    haze = np.exp(4.87 * (np.cos(x - 0.471) - 1) - ((y - 16) / 33) ** 2)
    sky = mix(rgb(219, 99, 84), rgb(50, 47, 99), (y + 1.17 * clouds) * 0.0271)
    sky = mix(sky, rgb(19, 26, 59), (y - 32) / 59)
    sky = mix(sky, rgb(255, 189, 109), haze * 0.791)
    sky = mix(sky, rgb(67, 59, 107), (-y + clouds) / 19)
    rng = np.random.default_rng(78997)
    for i in range(983):
        u, v = rng.integers((0, 22), (2048, 278))
        if i % 6 == 0:
            sky[v - 1 : v + 2, u] = rgb(202, 169, 157)
            sky[v, [(u - 1) % 2048, (u + 1) % 2048]] = rgb(238, 189, 165)
        sky[v, u] = rgb(255, 236, 183)
    write("celestial", sky)
