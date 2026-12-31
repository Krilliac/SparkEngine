"""Original Cinderfall effects. python Soundscape.py out.wav [--contacts floor.csv] [--stems folder]"""

import argparse
import math
from pathlib import Path
import re
import wave

import numpy as np


RATE = 48_000
DURATION = 24
IMPACT = 16.0
FRONT_SPEED = 24.0


def smooth(x):
    u = np.clip(x, 0, 1)
    return u * u * (3 - 2 * u)


def spatial(t, x, y, z):
    """Project world sources onto cameraAt's moving ear axis, omitting camera shake."""
    approach = smooth(t / 8.8)
    escape = smooth((t - 10) / 7.8)
    drift = smooth((t - 17) / 7)
    radius = 16.7 - 10.55 * approach + 7.25 * escape + 2.1 * drift
    angle = -0.26 + 0.92 * smooth(t / 9.3) - 0.82 * smooth((t - 9.3) / 9.3) - 0.24 * drift
    across = x * np.cos(angle) + z * np.sin(angle)
    ahead = radius - x * np.sin(angle) + z * np.cos(angle)
    height = y - (1.84 + 3.96 * approach - 2.42 * escape + 2.6 * drift)
    distance = np.sqrt(across**2 + ahead**2 + height**2)
    pan = np.clip(1.55 * across / np.maximum(distance, 0.5), -0.96, 0.96)
    return pan, 18 / (12 + distance)


class Track:
    """Separate seeds keep the blast, room and other layers stable when contacts change."""

    def __init__(self, seed):
        self.rng = np.random.default_rng(seed)
        self.data = np.zeros((2, DURATION * RATE))

    def band(self, size, low, high):
        """Diffuse noise with smooth spectral skirts and unit RMS."""
        length = ((size + 1023) // 1024) * 1024
        f = np.fft.rfftfreq(length, 1 / RATE)
        spectrum = np.fft.rfft(self.rng.standard_normal(length))
        spectrum *= (f * f / (low * low + f * f)) / (1 + (f / high) ** 4)
        signal = np.fft.irfft(spectrum, length)[:size]
        return signal / max(signal.std(), 1e-9)

    def place(self, start, signal, pan):
        """Equal-power pan with a sub-millisecond delay at the far ear."""
        for channel, side in enumerate((-1, 1)):
            offset = round(RATE * (start + 0.00054 * max(0, -pan * side)))
            size = min(len(signal), self.data.shape[1] - offset)
            if size > 0:
                self.data[channel, offset:offset + size] += signal[:size] * np.sqrt(0.5 + 0.5 * side * pan)

    def burst(self, start, duration, low, high, gain, pan, attack=0.005):
        age = np.arange(round(duration * RATE)) / RATE
        shape = (1 - np.exp(-age / attack)) * np.exp(-6 * age / duration)
        self.place(start, gain * shape * self.band(len(age), low, high), pan)


def vents(track):
    # Read each vent's location, scale and phase from the actual scene, including
    # local art-direction edits. A changed declaration must not silently mute it.
    source = Path(__file__).with_name("Vents.hlsli").read_text(encoding="utf-8")
    match = re.search(r"float4\s+vents\s*\[\s*(\d+)\s*\]\s*=\s*\{([^}]+)\}", source)
    if not match:
        raise ValueError("Missing Vents.hlsli vent table")
    rows = re.findall(r"float4\s*\(([^)]+)\)", match[2])
    if not rows or len(rows) != int(match[1]):
        raise ValueError("Incomplete Vents.hlsli vent table")

    time = np.arange(DURATION * RATE) / RATE
    # Update pressure and stereo direction at 120 Hz, interpolate between ticks.
    t = np.arange(DURATION * 120 + 1) / 120
    for row in rows:
        x, z, scale, phase = (float(v.strip().rstrip("fF")) for v in row.split(","))
        pan, gain = spatial(t, x, scale, z)
        wave = np.maximum(0, t - IMPACT - math.sqrt(x*x + z*z + 25) / FRONT_SPEED)
        surge = smooth(wave / 0.18) * np.exp(-0.62 * wave)
        jet = 0.55 + 0.45 * np.sin((t + phase) * 2.4)
        eddies = np.interp(t, t[::7], track.rng.uniform(0.73, 1.27, len(t[::7])))
        pressure = gain * scale * (0.32 + 0.73 * jet + 2.1 * surge) * eddies
        # Pressurized hiss over a slower, rough throat. The delayed high spray
        # swells as the expanding plume reaches above the mouth of the vent.
        throat = 0.034 * track.band(len(time), 370 / scale, 1550 / scale)
        spray = 0.032 * track.band(len(time), 3100 / scale, 10400 / scale)
        for channel, side in enumerate((-1, 1)):
            weight = np.sqrt(0.5 + 0.5 * side * pan)
            track.data[channel] += throat * np.interp(time, t, pressure * weight)
            track.data[channel] += spray * np.interp(time, t + 0.044, pressure * weight * (0.7 + 0.6 * jet))
    return f"vents={len(rows)}"


def bays():
    for z in (-3.5, 3.5, -10.5, 10.5, -17.5, 17.5):
        # Fracture.cpp and bayPose release on the first 120 Hz tick after arrival.
        release = IMPACT + math.ceil(math.hypot(6.8, z) * 120 / FRONT_SPEED) / 120
        for x in (-6.8, 6.8):
            yield release, x, z


def pillars(track):
    rng = track.rng
    for release, x, z in bays():
        pan, gain = spatial(release, x, 6, z)
        # The foot splits, the shaft groans, then the facing stones unzip
        # up the sixteen courses and peel away from the central drum.
        track.burst(release, 0.15, 540, 4700, 0.32 * gain, pan, 0.00055)
        track.burst(release + 0.007, 1.17, 64, 286, 0.32 * gain, pan, 0.012)
        track.burst(release + 0.048, 0.89, 230, 1370, 0.16 * gain, pan, 0.048)
        for course in range(16):
            lag = 0.012 * course + rng.uniform(0.001, 0.028)
            offset = 1 + 2.4 * lag
            direction, level = spatial(release + lag, x * offset, 2 + 0.68 * course, z * offset)
            crack = level * rng.uniform(0.05, 0.16)
            track.burst(release + lag, rng.uniform(0.032, 0.17), 880, rng.uniform(3300, 7400),
                        crack, direction, 0.00042)
            track.burst(release + lag + 0.006, 0.22, 210, rng.uniform(490, 1480), crack, direction, 0.002)
    return "releases=" + ",".join(f"{t:.4f}" for t in sorted({t for t, _, _ in bays()}))


def floor_events(contacts, rng):
    if contacts is not None:
        with Path(contacts).open(encoding="utf-8-sig") as file:
            if file.readline().strip() != "time,x,y,z,speed,mass":
                raise ValueError("Expected Jolt floor contact CSV: time,x,y,z,speed,mass")
            events = np.loadtxt(file, delimiter=",", ndmin=2)
        if not len(events) or events.shape[1] != 6 or not np.isfinite(events).all():
            raise ValueError("Missing or malformed Jolt floor contacts")
        t, _, _, _, speed, mass = events.T
        if np.any((t < IMPACT) | (t > DURATION) | (speed < 0) | (mass <= 0)):
            raise ValueError("Invalid Jolt time, speed or mass")
        return events

    # Standalone preview without an engine bake. Estimate first contacts from
    # launch height, outward drive and gravity, never add them over real hits.
    events = []
    for release, x, z in bays():
        radius = math.hypot(x, z)
        for i in range(64):
            y = 2 + 0.68 * (i % 16)
            lift = 4 + 0.27 * y + rng.uniform(-4, 4)
            speed = math.sqrt(lift**2 + 19.62 * y)
            flight = (lift + speed) / 9.81
            distance = 1 + flight * (16 - 0.22 * (radius - 7.65) + rng.uniform(-4, 4)) / radius
            events.append((release + flight, x * distance, 0, z * distance, speed, 10**rng.uniform(0, 2.7)))
    return np.array(events)


def debris(track, contacts):
    rng = track.rng
    events = floor_events(contacts, rng)
    t, x, y, z, speed, mass = events.T
    pan, gain = spatial(t, x, y, z)
    # A single rock can contact several heightfield triangles in one tick.
    # Keep the strongest audible hit per material size and direction per 40 ms.
    # This also keeps a shower of gravel from masking individual boulders.
    power = gain * (mass / 50)**0.25 * np.sqrt(speed / 11)
    chosen = {}
    for i in np.flatnonzero((speed >= 0.8) & (t < DURATION)):
        key = (int((t[i] - IMPACT) * 25), int((pan[i] + 1) * 1.5), mass[i] > 20)
        if key not in chosen or power[i] > power[chosen[key]]:
            chosen[key] = i
    if not chosen:
        raise ValueError("No audible floor impacts within the shot")

    # Give the strongest boulders room to ring. Keep exact solver times,
    # but thin the gravel in irregular showers as the molten spray returns.
    returning = smooth((t - 17.55) / 0.55) * smooth((21.4 - t) / 0.65)
    anchors = set()
    for i in sorted(chosen.values(), key=lambda j: -power[j]):
        if mass[i] < 28:
            continue
        gap = rng.uniform(0.105, 0.18) + 0.14 * returning[i]
        if all(abs(t[i] - t[j]) >= gap for j in anchors):
            anchors.add(i)
    shower = np.interp(t, np.linspace(IMPACT, DURATION, 49), rng.uniform(0.32, 1, 49))
    times = []
    for i in sorted(chosen.values(), key=lambda j: t[j]):
        start, direction = t[i], pan[i]
        heavy = i in anchors
        density = shower[i] * (1 - 0.41 * returning[i])
        if times and not heavy and rng.random() > density:
            continue
        times.append(start)
        strength = min(power[i], 1.3) * (1.0 if heavy else 0.73)
        size = np.clip(mass[i]**(1/3) / 7, 0.1, 1)
        # Short inharmonic clack above a weight-dependent, damped floor thump.
        duration = (0.05 + 0.29 * size) * (1 if heavy else rng.uniform(0.42, 0.87))
        age = np.arange(round(RATE * duration)) / RATE
        angle = 2 * np.pi * age * rng.uniform(77, 128) / size
        strike = np.sin(angle) + 0.56 * np.sin(angle * 2.37) + 0.33 * np.sin(angle * 4.16)
        envelope = (1 - np.exp(-age * 2800)) * np.exp(-6 * age / age[-1])
        track.place(start, 0.30 * strength * strike * envelope, direction)
        track.burst(start, 0.07, 780, 5300 - 2700 * size, 0.21 * strength, direction, 0.0004)
        if heavy:
            track.burst(start + 0.002, 0.13 + 0.45 * size, 43, 165 / size, 0.27 * strength, direction, 0.004)
            track.burst(start + 0.026, 0.45, 250, 1800, 0.11 * strength, direction, 0.021)
        else:
            track.burst(start + 0.003, 0.12 + 0.23 * size, 106, 270 / size, 0.16 * strength, direction, 0.003)
    source = "Jolt" if contacts is not None else "ballistic-preview"
    return (f"source={source} rows={len(events)} voiced={len(times)} boulders={len(anchors)} "
            f"first={times[0]:.4f} last={times[-1]:.4f}")


def ejecta_seed(index):
    # Mirror Ejecta.hlsli's wrapping uint operations and 24-bit seed.
    def component(bits):
        bits = ((bits ^ (bits >> 16)) * 0x7FEB352D) & 0xFFFFFFFF
        bits = ((bits ^ (bits >> 15)) * 0x846CA68B) & 0xFFFFFFFF
        return ((bits ^ (bits >> 16)) & 0xFFFFFF) / 16777216
    return tuple(component(index * 4 + k) for k in range(1, 5))


def landings():
    """Reconstruct moltenEjecta's world-space jets, independent of ray culling."""
    crest_shift = 0.44 + 1.78 * smooth(1.6 / 2.6) * 2**(-0.044 * 1.6)
    for i in range(30):
        row = ejecta_seed(i)
        z = 10.8 - (i + row[0]) * 0.61
        distance = math.sqrt(z*z + 25)
        scale = 1 - crest_shift / distance
        center = (1.45 * math.sin(0.48 * z * scale) + 0.93 * math.sin(0.23 * z * scale)) / scale
        vz = (1.9 + 2.7 * row[1]) * z / distance * np.clip((8 + z) * 0.14, 0, 1)
        drift = center * 3.8 / distance + 0.91 * (row[2] - 0.5)
        spread = 0.93 + 1.67 * row[3]
        heavy = i % 3 == 1
        pitch, count = (0.4, 3) if heavy else (0.14, 9)
        for index in range(-count, count + 1):
            seed = ejecta_seed(64 + i * 32 + index)
            x = pitch * (index + 0.45 * (seed[0] - 0.5))
            source = center + x
            life = 1.52 + seed[1] * (3.01 - 0.11 * abs(z))
            radius = 0.056 + 0.19 * seed[2]**2 if heavy else 0.012 + 0.033 * seed[2]
            arrival = IMPACT + (math.sqrt(source**2 + z*z + 25) + 1.6) / FRONT_SPEED + life
            vx = drift + spread * x
            yield arrival, source + vx * life, z + vz * life, radius, seed[3], vx, vz


def air_pocket(track, start, pan, radius_mm, gain):
    """A damped pressure pulse. Smaller shrinking pockets rise in pitch and die sooner."""
    rng = track.rng
    hz = 3260 / radius_mm
    decay = rng.uniform(3.5, 7.5) / hz
    u = np.arange(round(RATE * 5 * decay)) / (RATE * decay)
    # Integrate the rising resonant frequency over the bubble's short life.
    sweep = rng.uniform(0.36, 0.88)
    phase = 2 * np.pi * hz * decay * (u + sweep * (u + np.expm1(-u)))
    pulse = np.sin(phase) + 0.14 * np.sin(2 * phase)
    shape = (1 - np.exp(-5 * u)) * np.exp(-u) * smooth(5 - u)
    track.place(start, gain * pulse * shape, pan)


def slosh(track, start, pan, size, level):
    rng = track.rng
    # A pressure swell rolls into a thinner sheet. Aeration breaks up its
    # leading edge, leaving the hotter, slower hiss audible as it drains.
    span = rng.uniform(0.25, 0.41) + 0.19 * size
    age = np.arange(round(RATE * span)) / RATE
    u = age / span
    roll = smooth(u / 0.15) * smooth((1 - u) / 0.83)
    churning = np.interp(u, np.linspace(0, 1, 29), rng.uniform(0.19, 1.18, 29))
    water = 0.25 * track.band(len(u), 170, 910) * (1 - u)
    water += 0.19 * track.band(len(u), 600, 3350) * np.sqrt(u)
    track.place(start, level * water * roll * churning, pan)
    track.burst(start + 0.048, 1.31, 2100, 9300, 0.117 * level, pan, 0.074)

    # A deep gulp followed by irregular pockets breaking through the surface.
    air_pocket(track, start + 0.014, pan, 8 + 13 * size, 0.63 * level)
    for lag in np.sort(rng.uniform(0.039, span * 0.69, 6)):
        radius = rng.uniform(5, 15) * (1 - 0.57 * lag / span)
        air_pocket(track, start + lag, pan, radius, rng.uniform(0.25, 0.51) * level)
    for lag in span * rng.random(24)**1.4:
        direction = np.clip(pan + rng.uniform(-0.17, 0.17), -0.98, 0.98)
        air_pocket(track, start + lag, direction, rng.uniform(1.1, 3.9), level * rng.uniform(0.08, 0.23))


def lava(track):
    rng = track.rng
    jets = np.array(list(landings()))
    times, xs, zs, radii = jets.T[:4]
    pans, gains = spatial(times, xs, 0, zs)
    # Let the largest nearby return in each cluster drive the swell. Smaller
    # secondary contacts bubble in its wake without another pressure attack.
    splashes = []
    for i in np.argsort(-(gains * radii)):
        start, x, z, radius, seed, vx, vz = jets[i]
        pan = pans[i]
        size = radius / 0.246
        level = gains[i] * size**0.72
        if radius < 0.056:
            air_pocket(track, start, pan, rng.uniform(1.3, 4.5), 0.22 * level)
            continue
        if all(abs(start - other) > 0.126 for other in splashes):
            splashes.append(start)
            slosh(track, start, pan, size, 1.18 * level)
        else:
            air_pocket(track, start, pan, rng.uniform(4.7, 9.5), 0.32 * level)
            level *= 0.36
        # Each of meltSplash's three crown droplets lands on its own clock.
        for k in range(3):
            life = 0.24 + 0.27 * ((seed * 8.1 + k * 0.41) % 1)
            angle = 2 * np.pi * (seed + k / 3)
            dx = 0.72 * vx + (0.87 + 0.52 * seed) * math.cos(angle)
            dz = 0.72 * vz + (0.87 + 0.52 * seed) * math.sin(angle)
            direction, attenuation = spatial(start + life, x + dx * life, 0, z + dz * life)
            air_pocket(track, start + life, direction, rng.uniform(2.2, 6.3), 0.34 * level * attenuation)
    return f"jets={len(times)} swells={len(splashes)} first={min(times):.4f} last={max(times):.4f}"


def pcm(signal):
    return np.rint(28600 * np.tanh(signal.T * 1.48)).astype("<i2")


def write_wav(path, frames):
    with wave.open(str(path), "wb") as output:
        output.setparams((2, 2, RATE, len(frames), "NONE", "not compressed"))
        output.writeframes(frames.tobytes())


def add_effects(mix, contacts, stems, duck, envelope):
    if stems is not None:
        stems = Path(stems)
        stems.mkdir(parents=True, exist_ok=True)
    for seed, effect in enumerate((vents, pillars, debris, lava), start=738452):
        track = Track(seed)
        details = effect(track, contacts) if effect is debris else effect(track)
        name = effect.__name__
        track.data *= duck
        mix += track.data
        # Solo prints include the lull and fades but exclude shared room sound.
        frames = pcm(track.data * envelope)
        peak = np.max(np.abs(frames)) / 32768
        rms = np.sqrt(np.mean((frames / 32768)**2))
        if not rms:
            raise ValueError(f"Inaudible {name} layer")
        print(f"{name} {details} dry_peak_dBFS={20*np.log10(peak):.1f} dry_rms_dBFS={20*np.log10(rms):.1f}")
        if stems is not None:
            write_wav(stems / f"{name}.wav", frames)


def render(contacts=None, stems=None):
    master = Track(738451)
    mix, rng = master.data, master.rng
    band, place, burst = master.band, master.place, master.burst
    count = DURATION * RATE
    time = np.arange(count) / RATE

    # The camera glides away from the lava, then arcs back toward the core.
    rise = np.interp(time, [0, 11.8, 14.4, 15.75, 16, 17, 21, 24], [0, 0, 0.34, 1, 1, 0.69, 0.09, 0])
    near = np.interp(time, [0, 4, 8.6, 11, 14, 17, 21, 24], [1, 0.71, 0.17, 0.14, 0.92, 0.75, 0.2, 1])
    pressure = band(count, 27, 83) + 0.48 * band(count, 85, 186)
    mix += pressure * (0.095 + 0.085 * rise)
    for channel in range(2):
        gust = np.interp(time, np.linspace(0, DURATION, 58), rng.uniform(0.18, 1.0, 58))
        wind = 0.062 * band(count, 127, 590) + 0.017 * band(count, 640, 2270)
        steam = 0.006 * band(count, 1570, 5900)
        mix[channel] += (gust + 0.8 * rise) * wind + (near + rise) * steam

    # Distant thunder rolls across the nave, then returns from the opposite wall.
    for start, pan, gain in [(0.42, -0.7, 0.14), (4.38, 0.52, 0.11), (9.64, -0.38, 0.17), (18.7, 0.7, 0.19)]:
        burst(start, 4.5, 40, 143, gain, pan, 0.13)
        burst(start + 0.31, 3.7, 83, 410, 0.53 * gain, -pan, 0.17)

    # Separate brittle crust snaps from the deeper, falling pitch of escaping gas.
    for start in rng.uniform(0, DURATION, 530):
        index = int(start * RATE)
        level = 0.24 + near[index] + 0.55 * rise[index]
        gain = level * rng.uniform(0.021, 0.124)
        pan = rng.uniform(-0.95, 0.95)
        if rng.random() < 0.72:
            burst(start, rng.uniform(0.022, 0.112), 860, rng.uniform(2600, 6500), gain, pan, 0.00065)
        else:
            age = np.arange(round(RATE * rng.uniform(0.07, 0.26))) / RATE
            u = age / age[-1]
            phase = 2 * np.pi * rng.uniform(110, 430) * age * (1 - 0.41 * u)
            bubble = np.sin(phase) + 0.55 * band(len(age), 260, 1240)
            place(start, 1.64 * gain * bubble * np.exp(-6 * u) * (1 - np.exp(-105 * u)), pan)

    # The close orbit reveals strained metal. Damp each irregular shell mode
    # independently so the impacts have distinct sizes and no repeating pitch.
    for start, pan, scale, gain in [(5.98, -0.55, 1.0, 0.14), (8.46, 0.23, 0.68, 0.09),
                                    (11.72, 0.64, 1.52, 0.095), (15.34, -0.21, 0.57, 0.14)]:
        age = np.arange(4 * RATE) / RATE
        shell = np.zeros_like(age)
        for frequency in (219, 366, 638, 942, 1483, 2191, 3126):
            hz = frequency * scale * rng.uniform(0.96, 1.04)
            decay = rng.uniform(1.4, 2.9) + hz / 780
            shell += np.sin(2 * np.pi * hz * age) * np.exp(-decay * age) / np.sqrt(hz / 200)
        place(start, gain * shell * (1 - np.exp(-age * 240)), pan)
        burst(start, 0.26, 410, 2640, gain, pan, 0.001)

    # Make room for the whine without raising the peak playback level.
    duck = 1 - 0.72 * smooth((time - 12.3) / 2.1) * (1 - smooth((time - 15.75) / 0.25))
    mix *= duck

    # A coherent, increasingly unstable arc survives mono playback. Integrate
    # the instantaneous frequency so the acceleration stays below 1.1 kHz.
    age = np.arange(round(3.45 * RATE)) / RATE
    u = age / 3.45
    flutter = np.sin(2 * np.pi * (4 * age + 3.2 * age**2))
    hz = 276 + 195 * u + 596 * u**2 + (2 + 11 * u) * flutter
    phase = (2 * np.pi / RATE) * np.cumsum(hz)
    charge = smooth(age / 0.4) * (0.15 + 0.37 * u) * smooth((3.45 - age) / 0.018)
    arc = np.sin(phase + 0.30 * np.sin(1.37 * phase)) + 0.22 * np.sin(phase * 1.019)
    place(12.3, charge * (1 + 0.10 * flutter) * arc, 0)
    for side in (-0.76, 0.76):
        corona = band(len(u), 480, 1720) * (0.18 + 0.09 * flutter)
        place(12.3, charge * (corona + 0.23 * band(len(u), 95, 355)), side)

    # The three dials shear together. Sixteen fragments per dial ring out
    # from the break, then scatter in stereo as the blast decays.
    for shard in range(48):
        pan = 0.92 * np.sin(2 * np.pi * shard / 16 + 0.53 * (shard // 16))
        age = np.arange(round(0.68 * RATE)) / RATE
        hz = rng.uniform(1260, 3850)
        phase = 2 * np.pi * hz * age
        ping = np.sin(phase) + 0.42 * np.sin(phase * 1.737)
        envelope = (1 - np.exp(-age * 850)) * np.exp(-age * rng.uniform(7, 15))
        place(IMPACT, 0.036 * ping * envelope, pan)
        burst(IMPACT + rng.uniform(0.034, 0.26), 0.13, 2100, 7100, 0.085, pan, 0.0008)

    # The pressure front starts at the core, then strikes the lava below.
    age = np.arange(2 * RATE) / RATE
    shock = np.sin(2 * np.pi * (36 * age + 6.4 * (1 - np.exp(-age * 14))))
    place(IMPACT, 0.93 * shock * np.exp(-age * 4.4) * (1 - np.exp(-age * 420)), 0)
    burst(IMPACT, 1.9, 80, 1720, 0.37, 0, 0.002)
    burst(IMPACT + 0.046, 6.7, 33, 161, 0.48, 0, 0.058)
    ground = IMPACT + 5 / FRONT_SPEED
    burst(ground, 1.15, 58, 350, 0.32, 0, 0.008)
    for side in (-0.8, 0.8):
        burst(IMPACT + 0.03, 5.4, 107, 729, 0.29, side, 0.094)
        burst(ground, 4.1, 917, 3900, 0.091, side, 0.23)

    # Pull the room reflections out with the air. A short attack at impact
    # avoids a discontinuity after the quarter-second near-vacuum.
    vacuum = smooth((time - 15.725) / 0.025) - smooth((time - IMPACT) / 0.008)
    envelope = (1 - 0.96 * vacuum) * smooth(np.minimum(time / 0.16, (DURATION - time) / 0.78))
    add_effects(mix, contacts, stems, duck, envelope)

    # Different diffuse tails for each ear. Zero padding prevents wraparound.
    dry = mix.mean(axis=0)
    length = 1 << (count + 2 * RATE - 1).bit_length()
    source = np.fft.rfft(dry, length)
    age = np.arange(2 * RATE) / RATE
    for channel in range(2):
        tail = band(len(age), 180, 2400) * np.exp(-age * 3.25) * (age > 0.047)
        tail /= np.linalg.norm(tail)
        wet = np.fft.irfft(source * np.fft.rfft(tail, length), length)
        mix[channel] += 0.15 * wet[:count]

    mix *= envelope
    return pcm(mix)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--contacts", type=Path, help="Jolt floor contact CSV, absolute film times in seconds")
    parser.add_argument("--stems", type=Path, help="Folder for solo dry vents, pillars, debris and lava WAVs")
    args = parser.parse_args()
    write_wav(args.output, render(args.contacts, args.stems))
