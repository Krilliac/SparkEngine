"""Render original, deterministic Cinderfall effects. Usage: python Soundscape.py output.wav"""

import sys
import wave

import numpy as np


RATE = 48_000
DURATION = 24
IMPACT = 16.0
FRONT_SPEED = 24.0


def render():
    rng = np.random.default_rng(738451)
    count = DURATION * RATE
    time = np.arange(count) / RATE
    mix = np.zeros((2, count))

    def band(size, low, high):
        """Diffuse noise with smooth spectral skirts and unit RMS."""
        length = ((size + 1023) // 1024) * 1024
        f = np.fft.rfftfreq(length, 1 / RATE)
        spectrum = np.fft.rfft(rng.standard_normal(length))
        spectrum *= (f * f / (low * low + f * f)) / (1 + (f / high) ** 4)
        signal = np.fft.irfft(spectrum, length)[:size]
        return signal / max(signal.std(), 1e-9)

    def place(start, signal, pan):
        """Equal-power pan with a sub-millisecond delay at the far ear."""
        for channel, side in enumerate((-1, 1)):
            offset = round(RATE * (start + 0.00054 * max(0, -pan * side)))
            size = min(len(signal), count - offset)
            if size > 0:
                mix[channel, offset:offset + size] += signal[:size] * np.sqrt(0.5 + 0.5 * side * pan)

    def burst(start, duration, low, high, gain, pan, attack=0.005):
        age = np.arange(round(duration * RATE)) / RATE
        shape = (1 - np.exp(-age / attack)) * np.exp(-6 * age / duration)
        place(start, gain * shape * band(len(age), low, high), pan)

    def smooth(x):
        u = np.clip(x, 0, 1)
        return u * u * (3 - 2 * u)

    # The camera glides away from the lava, then arcs back toward the core.
    rise = np.interp(time, [0, 11.8, 14.4, 15.75, 16, 17, 21, 24], [0, 0, 0.34, 1, 1, 0.69, 0.09, 0])
    near = np.interp(time, [0, 4, 8.6, 11, 14, 17, 21, 24], [1, 0.71, 0.17, 0.14, 0.92, 0.75, 0.2, 1])
    pressure = band(count, 27, 83) + 0.48 * band(count, 85, 186)
    mix += pressure * (0.095 + 0.085 * rise)
    for channel in range(2):
        gust = np.interp(time, np.linspace(0, DURATION, 58), rng.uniform(0.18, 1.0, 58))
        wind = 0.062 * band(count, 127, 590) + 0.017 * band(count, 640, 2270)
        steam = 0.012 * band(count, 1570, 5900)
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
    mix *= 1 - 0.72 * smooth((time - 12.3) / 2.1) * (1 - smooth((time - 15.75) / 0.25))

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

    # Match the nave's bay centers and delayed collapse. Cracks propagate
    # along each side before the upper courses hit and tumble toward center.
    for z in (-3.5, 3.5, -10.5, 10.5, -17.5, 17.5):
        start = IMPACT + np.hypot(6.8, z) / FRONT_SPEED
        gain = 0.94 if z < 0 else 0.63
        for side in (-1, 1):
            pan = side * (0.72 if z < 0 else 0.39)
            split = start + rng.uniform(0.0, 0.078)
            burst(split, 0.27, 460, 2950, 0.24 * gain, pan, 0.002)
            burst(split + 0.023, 1.35, 75, 385, 0.23 * gain, pan, 0.014)
            crash = start + rng.uniform(1.32, 2.0)
            burst(crash, 0.85, 54, 263, 0.36 * gain, pan, 0.008)
            burst(crash + 0.045, 1.2, 270, 990, 0.21 * gain, pan, 0.045)
            burst(crash + 0.13, 3.6, 960, 3570, 0.093 * gain, pan, 0.16)
            for lag in 4.8 * rng.random(18)**1.9:
                scatter = pan * np.exp(-lag / 2.1) + rng.uniform(-0.26, 0.26)
                burst(crash + lag, rng.uniform(0.09, 0.58), 170, rng.uniform(680, 3700),
                      gain * rng.uniform(0.09, 0.24) * np.exp(-lag / 3.7), scatter, 0.0018)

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

    # Pull the room reflections out with the air. A short attack at impact
    # avoids a discontinuity after the quarter-second near-vacuum.
    vacuum = smooth((time - 15.725) / 0.025) - smooth((time - IMPACT) / 0.008)
    mix *= 1 - 0.96 * vacuum
    mix *= smooth(np.minimum(time / 0.16, (DURATION - time) / 0.78))
    return np.rint(28600 * np.tanh(mix.T * 1.48)).astype("<i2")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Usage: python Soundscape.py output.wav")
    frames = render()
    with wave.open(sys.argv[1], "wb") as output:
        output.setparams((2, 2, RATE, len(frames), "NONE", "not compressed"))
        output.writeframes(frames.tobytes())
