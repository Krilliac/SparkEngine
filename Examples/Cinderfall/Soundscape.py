"""Render original, deterministic Cinderfall effects. Usage: python Soundscape.py output.wav"""

import sys
import wave

import numpy as np


RATE = 48_000
DURATION = 24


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

    # Low pressure stays coherent between speakers. Wind and steam wrap around it.
    rise = np.interp(time, [0, 11.8, 14.4, 15.8, 16, 17, 21, 24], [0, 0, 0.34, 1, 1, 0.69, 0.09, 0])
    hush = 1 - 0.82 * np.exp(-((time - 15.89) / 0.085) ** 2)
    near = np.interp(time, [0, 5.9, 6.1, 11.9, 12.1, 17, 21, 24], [1, 0.63, 0.17, 0.1, 1, 0.75, 0.2, 1])
    pressure = band(count, 27, 83) + 0.48 * band(count, 85, 186)
    mix += pressure * (0.095 + 0.105 * rise) * hush
    for channel in range(2):
        gust = np.interp(time, np.linspace(0, DURATION, 58), rng.uniform(0.18, 1.0, 58))
        wind = 0.062 * band(count, 127, 590) + 0.017 * band(count, 640, 2270)
        steam = 0.012 * band(count, 1570, 5900)
        mix[channel] += hush * ((gust + 0.8 * rise) * wind + (near + rise) * steam)

    # Distant thunder rolls across the nave, then returns from the opposite wall.
    for start, pan, gain in [(0.42, -0.7, 0.14), (4.38, 0.52, 0.11), (9.64, -0.38, 0.17), (18.7, 0.7, 0.19)]:
        burst(start, 4.5, 40, 143, gain, pan, 0.13)
        burst(start + 0.31, 3.7, 83, 410, 0.53 * gain, -pan, 0.17)

    # Separate brittle crust snaps from the deeper, falling pitch of escaping gas.
    for start in rng.uniform(0, DURATION, 530):
        index = int(start * RATE)
        level = (0.24 + near[index] + 0.92 * rise[index]) * hush[index]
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
                                    (11.72, 0.64, 1.52, 0.095), (15.34, -0.21, 0.57, 0.14),
                                    (16.08, 0.12, 0.78, 0.24), (17.29, -0.51, 1.23, 0.11)]:
        age = np.arange(4 * RATE) / RATE
        shell = np.zeros_like(age)
        for frequency in (219, 366, 638, 942, 1483, 2191, 3126):
            hz = frequency * scale * rng.uniform(0.96, 1.04)
            decay = rng.uniform(1.4, 2.9) + hz / 780
            shell += np.sin(2 * np.pi * hz * age) * np.exp(-decay * age) / np.sqrt(hz / 200)
        place(start, gain * shell * (1 - np.exp(-age * 240)), pan)
        burst(start, 0.26, 410, 2640, gain, pan, 0.001)

    # Air rushes past each camera cut. The second side arrives just after the edit.
    for cut, side, gain in [(6, 0.79, 0.09), (12, -0.7, 0.12), (17, 0.58, 0.16)]:
        age = np.arange(RATE) / RATE - 0.5
        for sign in (-1, 1):
            sweep = np.exp(-((age - 0.08 * sign) / 0.15) ** 2)
            place(cut - 0.5, gain * sweep * band(RATE, 114, 880), side * sign)

    # Pressure release at the frame of peak heat, followed by splitting stone
    # and a much slower, diffuse cloud of debris.
    age = np.arange(2 * RATE) / RATE
    shock = np.sin(2 * np.pi * (36 * age + 6.4 * (1 - np.exp(-age * 14))))
    place(16, 0.93 * shock * np.exp(-age * 4.4) * (1 - np.exp(-age * 420)), 0)
    burst(16, 1.9, 80, 1720, 0.37, 0, 0.002)
    burst(16.046, 6.7, 33, 161, 0.48, 0, 0.058)
    for side in (-0.8, 0.8):
        burst(16.03, 5.4, 107, 729, 0.29, side, 0.094)
        burst(16.16, 4.1, 917, 3900, 0.091, side, 0.23)
    for start in 16 + rng.exponential(0.98, 73):
        burst(start, rng.uniform(0.11, 0.72), 134, rng.uniform(340, 1670),
              rng.uniform(0.06, 0.24), rng.uniform(-0.94, 0.94))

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

    fade = np.clip(np.minimum(time / 0.16, (DURATION - time) / 0.78), 0, 1)
    mix *= fade * fade * (3 - 2 * fade)
    return np.rint(30500 * np.tanh(mix.T * 1.58)).astype("<i2")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Usage: python Soundscape.py output.wav")
    frames = render()
    with wave.open(sys.argv[1], "wb") as output:
        output.setparams((2, 2, RATE, len(frames), "NONE", "not compressed"))
        output.writeframes(frames.tobytes())
