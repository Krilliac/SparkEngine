"""Check the built Tempest headless trajectory. Run python CheckDynamics.py path/to/Tempest.exe."""

import argparse
import csv
import math
import subprocess
import tempfile
from collections import namedtuple
from pathlib import Path

HEADER = ("t,heave_m,pitch_rad,roll_rad,wash_depth_m,cargo_x_m,cargo_y_m,cargo_z_m,cargo_angle_z_rad,"
          "impact_time_s,impact_x_m,impact_z_m,impact_speed_mps,break_time_s,damage_01,bow_wash_01,stern_wash_01,cargo_pitch_rad,impact_surface_m")
Frame = namedtuple("Frame", "t heave pitch roll wash x y z angle impact hit_x hit_z speed release damage bow stern cargo_pitch surface")
FPS = 60


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def attached(f):
    # Apply the shader's world-to-hull rotations to recover the support point.
    y = (f.y - f.heave) * math.cos(f.pitch) - f.z * math.sin(f.pitch)
    z = (f.y - f.heave) * math.sin(f.pitch) + f.z * math.cos(f.pitch)
    x = f.x * math.cos(f.roll) - y * math.sin(f.roll)
    y = f.x * math.sin(f.roll) + y * math.cos(f.roll)
    return abs(f.cargo_pitch - f.pitch) < 1e-5 and math.dist((x, y, z, f.angle + f.roll), (11.25, 16.1, 10, 0)) < 0.001


def trace(exe, directory, name, *controls):
    path = directory / (name + ".csv")
    args = ["--controls", *map(str, controls)] if controls else []
    subprocess.run([str(exe), "--trace", str(path), *args], cwd=directory, check=True, timeout=30)
    rows = []
    with path.open(encoding="utf-8", newline="") as stream:
        reader = csv.reader(stream)
        require(next(reader, None) == HEADER.split(","), f"{name}: bad trace header")
        for i, row in enumerate(reader):
            where = f"{name} frame {i}"
            require(len(row) == len(Frame._fields), f"{where}: malformed row")
            f = Frame(*map(float, row))
            require(all(map(math.isfinite, f)), f"{where}: nonfinite values")
            require(abs(f.t - i / FPS) < 0.000005, f"{where}: wrong time {f.t}")
            require(abs(f.heave) < 30 and max(abs(f.pitch), abs(f.roll)) < 1, f"{where}: hull unstable")
            require(max(abs(f.x), abs(f.y), abs(f.z)) < 500 and abs(f.angle) < 100, f"{where}: cargo unstable")
            require(all(0 <= value <= 1 for value in (f.wash, f.damage, f.bow, f.stern)),
                    f"{where}: wash or damage out of range")
            if rows:
                prev = rows[-1]
                require(f.damage >= prev.damage, f"{where}: lashing healed")
                require(math.dist(f[5:8], prev[5:8]) * FPS < 60, f"{where}: cargo teleported")
                require(abs(f.angle - prev.angle) * FPS < 15, f"{where}: spin unstable")
                if prev.release >= 0:
                    require(f.release == prev.release, f"{where}: release time changed")
                if prev.impact >= 0:
                    require(f[9:13] == prev[9:13], f"{where}: impact record changed")
            if f.release == -1:
                require(f.damage < 1 and attached(f), f"{where}: cargo detached before release")
            else:
                require(0 <= f.release <= f.t and f.damage == 1, f"{where}: invalid break")
            if f.impact == -1:
                require(f[10:13] == (0, 0, 0), f"{where}: premature splash")
            else:
                require(0 <= f.release < f.impact <= f.t and f.speed > 0, f"{where}: invalid impact")
            rows.append(f)
    require(len(rows) == 50 * FPS, f"{name}: expected 3000 frames, got {len(rows)}")
    return rows


def swell(x, z, t):
    # Ocean.hlsli in the release shot. The remote breaker packet is negligible
    # here (more than 300 m away before 32 s).
    waves = ((0.009, 0.049, 0.993, 2.1, 2.45), (-0.043, 0.072, 1.339, 4.7, 1.75),
             (0.109, 0.095, 1.761, 0.5, 1.1), (-0.089, 0.260, 3.202, 2.8, 0.6))
    height = 0
    for kx, kz, omega, phase, amplitude in waves:
        s = math.sin(x * kx + z * kz + omega * t + phase)
        height += amplitude * (s + 0.22 * (s * s - 0.5))
    return height


def check_drop(rows):
    last = rows[-1]
    require(26 <= last.release < last.impact <= 32 and last.impact - last.release > 1,
            f"missed release shot: break {last.release}, entry {last.impact}")
    require(any(0 < f.damage < 1 for f in rows), "no progressive lashing overload")
    released = next(f for f in rows if f.release >= 0)
    i = next(i for i, f in enumerate(rows) if f.impact >= 0)
    before, hit = rows[i - 1], rows[i]
    require(released.t - released.release < 1 / FPS and before.t < hit.impact, "late event publication")
    require(hit.x > 14 and released.y - hit.y > 8 and abs(hit.angle - released.angle) > 0.5,
            "missing outward rotating fall")
    descent = (before.y - hit.y) * FPS
    require(6 < hit.speed < 30 and abs(descent - hit.speed) < 6, "entry speed disagrees with descent")

    # Contact can fall halfway between samples. Reconstruct the touching corner
    # and allow one 120 Hz integration step of penetration.
    blend = (hit.impact - before.t) / (hit.t - before.t)
    x, y, z, angle = (a + blend * (b - a) for a, b in zip(before[5:9], hit[5:9]))
    surface = hit.surface
    require(abs(surface - swell(hit.hit_x, hit.hit_z, hit.impact)) <= 3.001,
            "contact surface outside solver envelope")
    require(all(f.surface == 0 for f in rows[:i]) and all(f.surface == surface for f in rows[i:]),
            "contact height must latch on first entry")
    c, s = math.cos(angle), math.sin(angle)
    cp, sp = math.cos(hit.cargo_pitch), math.sin(hit.cargo_pitch)
    corners = [(x + c*u - s*v, y + cp*(s*u+c*v) + sp*w, z + cp*w - sp*(s*u+c*v))
               for u in (-1.25, 1.25) for v in (-1.3, 1.3) for w in (-6.05, 0, 6.05)]
    require(any(abs(cx-hit.hit_x)<.01 and abs(cz-hit.hit_z)<.01 and -.01 <= surface-cy < .35
                for cx, cy, cz in corners), "impact probe does not touch the displaced water")
    require(any(f.y > p.y for p, f in zip(rows[i:], rows[i + 1:]) if f.t < hit.impact + 3),
            "cargo never rises after entry")
    return hit


def check_storm(rows):
    require(max(abs(f.heave) for f in rows) > 0.5 and max(abs(f.pitch) for f in rows) > 0.01
            and max(abs(f.roll) for f in rows) > 0.01, "missing hull response")
    bow = next((f.t for f in rows if f.t > 37 and f.bow > 0.3), None)
    stern = next((f.t for f in rows if f.t > 37 and f.stern > 0.3), None)
    require(bow is not None and stern is not None and 38 < bow < stern < 44,
            f"breaker did not advance bow to stern: {bow}, {stern}")
    require(max(f.wash for f in rows) > 0.5 and rows[-1].wash < 0.05, "deck did not flood and drain")
    return bow, stern


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    exe = parser.parse_args().exe.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="Tempest trace ") as tmp:
        directory = Path(tmp)
        calm = trace(exe, directory, "calm", 0, 0, 1)
        require(all(f[1:5] == (0, 0, 0, 0) and f[9:17] == (-1, 0, 0, 0, -1, 0, 0, 0) for f in calm),
                "still water moved or damaged the vessel")
        for buoyancy in (0.8, 1.2):
            flat = trace(exe, directory, f"lift-{buoyancy}", 0, 0, buoyancy)
            # Equilibrium displacement equals weight for a 7 m nominal draft.
            target = 7 * (1 - 1 / buoyancy)
            require(all(abs(f.heave - target) < 0.005 and f.release == -1 for f in flat[-300:]),
                    f"buoyancy {buoyancy}: expected {target:.3f} m, got {flat[-1].heave:.3f} m")
        storm = trace(exe, directory, "default")
        require(storm == trace(exe, directory, "repeat", 1, 1, 1), "default trajectory did not repeat")
        hit = check_drop(storm)
        bow, stern = check_storm(storm)
        no_wind = trace(exe, directory, "no-wind", 1, 0, 1)
        require(no_wind[34 * FPS].release == -1, "cargo broke loose in the release shot without wind")
        require(max(abs(a.roll - b.roll) for a, b in zip(storm, no_wind)) > 0.005, "wind had no heeling effect")
        for buoyancy in (0.8, 1.2):
            trace(exe, directory, f"extreme-{buoyancy}", 1.25, 1.25, buoyancy)
        print(f"Tempest traces passed. Break {hit.release:.3f}s, impact {hit.impact:.3f}s at "
              f"({hit.hit_x:.2f}, {hit.hit_z:.2f}) m, {hit.speed:.2f} m/s. "
              f"Bow wash {bow:.3f}s, stern wash {stern:.3f}s.")


if __name__ == "__main__":
    main()
