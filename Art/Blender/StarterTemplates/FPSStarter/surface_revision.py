"""Original numeric albedo, normal and clear-sky maps. Inputs are geometric fields only, never a frame."""

import numpy as np
from PIL import Image
from author_io import dump


def emit(folder, name, rgb):
    filename = f"Assets/Textures/Breakwater/{name}.png"
    path = folder / filename
    path.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(np.clip(np.rint(rgb), 0, 255).astype(np.uint8)).save(path, compress_level=3)
    return filename


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def deck(folder, data):
    # 52 m deck; UV follows the reserved ground winding (v=0 at north).
    N = 2048
    u = ((np.arange(N, dtype=np.float32) + 0.5) / N - 0.5) * 52
    x, z = np.meshgrid(u, -u)
    a = np.abs(x)
    rng = np.random.default_rng(711)
    grain = rng.standard_normal((N, N), dtype=np.float32)
    blotch = (
        2 * np.sin(1.7 * x + 0.5 * np.cos(2 * z)) * np.cos(2 * z)
        + np.sin(8.3 * z + 0.77 * np.sin(3.9 * x))
        + 1.4 * np.sin(0.75 * x + 1.5 * z)
    )
    chip = grain + 0.3 * blotch
    course = ((z + 2) // 4).astype(int)
    slab = ((x + 1.5) // 3).astype(int)
    tint = 2.1 * ((course * 359 + slab * 1453) % 7 - 3) + blotch + grain * 3.3
    base = np.array([60, 75, 85], np.float32)
    rgb = base + tint.astype(np.float32)[:, :, None]

    def paint(mask, color, amount=1):
        rgb[mask] = rgb[mask] * (1 - amount) + np.float32(color) * amount

    # Drainage strips, service paths, panel gaps and road paint.
    paint((a > 7.4), [34, 49, 60], 0.42)
    paint((a > 18.61) & (a < 18.79) & (chip > -0.78), [170, 130, 58], 0.85)
    paint((a > 21.17) & (a < 21.58) & (z % 2 < 1) & (chip > -0.78), [186, 182, 155], 0.71)
    paint((a < 1.64), [94, 110, 113], 0.36)
    dx = np.abs(x % 3 - 1.5)
    dz = np.abs(z % 4 - 2)
    seam = np.minimum(dx, dz)
    height = 0.001 * grain + 0.017 * smooth((seam - 0.015) / 0.045)
    paint(seam < 0.021, [18, 25, 32], 0.72)
    paint((dx - 0.146) ** 2 + (dz - 0.146) ** 2 < 0.032**2, [20, 27, 31], 0.85)
    paint((a > 7.25) & (a < 7.52), [23, 31, 36], 0.96)
    paint((a > 7.27) & (a < 7.50) & (z % 0.17 < 0.053), [107, 111, 107], 0.74)
    paint((a > 1.6) & (a < 1.7) & (chip > -0.93), [209, 156, 66], 0.85)
    paint((a > 1.9) & (a < 1.96) & (z % 1.2 < 0.7) & (chip > -0.96), [195, 197, 180], 0.76)
    paint((a > 7.62) & (a < 7.73) & (chip > -0.97), [193, 146, 66], 0.89)
    paint((a > 8.04) & (a < 8.12) & (chip > -0.67), [147, 149, 129], 0.81)
    paint((a > 11.1) & (a < 12.2) & ((z + 0.52 * a) % 0.9 < 0.42) & (chip > -0.83), [184, 134, 59], 0.81)
    paint((abs(z - 1.22) < 0.083) & (a < 7.2) & (chip > -1.1), [170, 171, 149], 0.88)
    paint((abs(z + 0.92) < 0.12) & (a < 12) & (chip > -1.0), [186, 142, 65], 0.86)
    paint(
        (a < 0.46) & (z < 5) & (z > -0.8) & (abs((z + 0.62 * a) % 4 - 2.9) < 0.09) & (chip > -1.26),
        [168, 174, 161],
        0.75,
    )
    # Worn 07 stencil at the lane entrance. Keep the threshold clear of spawn and the central mark.
    ox = x + 0.53
    oz = z + 3.72
    outline = np.maximum(abs(ox) / 0.425, abs(oz) / 1.01)
    hole = np.maximum(abs(ox) / 0.205, abs(oz) / 0.731)
    mark = (hole > 1) & (outline < 1) & (abs(ox) * 0.72 + abs(oz) < 1.226)
    mark |= (x > 0.106) & (x < 0.957) & (oz > 0.712) & (oz < 1.01)
    mark |= (abs(x - 0.662 - 0.225 * oz) < 0.121) & (oz < 0.755) & (oz > -1.013)
    paint(mark & (chip > -1.36), [206, 196, 161], 0.84)
    for j in range(4):
        paint(
            (a > 1.13) & (a < 1.35) & (abs(oz - j * 0.39 + 0.63) < 0.088) & (chip > -0.74),
            [181, 142, 63],
            0.85,
        )
    for px, pz in [(-6, 7), (6, 7), (-6, 14), (6, 14), (-2.2, 3.5)]:
        r = ((x - px) ** 2 + (z - pz) ** 2) ** 0.5
        paint((abs(r - 0.94) < 0.042) & (chip > -1.0), [197, 153, 70], 0.8)
        paint((abs(r - 1.13) < 0.022) & (abs(x - px) < 0.52) & (chip > -0.94), [195, 180, 152], 0.69)
    # A square painted bay remains empty when the sole scoring object is destroyed.
    q = np.maximum(a, np.abs(z - 7))
    paint((np.abs(q - 1.136) < 0.053) & (chip > -0.763), [244, 157, 54], 0.82)
    paint(
        (np.abs(q - 1.338) < 0.026) & (chip > -0.875) & (np.minimum(a, np.abs(z - 7)) > 0.842),
        [216, 203, 172],
        0.81,
    )
    # Compact atlas of ground-contact lighting for fixed scenery. Do not bake the damageable target.
    shade = np.ones_like(x)

    def cast(x0, z0, w, d, h, angle, amount=0.42):
        rx = max(w, d) + h + 1.5
        sx = slice(max(0, int(N * (0.5 + (x0 - rx) / 52))), min(N, int(N * (0.5 + (x0 + rx) / 52))))
        sy = slice(max(0, int(N * (0.5 + (-z0 - rx) / 52))), min(N, int(N * (0.5 + (-z0 + rx) / 52))))
        X = x[sy, sx] - x0
        Z = z[sy, sx] - z0
        phi = np.deg2rad(angle)
        c = np.cos(phi)
        s = np.sin(phi)
        X, Z = X * c - Z * s, X * s + Z * c
        hx, hz = h * (0.4375 * c - 0.5625 * s), h * (0.4375 * s + 0.5625 * c)
        dist = np.maximum(np.abs(X) - w * 0.5, np.abs(Z) - d * 0.5)
        ao = 1 - 0.48 * smooth((0.36 - dist) / 0.55)
        sh = np.zeros_like(X)
        for t in np.linspace(0.05, 1, 12):
            d_edge = np.maximum(np.abs(X - hx * t) - w * 0.5, np.abs(Z - hz * t) - d * 0.5)
            sh = np.maximum(sh, smooth((0.045 + 0.084 * t - d_edge) / (0.09 + 0.17 * t)))
        shade[sy, sx] = np.minimum(shade[sy, sx], ao * (1 - amount * sh))

    for ent in data["entities"]:
        fields = {c["type"]: c["fields"] for c in ent["components"]}
        if "MeshRenderer" not in fields:
            continue
        f = fields["Transform"]
        px, y, pz = map(float, f["position"].split(","))
        angle = float(f["rotation"].split(",")[1])
        w, h, d = map(float, f["scale"].split(","))
        mesh = fields["MeshRenderer"]["meshPath"]
        if mesh.endswith("/cover_barrier.obj"):
            cast(px, pz, 0.92 * w, 0.42 * d, 0.68 * h, angle)
        if mesh.endswith("/lane_marker.obj") and ent["name"] != "Damageable Target":
            cast(px, pz, 0.54 * w, 0.44 * d, 0.12 * h, angle)
            cast(px, pz, 0.26 * w, 0.11 * d, 0.75 * h, angle, 0.28)
        if mesh.endswith("/weapon_rack.obj"):
            cast(px, pz, 1.6 * w, 0.48 * d, 1.2 * h, angle)
        if mesh.endswith("/radar_terminal.obj"):
            cast(px, pz, w, 0.77 * d, 1.9 * h, angle)
    cast(-8.98, 19.8, 7.2, 5.6, 3.4, 180)
    cast(0, 16, 9, 3.62, 0.22, 180)
    for side in (-1, 1):
        cast(side * 25.25, 0, 0.81, 51.84, 2.7, 0, 0.38)
    cast(0, -25.48, 48, 0.57, 4.6, 0)
    rgb *= shade[:, :, None]
    dy, dx = np.gradient(height, 52 / N)
    n = np.stack([-dx, -dy, np.ones_like(dx)], axis=2)
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    normal = emit(folder, "drydock_n", 127.5 * (n + 1))
    albedo = emit(folder, "drydock", rgb)
    dump(
        folder / "Assets/Materials/drydock.json",
        dict(name="Dry dock", shader="PBR", albedo=albedo, normal=normal, tiling=[1, 1], roughness=0.81),
    )


def sky(folder):
    # A panorama generated from elevation and azimuth. Warm sun on the left of the crane.
    y = (np.arange(768, dtype=np.float32)[:, None] + 0.5) / 768
    a = ((np.arange(4096, dtype=np.float32)[None, :] + 0.5) / 4096 - 0.5) * np.float32(np.pi * 2)
    h = (210 - y * 230) / 190
    t = smooth((h - 0.13) / 0.53) ** 0.69
    start = np.array([192, 157, 120], np.float32)
    end = np.array([28, 91, 149], np.float32)
    color = start + (end - start) * t[:, :, None]
    dist = np.hypot(a + 0.165, (h - 0.339) * 0.93)
    color = color + np.exp(-dist[:, :, None] * 7.1) * np.array([126, 77, 39], np.float32)
    color += smooth((0.038 - dist[:, :, None]) / 0.002) * np.array([158, 149, 133], np.float32)
    for x0, h0, wx, hy in [
        (-0.54, 0.33, 0.32, 0.035),
        (-0.69, 0.47, 0.22, 0.013),
        (0.32, 0.218, 0.38, 0.033),
        (0.6, 0.42, 0.38, 0.047),
        (-0.21, 0.21, 0.27, 0.012),
        (2.71, 0.35, 0.38, 0.031),
        (-2.68, 0.16, 0.31, 0.037),
        (-2.9, 0.46, 0.18, 0.012),
    ]:
        d = (
            ((a - x0) / wx) ** 2
            + ((h - h0 + np.sin(a * 47) * 0.0015) / hy) ** 2
            + 0.23 * np.sin(a * 33 + h * 36)
            + 0.13 * np.cos(a * 96 + h * 51)
        )
        color += smooth((1 - d) / 0.26)[:, :, None] * np.array([23, 17, 12], np.float32)
    name = emit(folder, "strait", color)
    dump(
        folder / "Assets/Materials/strait.json",
        dict(name="Strait", shader="PBR", albedo=name, tiling=[1, 1], roughness=1.0),
    )


def scoring(folder):
    # Atlas for a true rectangular solid. All scoring art is on the actual hit boundary.
    N = 640
    X = ((np.arange(960, dtype="f") + 0.5) / 960 - 0.002) / 0.662 * 2 - 1
    Y = 2.6 * (1 - ((np.arange(N, dtype="f") + 0.5) / N - 0.001) / 0.998)
    x, y = np.meshgrid(X, Y)
    a = np.abs(x)

    def tone(hexvalue):
        return np.float32([int(hexvalue[i : i + 2], 16) for i in (0, 2, 4)])

    rgb = np.zeros((*x.shape, 3), dtype="f") + tone("203545")
    h = np.zeros_like(x)

    def enamel(mask, color, t):
        rgb[mask] = tone(color)
        h[mask] = t

    def zone(px, py, rx, ry, cut=0.0):
        return (
            (np.abs(x - px) < rx) & (np.abs(y - py) < ry) & (np.abs(x - px) + np.abs(y - py) < rx + ry - cut)
        )

    def both(px, py, rx, ry, cut=0.0):
        return zone(px, py, rx, ry, cut) | zone(-px, py, rx, ry, cut)

    enamel(a > 0.871, "111c28", 0.005)
    enamel((a > 0.91) & (a < 0.986) & (y > 0.098) & (y < 2.53), "52647a", 0.012)
    enamel(zone(0, 1.702, 0.886, 0.879, 0.147), "0b1723", 0.017)
    enamel(zone(0, 1.702, 0.842, 0.828, 0.117), "a98765", 0.029)
    enamel(zone(0, 1.702, 0.794, 0.778, 0.099), "e6d5ad", 0.046)
    r = np.hypot(x, y - 1.7)
    for radius, color, t in [
        (0.739, "7d2130", 0.052),
        (0.693, "ce2034", 0.061),
        (0.476, "eeeedd", 0.063),
        (0.278, "d3202e", 0.067),
        (0.095, "981323", 0.071),
    ]:
        enamel(r < radius, color, t)
    for py in (1.047, 2.341):
        for rad, col, t in [(0.041, "152738", 0.05), (0.026, "8b979b", 0.056), (0.012, "415469", 0.06)]:
            enamel((a - 0.661) ** 2 + (y - py) ** 2 < rad**2, col, t)
    enamel(zone(0, 0.436, 0.85, 0.327, 0.051), "384d5c", 0.016)
    enamel(zone(0, 0.491, 0.607, 0.181, 0.027), "101f2e", 0.005)
    for i in range(4):
        enamel(zone(0, 0.378 + i * 0.075, 0.556, 0.022, 0.014), "536777", 0.019)
    enamel(both(0.726, 0.477, 0.059, 0.141, 0.023), "ce2533", 0.024)
    enamel(zone(0, 0.202, 0.81, 0.032), "c72e33", 0.023)
    for j in (0, 1):
        v = 0.255 + j * 2.045
        enamel(both(0.92, v, 0.067, 0.159, 0.028), "0a1824", 0.017)
        enamel(both(0.92, v, 0.035, 0.119, 0.016), "ff4530", 0.024)
    enamel(zone(0, 2.544, 0.365, 0.037, 0.017), "ff4434", 0.063)
    enamel((y < 0.115) & (a < 1.003), "0a1421", 0.014)
    enamel((y < 0.124) & (a > 0.64) & (a < 0.94), "3c5060", 0.023)
    # Durable top and sole in the right-hand atlas strip.
    enamel(x > 1.009, "344155", 0.02)
    enamel(zone(1.511, 0.518, 0.431, 0.438, 0.047), "101b27", 0.008)
    enamel(zone(1.511, 0.518, 0.377, 0.365, 0.027), "374e62", 0.019)
    for j in range(6):
        enamel(zone(1.511, 0.308 + 0.084 * j, 0.287, 0.019, 0.009), "0c202a", 0.006)
    rng = np.random.default_rng(293)
    rgb += rng.standard_normal(h.shape, dtype="f")[:, :, None] * 2.29
    dy, dx = np.gradient(h, 2.6 / N, 2 / (0.662 * 960))
    n = np.stack([-dx, -dy, np.ones_like(dx)], axis=2)
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    normal = emit(folder, "signal_n", 127.5 * (n + 1))
    albedo = emit(folder, "signal", rgb)
    dump(
        folder / "Assets/Materials/scoring_case.json",
        dict(name="Scoring case", shader="PBR", albedo=albedo, normal=normal, tiling=[1, 1], roughness=0.7),
    )
