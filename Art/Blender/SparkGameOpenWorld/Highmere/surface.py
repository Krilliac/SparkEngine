"""Alpine turf, camp contact shapes, worn riverbank and sunrise gradient. Coordinates in metres."""

import json
import numpy as np
from PIL import Image


def mix(a, b, t):
    return a + (b - a) * np.clip(t, 0, 1)[..., None]


def colour(*c):
    return np.array(c, dtype=np.float32)


def basin(x, z):
    # Multiple octaves of irregular stripes follow the road to the ford.
    east = x + 0.87 * np.sin(0.41 * z + 0.4 * np.sin(0.7 * x)) + 0.36 * np.cos(0.91 * z - 0.56 * x)
    north = z + 1.35 * np.cos(0.25 * x + 0.34 * z) + 0.4 * np.sin(0.89 * x + 0.99 * z)
    ridge = (
        np.sin(0.37 * east + np.cos(0.23 * z) * 2.6)
        + np.sin(0.77 * north + np.sin(0.24 * x) * 4)
        + np.sin(0.27 * x - 0.38 * z)
    )
    stems = (
        np.sin(6.3 * east + 0.539 * z + np.cos(2.3 * north) * 2.9)
        + np.sin(4.3 * z + np.sin(2.1 * east) * 2.61)
        + np.sin(8.73 * x - 6 * north)
    )
    washed = np.sin(0.17 * north + 1.3 * np.sin(east * 0.1)) + np.cos(0.19 * east + 0.069 * z)
    grass = mix(colour(31, 69, 47), colour(86, 113, 52), 0.54 + ridge * 0.196 + stems * 0.052)
    grass = mix(grass, colour(151, 131, 58), -0.184 + washed * 0.28 + ridge * 0.178 + stems * 0.057)
    dist = np.abs(x) - 1.66
    dist = np.minimum(dist, np.maximum(np.abs(z - 2) - 0.835, np.abs(x - 6) - 5.99))
    camp = np.minimum(np.hypot(x - 6, (z + 1) * 1.119) - 2.296, np.hypot(x - 12, (z - 4) * 1.295) - 3.95)
    edge = np.minimum(dist, camp) + 0.184 * ridge + 0.057 * stems
    grass = mix(grass, colour(117, 124, 57), (1.32 - edge) * 0.81)
    grass = mix(grass, colour(122, 89, 62), (0.482 - edge) * 1.891)
    bank = np.abs(z - 14) - 3.5 + 0.131 * ridge + 0.072 * stems
    grass = mix(grass, colour(32, 92, 68), (2.2 - bank) * 0.46)
    grass = mix(grass, colour(111, 134, 106), (0.813 - bank) * 1.57)
    shade = np.ones_like(x)
    # Terrain contact is fixed to props, never the moving explorer.
    for a, b, rx, rz in [
        (-6.75, -8.5, 3.72, 3.33),
        (-10, 5, 3.92, 4),
        (-3, 1, 1.89, 1.47),
        (-8, -3, 1.7, 0.77),
        (-11, -1, 1.81, 0.77),
        (10.19, -5, 1.74, 0.81),
        (6, -1, 2.26, 2.26),
        (9, 6, 3.78, 3.1),
        (15, 7, 3.48, 2.99),
        (14, 3, 1.94, 1.94),
        (9, 21, 2.35, 2.64),
        (2.89, -1.3, 0.89, 0.86),
        (10.77, -13.11, 2, 1.72),
        (13.59, -16.81, 2.84, 2.39),
        (18.25, -11.38, 3, 2.4),
        (-12.72, -16.4, 2, 1.8),
        (-10.17, -11.25, 2, 2.2),
        (-16, -12, 3.14, 2.59),
        (15, -13, 3, 2.5),
        (19, -5, 2.21, 1.87),
        (21, 1, 3, 2.51),
        (15, -5, 2.23, 1.85),
        (-13, -5, 2.63, 2.05),
    ]:
        shade *= 1 - 0.642 * np.clip(1 - ((x - a) / rx) ** 2 - ((z - b) / rz) ** 2, 0, 1)
    grass *= shade[..., None]
    rim = np.minimum(64 - np.abs(x), 64 - np.abs(z - 16))
    return mix(colour(19, 47, 24), grass, rim * 0.046)


def materials(target):
    textures = target / "Textures/OpenWorld/Highmere"
    materials = target / "Materials/OpenWorld/Highmere"
    textures.mkdir(parents=True)
    materials.mkdir(parents=True)

    def save(name, values):
        image = Image.fromarray(np.clip(values + 0.5, 0, 255).astype("uint8"))
        image.save(textures / (name + ".png"), compress_level=7)
        material = dict(
            name=name,
            shader="PBR",
            albedo=f"Assets/Textures/OpenWorld/Highmere/{name}.png",
            tiling=[1, 1],
            roughness=0.89,
        )
        (materials / (name + ".json")).write_text(
            json.dumps(material, indent=2) + "\n", encoding="utf8", newline="\n"
        )

    rng = np.random.default_rng(9482556)
    n = 1280
    axis = ((np.arange(n, dtype="f") + 0.5) / n - 0.5) * 128
    buf = np.empty((n, n, 3), dtype="f")
    for start in range(0, n, 64):
        y, x = np.mgrid[start : start + 64, :n]
        buf[start : start + 64] = basin(axis[x], 16 - axis[y]) + rng.normal(0, 2.06, (64, n))[..., None]
    save("watershed", (buf / 3).round() * 3)

    v, u = np.mgrid[0:768, 0:384]
    y = 530 - (v + 0.5) * 694 / 768
    x = 720 * np.sin((u + 0.5) / 384 * np.pi * 2)
    sky = mix(colour(243, 152, 91), colour(99, 158, 183), (y + 1) * 0.012)
    sky = mix(sky, colour(48, 93, 149), (y - 81) / 142)
    halo = np.exp(-(((x - 92) / 129) ** 2) - ((y - 70) / 82) ** 2)
    sky = mix(sky, colour(255, 219, 143), halo * 0.89)
    save("dawn", sky)

    v, u = np.mgrid[0:1024, 0:128]
    x = (u + 0.5) / 128 - 0.5
    z = (v + 0.5) / 1024 - 0.5
    irregular = (
        np.sin(x * 55 + np.sin(66 * z)) + np.cos(z * 361 + np.sin(x * 22) * 3) + np.sin(z * 151 + x * 27)
    )
    ruts = np.exp(-95 * (np.abs(x + 0.042 * np.sin(23 * z)) - 0.256) ** 2)
    path = mix(colour(97, 97, 82), colour(171, 149, 123), 0.34 + 0.48 * ruts + 0.082 * irregular)
    save("roadbed", path + rng.normal(0, 4, x.shape)[..., None])
