"""Synthesize the market paving and sky as reusable scene inputs. No screenshots are inputs."""

import numpy as np
from PIL import Image
from author_io import dump


def emit(folder, key, colors):
    name = "Assets/Textures/Lumenreach/" + key + ".png"
    leaf = folder / name
    leaf.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(np.rint(colors).clip(0, 255).astype("uint8")).save(leaf, compress_level=4)
    return name


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def floor(out):
    N = 2048
    u = (np.arange(N, dtype="f") + 0.5) / N * 52 - 26
    x, z = np.meshgrid(u, -u)

    def dist(x, z):
        return np.hypot(x, z)

    rng = np.random.default_rng(1907)
    r = dist(x, z - 7)
    a = np.arctan2(x, z - 7)
    A = np.abs(x)
    # The central ring has a five-metre radius, matching the horizontal capture threshold.
    dr = np.abs(r % 0.565 - 0.2825)
    row = np.floor((r + 0.2825) / 0.565)
    rep = np.maximum(6, ((row * 4.38 + 0.5) // 4) * 4)
    phase = (a / np.float32(2 * np.pi) + 0.5) * rep + (row % 2) * 0.5
    da = np.minimum(phase % 1, 1 - phase % 1) * 2 * np.pi * r / rep
    d = np.minimum(dr, da)
    outer = r > 8.189
    # Cut stone approach with chamfered corners and half-block offsets.
    fieldZ = (z + 2.34) / 0.815
    fieldX = x / 1.26 + (np.floor(fieldZ) % 2) * 0.5
    ex = np.minimum(fieldX % 1, 1 - fieldX % 1) * 1.26
    ez = np.minimum(fieldZ % 1, 1 - fieldZ % 1) * 0.815
    d[outer] = np.minimum(np.minimum(ex, ez), ex + ez - 0.064)[outer]
    rough = (
        1.71 * np.sin(3 * x + np.sin(2.11 * z))
        + 1.47 * np.cos(3.71 * z + 0.43 * np.sin(3 * x))
        + 0.59 * np.cos(7.64 * x + 6.18 * z)
    )
    fine = rng.standard_normal(r.shape, dtype="f")
    d += 0.003 * rough + 0.0021 * fine
    bevel = smooth((d - 0.012) / 0.046)
    stoneid = (np.floor(phase) * 47 + row * 257) % 11
    stoneid[outer] = ((np.floor(fieldX) * 41 + np.floor(fieldZ) * 71) % 11)[outer]
    stone = (stoneid - 5) * 1.67 + rough + 1.36 * fine
    rgb = np.float32([67, 65, 84]) + stone[:, :, None]

    def paint(mask, color, strength=1):
        rgb[mask] = rgb[mask] * (1 - strength) + np.float32(color) * strength

    def light(x0, z0, r, color):
        rr = (x - x0) ** 2 + (z - z0) ** 2
        rgb[:] += np.exp(-rr / (r * r))[:, :, None] * np.float32(color)

    paint((r > 4.731) & (r < 5.356), [39, 35, 56], 0.76)
    paint((r > 7.38) & (r < 8.172), [53, 48, 69], 0.58)
    paint((A < 2.83) & (z < -0.14), [91, 82, 91], 0.44)
    paint((A > 8.091) & (A < 9.4), [98, 68, 68], 0.36)
    # Broad blue-violet and amber pools oppose each other.
    light(-5, 4.5, 3.57, [-12, 9, 33])
    light(5, 4.5, 3.57, [32, 1, -4])
    light(0, 7, 4.16, [-18, 24, 36])
    for s in (-1, 1):
        for px, pz in [
            (9.25, 4.216),
            (10.531, 10.779),
            (8.785, -3.5),
            (10.91, -9.21),
            (11.34, -17),
            (10.187, 9.43),
        ]:
            light(px * s, pz, 2.86, [45, 21, -4])
        light(8 * s, 13, 2.67, [22, 14, 8])
    rgb *= 0.56 + 0.44 * bevel[:, :, None]
    # Inlaid metal edging, rays and engraved marks are separate from the masonry.
    gild = np.float32([166, 117, 63])
    worn = fine + 0.48 * rough > -0.96
    for radius, t in [(3.112, 0.046), (4.749, 0.049), (5.304, 0.06), (7.421, 0.063), (8.171, 0.066)]:
        paint((np.abs(r - radius) < t) & worn, gild, 0.83)
    paint((np.abs(r - 5.005) < 0.048) & (np.cos(a * 12) > -0.74), [92, 164, 171], 0.7)
    angle = (a / (np.pi / 8) + 0.5) % 1 - 0.5
    thin = np.abs(angle)
    runes = np.abs(r - 5.016) * 4.98 + thin * 7.887
    paint((runes < 1.14) & (runes > 0.686), [211, 158, 83], 0.95)
    paint(runes < 0.459, [146, 222, 203], 0.99)
    paint((np.abs(r - 7.809) + thin * 0.82 < 0.319) & (np.abs(r - 7.809) + thin * 0.82 > 0.243), gild, 0.67)
    for j in (-1, 1):
        paint((np.abs(x - 2.661 * j) < 0.08) & (z < -0.664) & worn, gild, 0.71)
        paint((np.abs(x - 2.945 * j) < 0.04) & (z < -0.591) & worn, [142, 112, 94], 0.82)

    # Heraldic four-point approach inlay.
    def emblem(cx, cz, R):
        a0 = np.abs(x - cx) / R
        b = np.abs(z - cz) / R
        d0 = a0**0.55 + b**0.55
        u = dist(a0, b)
        paint((u < 1.134), [39, 35, 57], 0.69)
        paint((u < 1.171) & (u > 1.102), gild, 0.81)
        paint((u < 0.872) & (u > 0.821), [137, 107, 77], 0.84)
        paint((d0 < 1.063) & worn, [207, 162, 93], 0.87)
        paint((d0 < 0.875), [47, 58, 85], 0.76)
        paint((a0 + b < 0.254), [119, 177, 187], 0.93)

    emblem(0, -2.773, 1.128)
    # Static contact shading, leaving both live characters free to move.
    shade = np.ones_like(x)

    def occlude(X, Z, rx, rz, opacity=0.53):
        sx = slice(max(0, int(N * (0.5 + (X - 2 * rx) / 52))), min(N, int(N * (0.5 + (X + 2 * rx) / 52))))
        sy = slice(max(0, int(N * (0.5 + (-Z - 2 * rz) / 52))), min(N, int(N * (0.5 + (-Z + 2 * rz) / 52))))
        rr = ((x[sy, sx] - X) / rx) ** 2 + ((z[sy, sx] - Z) / rz) ** 2
        shade[sy, sx] *= 1 - opacity * np.exp(-rr * 1.37)

    occlude(0, 7, 2.98, 2.96, 0.72)
    occlude(0, 13, 5.883, 2.758)
    for s in (-1, 1):
        for x0, z0, rad in [
            (5, 4.5, 1.54),
            (8, 13, 2.08),
            (8, 16, 1.53),
            (9.25, 4.216, 0.729),
            (10.531, 10.779, 0.737),
            (8.785, -3.5, 0.746),
            (10.91, -9.21, 0.723),
            (11.34, -17, 0.73),
            (3.5, 11, 0.93),
            (8, 7.5, 0.916),
            (14.2, 10.63, 3.94),
            (14.15, 1.761, 2.987),
            (6.78, 18.65, 2.962),
            (16.911, -7.73, 2.419),
        ]:
            occlude(s * x0, z0, rad, rad, 0.644)
        occlude(s * 11.174, 7.766, 2.544, 1.37, 0.694)
        occlude(s * 10.507, 1.754, 1.857, 0.843)
        occlude(s * 17, 15, 8, 15, 0.47)
    rgb *= shade[:, :, None]
    h = 0.012 * bevel + 0.0011 * rough + 0.0004 * fine
    dy, dx = np.gradient(h, 52 / N)
    norm = np.stack([-dx, -dy, np.ones_like(dx)], axis=2)
    norm /= np.linalg.norm(norm, axis=2, keepdims=True)
    normal = emit(out, "royal_court_n", np.rint((norm + 1) * 31.875) * 4)
    texture = emit(out, "royal_court", rgb)
    dump(
        out / "Assets/Materials/royal_court.json",
        dict(name="Royal Court", shader="PBR", albedo=texture, normal=normal, tiling=[1, 1], roughness=0.84),
    )


def sky(out):
    W, H = 4096, 768
    rng = np.random.default_rng(11)
    y = (np.arange(H, dtype="f")[:, None] + 0.5) / H
    a = ((np.arange(W, dtype="f")[None, :] + 0.5) / W - 0.5) * np.float32(np.pi * 2)
    h = (235 - y * 265) / 185
    t = smooth((h - 0.07) / 0.56) ** 0.617
    low = np.float32([181, 112, 117])
    hi = np.float32([21, 29, 80])
    rgb = low + (hi - low) * t[:, :, None]
    w = 0.348 + 0.078 * np.sin(5 * a - 0.73) + 0.049 * np.cos(9 * a)
    drapes = 0.83 + 0.084 * np.cos(a * 155) + 0.061 * np.sin(a * 33)
    glow = smooth((h - w + 0.045) / 0.065) * np.exp(-np.abs(h - w) * 10) * drapes
    rgb = rgb + glow[:, :, None] * np.float32([-11, 74, 78])
    orb = np.hypot(a + 0.112, (h - 0.328) * 0.891)
    rgb += np.exp(-orb[:, :, None] * 12) * np.float32([97, 81, 47])
    disk = smooth((0.043 - orb) / 0.002)
    cut = np.hypot(a + 0.126, (h - 0.351) * 0.891)
    rgb += disk[:, :, None] * smooth((cut[:, :, None] - 0.039) / 0.003) * np.float32([148, 137, 111])
    for _ in range(810):
        X = int(rng.integers(1, W - 2))
        Y = int(rng.integers(1, int(H * 0.716)))
        spark = rng.uniform(32, 121)
        rgb[Y, X] += spark
        if spark > 99:
            rgb[Y - 1 : Y + 2, X] += spark * 0.321
            rgb[Y, X - 1 : X + 2] += spark * 0.321
    # Fill the recessed gateway with a spiralling night sky, distinct from the horizon.
    p = ((np.arange(640, dtype="f") + 0.5) - 320) / 314.0
    X, Y = np.meshgrid(p, -p)
    R = np.hypot(X, Y)
    ang = np.arctan2(Y, X)
    spiral = ang + R * 2.95 + 0.141 * np.sin(ang * 3 + R * 4.4)
    portal = np.float32([11, 18, 49]) + np.exp(-5 * R)[:, :, None] * np.float32([15, 38, 61])
    w1 = 0.52 + 0.211 * np.sin(spiral * 3) + 0.159 * np.sin(spiral * 5.0) + 0.072 * np.sin(spiral * 9)
    portal += R[:, :, None] ** 1.6 * w1[:, :, None] * np.float32([19, 88, 103])
    portal += np.exp(-np.abs(0.934 - R) * 10)[:, :, None] * np.float32([1, 74, 68])
    for i in range(13):
        filament = np.abs(
            R
            - 0.377
            - 0.035 * i
            - 0.054 * np.sin(3 * ang + 0.206 * i + 6 * R)
            - 0.136 * np.cos(ang * 2 + 0.36 * i)
        )
        portal += np.exp(-filament[:, :, None] * 61) * np.float32([1, 6, 9])
    radial = np.cos(ang * 36)
    portal += (
        np.exp(-np.abs(R - 0.865) * 315)[:, :, None]
        * (0.73 + 0.64 * radial[:, :, None])
        * np.float32([81, 107, 71])
    )
    for j in range(327):
        x = int(rng.integers(7, 632))
        y = int(rng.integers(7, 632))
        if R[y, x] > 0.88:
            continue
        b = rng.uniform(52, 153)
        portal[y - 1 : y + 2, x - 1 : x + 2] += b * 0.651
        if b > 114:
            portal[y - 3 : y + 4, x] += b * 0.56
            portal[y, x - 3 : x + 4] += b * 0.56
    # Do not use texture wrap as a border color for the panorama.
    atlas = np.zeros((1408, W, 3), dtype="f")
    atlas[:768] = rgb
    atlas[768:] = rgb[-1]
    atlas[-3:] = rgb[0]
    atlas[768:1408, 1728:2368] = portal
    swatches = {
        "aqua": [258, 951, [22, 194, 202]],
        "berry": [610, 951, [153, 30, 64]],
        "foil": [962, 951, [255, 216, 150]],
        "gold": [1314, 951, [239, 173, 73]],
        "lantern": [258, 1201, [255, 208, 119]],
        "lapis": [610, 1201, [24, 42, 123]],
        "pine": [962, 1201, [58, 34, 54]],
        "warmstone": [1314, 1201, [140, 112, 118]],
    }
    for u, v, color in swatches.values():
        atlas[v - 110 : v + 110, u - 150 : u + 150] = color
    day = emit(out, "aurora", atlas)
    dump(
        out / "Assets/Materials/aurora.json",
        dict(name="Aurora", shader="PBR", albedo=day, tiling=[1, 1], roughness=1.0),
    )
