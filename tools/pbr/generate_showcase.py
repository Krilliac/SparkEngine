"""Six original wrap-tiled materials for generate_default_assets.py --showcase-only.

Reference renders use Python 3.12, NumPy 2.5.2, SciPy 1.18.1 and Pillow 12.3.0.
Work on the 255 distinct samples of each periodic axis. Sample the endpoints at
u,v=1 only *after* filtering and differentiation on the torus. This keeps even
the tangent vectors continuous across a repeated tile.
"""

import json
import os
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter

SIDE = 255
Y, X = np.indices((SIDE, SIDE)) / SIDE
TAU = 2 * np.pi


def noise(seed, sigma):
    field = np.random.Generator(np.random.PCG64(seed)).standard_normal(X.shape)
    field = gaussian_filter(field, sigma, mode="wrap")
    return (field - field.mean()) / field.std()


def smooth(value):
    t = np.clip(value, 0, 1)
    return t * t * (3 - 2 * t)


def mix(a, b, mask):
    weight = smooth(mask)[..., None]
    return (1 - weight) * a + weight * b


def paint(color, gain):
    return gain[..., None] * color


def edge(coord):
    """Unsigned distance to the nearest periodic grid line."""
    return np.abs((coord + 0.5) % 1 - 0.5)


def ashlar():
    grit, dust, wear = noise(101, 0.5), noise(102, 4), noise(103, 14)
    row = 6 * Y + 0.3 + 0.013 * dust
    col = 3 * X + 0.25 + 0.5 * np.floor(row) + 0.008 * dust
    joint = np.minimum(edge(row) * 42, edge(col) * 85)
    face = smooth((joint - 0.65 - 0.4 * grit - 0.35 * dust) / 3.3)
    variation = np.cos(TAU * (np.floor(col) / 3 + np.floor(row) / 6 * 2))
    stone = mix((104, 104, 103), (196, 172, 134), 0.52 + 0.19 * variation + 0.09 * wear)
    moss = smooth(-0.82 - wear + 0.28 * grit) * (1 - face * 0.8)
    base = mix((56, 49, 48), stone, 0.18 + 0.82 * face)
    color = mix(base, (96, 109, 61), moss)
    height = 2.5 * face + 0.14 * grit + 0.2 * dust + 0.31 * wear
    return paint(color, 1 + 0.05 * grit + 0.04 * dust), height, 0.91 - face * 0.17 + grit * 0.04, 0, None


def bronze():
    patina, pitting, brush = noise(201, 8), noise(202, 0.6), noise(203, (0.25, 5))
    band = edge(Y * 2) * 128
    rail = smooth((band - 7) / 2) - smooth((band - 16) / 2)
    line = np.exp(-((band - 12) / 1.1) ** 2)
    # Interlaced lozenges chased into the raised central band.
    lattice = np.abs(edge(8 * X) * 32 + np.abs(band - 41) - 17)
    inlay = smooth(2.7 - lattice) * smooth((band - 21) / 2)
    radius = np.hypot(edge(X * 8) * 32, band - 41)
    stud = smooth((6.5 - radius) / 2.2)
    relief = rail + 0.55 * line + 0.82 * inlay + 1.5 * stud
    oxide = smooth(0.31 + 0.49 * patina + 0.14 * pitting - 0.76 * relief)
    metal = mix((142, 77, 41), (242, 183, 88), relief * 0.76 + 0.11 * brush)
    color = mix(metal, (43, 107, 95), oxide)
    height = relief + 0.05 * brush + 0.12 * pitting * oxide
    return paint(color, 1 + 0.055 * pitting), height, 0.38 + 0.4 * oxide - 0.12 * rail, 0.94 - 0.8 * oxide, None


def carbon():
    u, v = 2 * X + 0.12, 2 * Y + 0.15
    a, b = edge(u) * 128, edge(v) * 128
    bevel = smooth((np.minimum(np.minimum(a, b), (a + b - 17) * 0.71) - 1) / 4)
    # A two-over/two-under twill, cut away around countersunk fasteners.
    i, j = 24 * (X + Y), 24 * (X - Y)
    thread = np.where((np.floor(i) - np.floor(j)) % 4 < 2, i, j)
    tow = np.sin(np.pi * (thread % 1)) ** 2
    radius = np.hypot(a - 16, b - 16)
    rim, bolt = smooth(8 - radius), smooth(5.2 - radius)
    slot = smooth(1.4 - np.abs(a - b)) * bolt
    stripe = smooth(2 - np.abs(a + b - 29)) * (1 - rim)
    color = mix((12, 19, 28), (61, 77, 87), (0.2 + 0.65 * tow) * bevel)
    color = mix(mix(color, (8, 11, 15), rim), (144, 157, 167), bolt - slot)
    color = mix(color, (250, 153, 47), stripe)
    height = 2.1 * bevel + 0.19 * tow * bevel - rim + 0.91 * bolt - 0.5 * slot
    return color, height, 0.56 - 0.27 * tow * bevel + 0.06 * noise(301, 1), 0.12 + 0.75 * bolt, None


def basalt():
    x, y = X - 0.5, Y - 0.5
    radius = np.hypot(x, y)
    angle = np.arctan2(y, x)
    grain, fault = noise(401, 0.7), noise(402, 5)
    ring = np.minimum(abs(radius - 0.39), abs(radius - 0.31))
    # Fold the ring into twelve sectors, each with a split arrow inscription.
    arc = edge(angle / TAU * 12) / 12 * TAU * radius
    arrow = np.abs(radius - 0.37 + 0.8 * arc)
    arrow = np.maximum(arrow, arc - 0.037)
    ray = np.maximum(arc, abs(radius - 0.28) - 0.027)
    star = abs(0.19 - np.abs(x) - np.abs(y)) * 0.71
    eye = abs(radius - 0.073)
    distance = np.minimum.reduce([ring, arrow, ray, star, eye]) * SIDE
    runes = smooth(1.65 - distance)
    groove = smooth((3.9 - distance) / 2.4)
    stone = mix((21, 24, 41), (79, 75, 91), 0.38 + 0.18 * fault + 0.09 * grain)
    color = mix(stone, (94, 219, 205), runes)
    height = 0.14 * grain + 0.25 * fault - 1.55 * groove + 0.36 * runes
    glow = paint((38, 246, 211), runes + 0.3 * gaussian_filter(runes, 2, mode="wrap"))
    return color, height, 0.81 - 0.53 * groove + 0.04 * grain, 0.26 * groove, glow


def curb():
    stone, dirt = noise(501, 0.45), noise(502, 6)
    lane = edge(2 * X) * 128
    raised = smooth((18 - lane) / 3)
    joint = smooth((edge(8 * Y) * 32 - 0.5) / 1.5)
    paint_mask = smooth((19 - lane) / 2) * joint + smooth(2.1 - abs(lane - 24))
    wear = smooth(1.32 + 0.39 * stone + 0.24 * dirt)
    red = (np.floor(Y * 8) % 2) * raised
    enamel = mix((231, 223, 193), (196, 48, 33), red)
    asphalt = paint((57, 62, 69), 1 + 0.22 * stone + 0.085 * dirt)
    color = mix(asphalt, enamel, paint_mask * wear)
    height = raised * (3.4 + 0.8 * joint) + 0.24 * stone * (1 - 0.7 * raised)
    return paint(color, 1 + 0.05 * stone), height, 0.89 + 0.04 * stone - 0.27 * paint_mask * wear, 0, None


def timber():
    row = 5 * Y + 0.15
    plank = np.floor(row)
    knot_x = edge(X + plank * 0.4)
    knot_y = row % 1 - 0.47
    knot = np.exp(-((knot_x * 11) ** 2 + (knot_y * 4) ** 2))
    fiber = noise(601, (0.4, 11))
    wave = 0.46 * np.sin(TAU * (2 * X + Y)) + 1.25 * knot + 0.24 * noise(602, 7)
    grain = np.sin(TAU * (row * 9 + wave)) + 0.4 * fiber
    end = edge(X + 0.2 * plank) * SIDE
    face = smooth((np.minimum(edge(row) * 51, end) - 0.4) / 2.2)
    nail = smooth(2.4 - np.hypot(end - 7, edge(row) * 51 - 8))
    tone = 0.53 + 0.19 * np.cos(TAU * plank / 5) + 0.13 * grain - 0.34 * knot
    wood = mix((87, 40, 25), (209, 142, 76), tone)
    color = mix(mix((54, 31, 21), wood, face), (80, 76, 70), nail)
    height = 1.43 * face + 0.105 * grain + 0.08 * fiber - 0.42 * nail
    return paint(color, 1 + 0.055 * fiber), height, 0.66 + 0.09 * grain - 0.28 * nail, 0.81 * nail, None


FAMILIES = {
    "weathered_ashlar_stone": ashlar,
    "forged_trim_bronze": bronze,
    "tactical_carbon_plate": carbon,
    "arcane_runed_basalt": basalt,
    "racing_asphalt_curb": curb,
    "frontier_timber_plank": timber,
}


def save_map(path, rgb):
    if not np.isfinite(rgb).all():
        raise ValueError(f"Non-finite texels in {path}")
    pixels = np.rint(rgb).clip(0, 255).astype(np.uint8)
    tile = np.pad(pixels, ((0, 1), (0, 1), (0, 0)), mode="wrap")
    # Start with a fresh image so source metadata and clock never enter the PNG.
    Image.fromarray(tile).convert("RGBA").save(path, compress_level=9)
    os.utime(path, (0, 0))


def generate(asset_root):
    materials = Path(asset_root) / "Materials"
    textures = Path(asset_root) / "Textures" / "PBR"
    materials.mkdir(parents=True, exist_ok=True)
    textures.mkdir(parents=True, exist_ok=True)
    for name, build in FAMILIES.items():
        albedo, height, roughness, metallic, emissive = build()
        slopes = [(np.roll(height, 1, axis) - np.roll(height, -1, axis)) * 0.5 for axis in (1, 0)]
        normal = np.stack((*slopes, np.ones_like(height)), axis=-1)
        normal /= np.linalg.norm(normal, axis=-1, keepdims=True)
        # A local horizon estimate darkens crevices, not raised edges.
        cavity = gaussian_filter(height, 3, mode="wrap") - height
        ao = np.clip(1 - 0.38 * np.maximum(cavity, 0), 0.2, 1)
        orm = np.stack(np.broadcast_arrays(ao, roughness, metallic), axis=-1).clip(0, 1)
        maps = {"albedo": albedo, "normal": 127.5 * (1 + normal), "orm": 255 * orm}
        if emissive is not None:
            maps["emissive"] = emissive
        material = {
            "name": name, "shader": "PBR", "albedoColor": "#FFFFFF",
            "emissiveColor": "#26F6D3" if emissive is not None else "#000000",
            # Scalar fallbacks for the basic renderer. ORM is linear data.
            **{key: round(float(orm[..., i].mean()), 4)
               for i, key in enumerate(("ao", "roughness", "metallic"))},
        }
        for key, rgb in maps.items():
            path = textures / f"{name}_{key}.png"
            save_map(path, rgb)
            material[key] = path.relative_to(asset_root).as_posix()
        target = materials / f"{name}.json"
        target.write_text(json.dumps(material, indent=4) + "\n", encoding="utf-8", newline="\n")
        os.utime(target, (0, 0))
        print(f"{name}: {', '.join(maps)}")
